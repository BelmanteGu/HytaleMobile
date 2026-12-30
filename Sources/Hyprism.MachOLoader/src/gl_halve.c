// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only
//
// Lighter textures (see gl_entry in gl.c).
//
//  - Large textures at half size (HYPRISM_TEXTURE_HALF=1, off by default): an RGBA8 texture of 2048
//    texels or more on a side is uploaded at half size. Level n of the game's mip chain becomes
//    level n-1, sub-image updates of level 0 are halved too, and max/base levels move with them.
//    A shader that reads texels by integer position (texelFetch) would see the wrong texels.

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "gl_tune.h"
#include "macho.h"

static int pixels_in_memory(const void *pixels);

static int half_candidate(GLenum target, GLint level, GLenum internal, GLsizei w, GLsizei h, GLenum format,
                          GLenum type, const void *pixels)
{
    gl_tune_settings();
    return g_texture_half && target == GL_TEXTURE_2D && level == 0 && pixels_in_memory(pixels) && w >= 2048 &&
           h >= 2048 &&
           !(w & 1) && !(h & 1) && format == GL_RGBA && type == GL_UNSIGNED_BYTE &&
           (internal == GL_RGBA || internal == GL_RGBA8 || internal == GL_SRGB8_ALPHA8);
}

// Averages 2x2 blocks of RGBA8 texels; returns a malloc'd buffer of (w/2) x (h/2) texels.
static unsigned char *halve_rgba8(const unsigned char *src, GLsizei w, GLsizei h, GLint row_texels)
{
    GLsizei hw = w / 2, hh = h / 2;
    unsigned char *dst = malloc((size_t)hw * hh * 4);
    if (!dst)
        return NULL;
    size_t stride = (size_t)row_texels * 4;
    for (GLsizei y = 0; y < hh; y++) {
        const unsigned char *a = src + (size_t)(2 * y) * stride, *b = a + stride;
        unsigned char *d = dst + (size_t)y * hw * 4;
        for (GLsizei x = 0; x < hw; x++, a += 8, b += 8, d += 4)
            for (int c = 0; c < 4; c++)
                d[c] = (unsigned char)((a[c] + a[c + 4] + b[c] + b[c + 4] + 2) / 4);
    }
    return dst;
}

// GL_UNPACK_ROW_LENGTH, or `w` when it is 0 (rows as long as the image).
static GLint unpack_row_length(GLsizei w)
{
    GLint row = 0;
    if (gl_GetIntegerv_)
        gl_GetIntegerv_(GL_UNPACK_ROW_LENGTH, &row);
    return row > 0 ? row : w;
}

static void (*gl_PixelStorei_)(GLenum, GLint);

// Through MobileGlues, so its view of the unpack state stays right.
static void set_unpack_row_length(GLint row)
{
    if (gl_PixelStorei_)
        gl_PixelStorei_(GL_UNPACK_ROW_LENGTH, row);
}

// With a pixel unpack buffer bound, `pixels` is an offset into it, not memory the CPU can read.
static int pixels_in_memory(const void *pixels)
{
    return pixels && bound(0x88EF /* GL_PIXEL_UNPACK_BUFFER_BINDING */) == 0;
}

static size_t g_saved_bytes;

static void (*real_TexSubImage2D)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *);
static void (*real_TexParameteri)(GLenum, GLenum, GLint);

/// The loader's glTexImage2D (after the RGB10 fix in gl.c) passes through here.
void gl_tune_tex_image_2d(GLenum target, GLint level, GLint internal, GLsizei w, GLsizei h, GLint border,
                          GLenum format, GLenum type, const void *pixels,
                          void (*next)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum,
                                       const void *))
{
    note_memory("glTexImage2D", level, (GLenum)internal, w, h, 1, 1);
    int div = shadow_div_for(target, (GLenum)internal, w, h, pixels);
    if (div > 1) {
        next(target, level, internal, w / div, h / div, border, format, type, pixels);
        return;
    }
    if (g_texture_half && target == GL_TEXTURE_2D) {
        GLuint tex = bound(GL_TEXTURE_BINDING_2D);
        if (half_candidate(target, level, (GLenum)internal, w, h, format, type, pixels)) {
            unsigned char *half = halve_rgba8(pixels, w, h, unpack_row_length(w));
            if (half) {
                set_div(g_textures, &g_texture_count, tex, 2);
                g_saved_bytes += (size_t)w * h * 3;
                // Uploaded at level 0, tightly packed; the game's level 1 (same size) overwrites it
                // if it sends one.
                GLint row = unpack_row_length(0);
                set_unpack_row_length(0);
                next(target, 0, internal, w / 2, h / 2, border, format, type, half);
                set_unpack_row_length(row);
                free(half);
                static int logged;
                if (logged++ < 12)
                    macho_log("gl", "texture %u: %dx%d uploaded at half size (%zu MB saved so far)", tex, w, h,
                              g_saved_bytes >> 20);
                return;
            }
        } else if (level > 0 && find_div(g_textures, g_texture_count, tex) == 2) {
            next(target, level - 1, internal, w, h, border, format, type, pixels);
            return;
        } else if (level == 0 && find_div(g_textures, g_texture_count, tex) == 2) {
            set_div(g_textures, &g_texture_count, tex, 1); // reallocated by the game at another size
        }
    }
    next(target, level, internal, w, h, border, format, type, pixels);
}

// Halves an update of any position and size. Images arrive in strips that may start or end on an odd
// row: the strip that has a pair's first row draws it, with that row alone when it lacks the second.
static void halve_region(GLenum target, GLint x, GLint y, GLsizei w, GLsizei h, const unsigned char *pixels)
{
    GLint row = unpack_row_length(w), left = x & 1, top = y & 1;
    GLsizei hw = (w - left + 1) / 2, hh = (h - top + 1) / 2;
    if (hw <= 0 || hh <= 0)
        return;
    unsigned char *half = malloc((size_t)hw * hh * 4), *d = half;
    if (!half)
        return;
    for (GLsizei j = top; j < h; j += 2) {
        const unsigned char *a = pixels + (size_t)j * row * 4, *b = j + 1 < h ? a + (size_t)row * 4 : a;
        for (GLsizei i = left; i < w; i += 2, d += 4) {
            size_t p = (size_t)i * 4, q = i + 1 < w ? p + 4 : p;
            for (int c = 0; c < 4; c++)
                d[c] = (unsigned char)((a[p + c] + a[q + c] + b[p + c] + b[q + c] + 2) / 4);
        }
    }
    GLint unpack = unpack_row_length(0);
    set_unpack_row_length(0);
    real_TexSubImage2D(target, 0, (x + 1) / 2, (y + 1) / 2, hw, hh, GL_RGBA, GL_UNSIGNED_BYTE, half);
    set_unpack_row_length(unpack);
    free(half);
}

static void w_TexSubImage2D(GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum format,
                            GLenum type, const void *pixels)
{
    if (g_texture_half && target == GL_TEXTURE_2D &&
        find_div(g_textures, g_texture_count, bound(GL_TEXTURE_BINDING_2D)) == 2) {
        if (level > 0) {
            real_TexSubImage2D(target, level - 1, x, y, w, h, format, type, pixels);
            return;
        }
        if (pixels_in_memory(pixels) && format == GL_RGBA && type == GL_UNSIGNED_BYTE) {
            halve_region(target, x, y, w, h, pixels);
            return;
        }
        macho_log("gl", "half-size texture: update %d,%d %dx%d format %#x type %#x dropped", x, y, w, h, format, type);
        return;
    }
    real_TexSubImage2D(target, level, x, y, w, h, format, type, pixels);
}

static void w_TexParameteri(GLenum target, GLenum pname, GLint value)
{
    if (g_texture_half && (target == GL_TEXTURE_2D || target == GL_TEXTURE_2D_ARRAY_) && value > 0 &&
        (pname == GL_TEXTURE_MAX_LEVEL_ || pname == GL_TEXTURE_BASE_LEVEL_) &&
        find_div(g_textures, g_texture_count, bound(binding_for(target))) == 2)
        value--;
    real_TexParameteri(target, pname, value);
}

// ---------------------------------------------------------------------------
// Shadow map allocation through glTexImage3D and glTexStorage*

static void (*real_TexImage3D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLsizei, GLint, GLenum, GLenum,
                               const void *);
static void (*real_TexStorage2D)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
static void (*real_TexStorage3D)(GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLsizei);

static void (*real_BindBuffer)(GLenum, GLuint);

// Block textures are layers of one big array since Hytale 0.8; HYPRISM_TEXTURE_HALF covers it too
// (HYPRISM_ARRAY_HALF=0 leaves it alone).
static int is_half_array(GLenum target)
{
    return g_array_half && target == GL_TEXTURE_2D_ARRAY_ &&
           find_div(g_textures, g_texture_count, bound(GL_TEXTURE_BINDING_2D_ARRAY_)) == 2;
}

// The unpack buffer as the game bound it. MobileGlues still reports a buffer that was deleted while
// bound, which GL unbinds; binding that name again made an empty buffer and broke every later upload.
static _Thread_local GLuint g_unpack_buffer;
static void (*real_DeleteBuffers)(GLsizei, const GLuint *);

static void w_DeleteBuffers(GLsizei n, const GLuint *buffers)
{
    for (GLsizei i = 0; i < n; i++)
        if (buffers[i] && buffers[i] == g_unpack_buffer) {
            g_unpack_buffer = 0;
            real_BindBuffer(0x88EC, 0);
        }
    real_DeleteBuffers(n, buffers);
}

static void w_BindBuffer(GLenum target, GLuint buffer)
{
    if (target == 0x88EC)
        g_unpack_buffer = buffer;
    real_BindBuffer(target, buffer);
}

// Halves d layers of client memory.
static unsigned char *halve_layers(const void *pixels, GLsizei w, GLsizei h, GLsizei d)
{
    GLint row = unpack_row_length(w);
    size_t layer = (size_t)row * h * 4, out = (size_t)(w / 2) * (h / 2) * 4;
    unsigned char *dst = malloc(out * d);
    for (GLsizei i = 0; dst && i < d; i++) {
        unsigned char *half = halve_rgba8((const unsigned char *)pixels + layer * i, w, h, row);
        if (half)
            memcpy(dst + out * i, half, out);
        free(half);
    }
    return dst;
}

static struct {
    void (*GenTextures)(GLsizei, GLuint *);
    void (*DeleteTextures)(GLsizei, const GLuint *);
    void (*BindTexture)(GLenum, GLuint);
    void (*TexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
    void (*GenFramebuffers)(GLsizei, GLuint *);
    void (*BindFramebuffer)(GLenum, GLuint);
    void (*FramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
    void (*FramebufferTextureLayer)(GLenum, GLenum, GLuint, GLint, GLint);
    void (*BlitFramebuffer)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);
    void (*Enable)(GLenum);
    void (*Disable)(GLenum);
    GLboolean (*IsEnabled)(GLenum);
    GLenum (*CheckFramebufferStatus)(GLenum);
    void (*GetBufferParameteriv)(GLenum, GLenum, GLint *);
} q;

static void resolve_shrink(void *(*resolve)(const char *))
{
#define RESOLVE(f) *(void **)&q.f = resolve("gl" #f)
    RESOLVE(GenTextures); RESOLVE(DeleteTextures); RESOLVE(BindTexture); RESOLVE(TexImage2D);
    RESOLVE(GenFramebuffers); RESOLVE(BindFramebuffer); RESOLVE(FramebufferTexture2D);
    RESOLVE(FramebufferTextureLayer); RESOLVE(BlitFramebuffer); RESOLVE(Enable); RESOLVE(Disable);
    RESOLVE(IsEnabled); RESOLVE(CheckFramebufferStatus); RESOLVE(GetBufferParameteriv);
#undef RESOLVE
}

// Layers in an unpack buffer the CPU may not read: each goes to a full-size texture through the
// game's unpack state, and the GPU draws it at half size into its layer.
static void shrink_layers(GLint x, GLint y, GLint z, GLsizei w, GLsizei h, GLsizei d, const void *pixels)
{
    static _Thread_local GLuint fb[2]; // framebuffers belong to one context
    if (!fb[0])
        q.GenFramebuffers(2, fb);
    GLuint array = bound(GL_TEXTURE_BINDING_2D_ARRAY_), texture = bound(GL_TEXTURE_BINDING_2D), full;
    GLuint read = bound(0x8CAA), draw = bound(GL_DRAW_FRAMEBUFFER_BINDING_);
    GLboolean scissor = q.IsEnabled(GL_SCISSOR_TEST);
    size_t layer = (size_t)unpack_row_length(w) * h * 4;
    GLint size = 0, mapped = 0;
    q.GetBufferParameteriv(0x88EC, 0x8764, &size);
    q.GetBufferParameteriv(0x88EC, 0x88BC, &mapped);
    static int logged;
    if (logged++ < 6)
        macho_log("gl", "shrink %dx%dx%d at %d,%d,%d: buffer %u (driver %u) of %d bytes, mapped %d, offset %p", w, h, d, x, y, z,
                  g_unpack_buffer, bound(0x88EF), size, mapped, pixels);
    q.GenTextures(1, &full);
    if (scissor)
        q.Disable(GL_SCISSOR_TEST);
    for (GLsizei i = 0; i < d; i++) {
        q.BindTexture(GL_TEXTURE_2D, full);
        q.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, (const char *)pixels + layer * i);
        q.BindFramebuffer(0x8CA8, fb[0]);
        q.FramebufferTexture2D(0x8CA8, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, full, 0);
        q.BindFramebuffer(GL_DRAW_FRAMEBUFFER_, fb[1]);
        q.FramebufferTextureLayer(GL_DRAW_FRAMEBUFFER_, GL_COLOR_ATTACHMENT0, array, 0, z + i);
        GLenum status = q.CheckFramebufferStatus(GL_DRAW_FRAMEBUFFER_), source = q.CheckFramebufferStatus(0x8CA8);
        if (status != GL_FRAMEBUFFER_COMPLETE || source != GL_FRAMEBUFFER_COMPLETE)
            macho_log("gl", "half-size array: layer %d framebuffers %#x %#x", z + i, source, status);
        q.BlitFramebuffer(0, 0, w, h, x / 2, y / 2, (x + w) / 2, (y + h) / 2, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    }
    q.FramebufferTexture2D(0x8CA8, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
    q.BindFramebuffer(0x8CA8, read);
    q.BindFramebuffer(GL_DRAW_FRAMEBUFFER_, draw);
    q.BindTexture(GL_TEXTURE_2D, texture);
    q.DeleteTextures(1, &full);
    if (scissor)
        q.Enable(GL_SCISSOR_TEST);
}

static void (*real_TexSubImage3D_)(GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLenum, GLenum,
                                   const void *);

// Uploads client memory, whatever unpack state the game has set.
static void upload_layers(GLenum target, GLint x, GLint y, GLint z, GLsizei w, GLsizei h, GLsizei d, const void *data)
{
    GLuint buffer = g_unpack_buffer;
    GLint row = unpack_row_length(0);
    if (buffer)
        real_BindBuffer(0x88EC, 0);
    set_unpack_row_length(0);
    real_TexSubImage3D_(target, 0, x, y, z, w, h, d, GL_RGBA, GL_UNSIGNED_BYTE, data);
    set_unpack_row_length(row);
    if (buffer)
        real_BindBuffer(0x88EC, buffer);
}

static void w_TexSubImage3D(GLenum target, GLint level, GLint x, GLint y, GLint z, GLsizei w, GLsizei h, GLsizei d,
                            GLenum format, GLenum type, const void *pixels)
{
    if (!is_half_array(target)) {
        real_TexSubImage3D_(target, level, x, y, z, w, h, d, format, type, pixels);
        return;
    }
    if (level > 0) {
        real_TexSubImage3D_(target, level - 1, x, y, z, w, h, d, format, type, pixels);
        return;
    }
    int whole = !((x | y | w | h) & 1) && format == GL_RGBA && type == GL_UNSIGNED_BYTE;
    if (whole && g_unpack_buffer) {
        shrink_layers(x, y, z, w, h, d, pixels);
        return;
    }
    unsigned char *half = whole && pixels ? halve_layers(pixels, w, h, d) : NULL;
    if (half)
        upload_layers(target, x / 2, y / 2, z, w / 2, h / 2, d, half);
    else
        macho_log("gl", "half-size array: update %d,%d %dx%d format %#x type %#x dropped", x, y, w, h, format, type);
    free(half);
}

static void w_TexImage3D(GLenum target, GLint level, GLint internal, GLsizei w, GLsizei h, GLsizei d,
                         GLint border, GLenum format, GLenum type, const void *pixels)
{
    if (g_array_half && target == GL_TEXTURE_2D_ARRAY_ && real_TexSubImage3D_) {
        GLuint tex = bound(GL_TEXTURE_BINDING_2D_ARRAY_);
        int half = level == 0 && w >= 8192 && h >= 512 && !((w | h) & 1) && format == GL_RGBA && type == GL_UNSIGNED_BYTE &&
                   (internal == GL_RGBA || internal == GL_RGBA8);
        if (half) {
            note_memory("glTexImage3D halved", level, (GLenum)internal, w, h, d, 1);
            GLuint buffer = g_unpack_buffer;
            unsigned char *data = pixels && !buffer ? halve_layers(pixels, w, h, d) : NULL;
            set_div(g_textures, &g_texture_count, tex, 2);
            if (buffer)
                real_BindBuffer(0x88EC, 0);
            real_TexImage3D(target, 0, internal, w / 2, h / 2, d, border, format, type, NULL);
            if (buffer) {
                real_BindBuffer(0x88EC, buffer);
                shrink_layers(0, 0, 0, w, h, d, pixels);
            }
            if (data)
                upload_layers(target, 0, 0, 0, w / 2, h / 2, d, data);
            free(data);
            macho_log("gl", "texture array %u: %dx%dx%d at half size (thread %d, buffer %u, pixels %p)", tex, w, h, d, gettid(), buffer, pixels);
            return;
        }
        if (level > 0 && is_half_array(target)) {
            real_TexImage3D(target, level - 1, internal, w, h, d, border, format, type, pixels);
            return;
        }
        if (level == 0 && is_half_array(target))
            set_div(g_textures, &g_texture_count, tex, 1);
        // Characters and items keep their size, which their outlines need, in 16 bits per texel.
        if (w >= 2048 && internal == GL_RGBA8 && format == GL_RGBA && type == GL_UNSIGNED_BYTE) {
            if (level == 0)
                macho_log("gl", "texture array %u: %dx%dx%d in 16 bits", tex, w, h, d);
            internal = GL_RGB5_A1;
        }
    }
    note_memory("glTexImage3D", level, (GLenum)internal, w, h, d, 1);
    int div = shadow_div_for(target, (GLenum)internal, w, h, pixels);
    real_TexImage3D(target, level, internal, w / div, h / div, d, border, format, type, pixels);
}

static void w_TexStorage2D(GLenum target, GLsizei levels, GLenum internal, GLsizei w, GLsizei h)
{
    note_memory("glTexStorage2D", 0, internal, w, h, 1, levels);
    int div = shadow_div_for(target, internal, w, h, NULL);
    real_TexStorage2D(target, levels, internal, w / div, h / div);
}

static void w_TexStorage3D(GLenum target, GLsizei levels, GLenum internal, GLsizei w, GLsizei h, GLsizei d)
{
    note_memory("glTexStorage3D", 0, internal, w, h, d, levels);
    int div = shadow_div_for(target, internal, w, h, NULL);
    real_TexStorage3D(target, levels, internal, w / div, h / div, d);
}

static const struct { const char *name; void **real; void *entry; int textures; } k_entries[] = {
    { "glTexImage3D", (void **)&real_TexImage3D, (void *)w_TexImage3D, 0 },
    { "glTexStorage2D", (void **)&real_TexStorage2D, (void *)w_TexStorage2D, 0 },
    { "glTexStorage3D", (void **)&real_TexStorage3D, (void *)w_TexStorage3D, 0 },
    { "glTexSubImage2D", (void **)&real_TexSubImage2D, (void *)w_TexSubImage2D, 1 },
    { "glTexParameteri", (void **)&real_TexParameteri, (void *)w_TexParameteri, 1 },
};

void *gl_halve_entry(const char *name, void *fn, void *(*resolve)(const char *))
{
    if (!gl_PixelStorei_)
        gl_PixelStorei_ = (void (*)(GLenum, GLint))resolve("glPixelStorei");
    if (strcmp(name, "glBindBuffer") == 0 && g_array_half) {
        *(void **)&real_BindBuffer = fn;
        return (void *)w_BindBuffer;
    }
    if (strcmp(name, "glDeleteBuffers") == 0 && g_array_half) {
        *(void **)&real_DeleteBuffers = fn;
        if (!real_BindBuffer)
            *(void **)&real_BindBuffer = resolve("glBindBuffer");
        return (void *)w_DeleteBuffers;
    }
    if (strcmp(name, "glTexImage3D") == 0 && !real_TexSubImage3D_)
    {
        *(void **)&real_TexSubImage3D_ = resolve("glTexSubImage3D");
        resolve_shrink(resolve);
        *(void **)&real_BindBuffer = resolve("glBindBuffer");
    }
    if (strcmp(name, "glTexSubImage3D") == 0 && g_array_half) {
        *(void **)&real_TexSubImage3D_ = fn;
        resolve_shrink(resolve);
        *(void **)&real_BindBuffer = resolve("glBindBuffer");
        return (void *)w_TexSubImage3D;
    }
    for (size_t i = 0; i < sizeof k_entries / sizeof k_entries[0]; i++) {
        if (strcmp(k_entries[i].name, name) != 0)
            continue;
        if (k_entries[i].textures ? !g_texture_half : g_shadow_div <= 1 && !g_texture_half)
            return NULL;
        *k_entries[i].real = fn;
        return k_entries[i].entry;
    }
    return NULL;
}
