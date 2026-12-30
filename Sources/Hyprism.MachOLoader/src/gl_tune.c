// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only

// GPU and memory tuning for the client's OpenGL calls (see gl_entry in gl.c).
//
//  - Shadow maps at a fraction of their size: a square power-of-two depth texture of 1024 or more texels is the
//    sun's shadow map (the screen's depth buffer has the screen's aspect). It is allocated at
//    1/HYPRISM_SHADOW_DIV of its size (default 2; 1 turns it off), and while a framebuffer with such
//    an attachment is bound, glViewport and glScissor are scaled to match. Shaders sample it with
//    normalized coordinates, so they need no change.

#include <GLES3/gl3.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "gl_tune.h"
#include "macho.h"


int g_ao_samples = -1; // ambient occlusion samples per pixel; -1 keeps the game's 4
int g_shadow_div = -1, g_texture_half = -1, g_array_half, g_profile = -1;

void gl_tune_settings(void)
{
    if (g_shadow_div >= 0)
        return;
    const char *s = getenv("HYPRISM_SHADOW_DIV");
    g_shadow_div = s ? atoi(s) : 2;
    if (g_shadow_div < 1 || g_shadow_div > 8)
        g_shadow_div = 1;
    s = getenv("HYPRISM_TEXTURE_HALF");
    g_texture_half = s && s[0] == '1';
    s = getenv("HYPRISM_ARRAY_HALF"); // block textures too, unless 0
    g_array_half = g_texture_half && !(s && s[0] == '0');
    s = getenv("HYPRISM_AO_SAMPLES");
    if (s)
        g_ao_samples = atoi(s);
    s = getenv("HYPRISM_GPU_PROFILE");
    g_profile = s && s[0] == '1';
    if (g_shadow_div > 1)
        macho_log("gl", "shadow maps at 1/%d size (HYPRISM_SHADOW_DIV=1 turns this off)", g_shadow_div);
    if (g_texture_half)
        macho_log("gl", "large textures at half size (HYPRISM_TEXTURE_HALF)");
}

// ---------------------------------------------------------------------------
// Bookkeeping of the textures and framebuffers that were made smaller

struct scaled g_textures[MAX_SCALED];
int g_texture_count;
static struct scaled g_framebuffers[MAX_SCALED];
static int g_framebuffer_count;

int find_div(const struct scaled *t, int count, GLuint name)
{
    for (int i = 0; i < count; i++)
        if (t[i].name == name)
            return t[i].div;
    return 1;
}

void set_div(struct scaled *t, int *count, GLuint name, int div)
{
    for (int i = 0; i < *count; i++)
        if (t[i].name == name) {
            t[i].div = div;
            return;
        }
    if (*count < MAX_SCALED && div > 1) {
        t[*count].name = name;
        t[*count].div = div;
        (*count)++;
    }
}

void (*gl_GetIntegerv_)(GLenum, GLint *);
static int g_bound_fb_div = 1;

GLuint bound(GLenum binding)
{
    GLint v = 0;
    if (gl_GetIntegerv_)
        gl_GetIntegerv_(binding, &v);
    return (GLuint)v;
}

GLenum binding_for(GLenum target)
{
    return target == GL_TEXTURE_2D_ARRAY_ ? GL_TEXTURE_BINDING_2D_ARRAY_ : GL_TEXTURE_BINDING_2D;
}

static int is_depth(GLenum internal)
{
    switch (internal) {
    case 0x1902: // GL_DEPTH_COMPONENT
    case 0x81A5: // GL_DEPTH_COMPONENT16
    case 0x81A6: // GL_DEPTH_COMPONENT24
    case 0x81A7: // GL_DEPTH_COMPONENT32
    case 0x8CAC: // GL_DEPTH_COMPONENT32F
    case 0x84F9: // GL_DEPTH_STENCIL
    case 0x88F0: // GL_DEPTH24_STENCIL8
    case 0x8CAD: // GL_DEPTH32F_STENCIL8
        return 1;
    default:
        return 0;
    }
}

// The divisor for a new texture of this shape, and records it against the bound texture.
int shadow_div_for(GLenum target, GLenum internal, GLsizei w, GLsizei h, const void *pixels)
{
    gl_tune_settings();
    if (g_shadow_div <= 1 || (target != GL_TEXTURE_2D && target != GL_TEXTURE_2D_ARRAY_))
        return 1;
    // A power of two: the depth buffer of a square window (1080x1080) is not a shadow map, and
    // halving it left the scene without a complete framebuffer, drawn as noise (issue #30).
    if (pixels || !is_depth(internal) || w != h || w < 1024 || (w & (w - 1)) != 0) {
        if (g_texture_count)
            set_div(g_textures, &g_texture_count, bound(binding_for(target)), 1);
        return 1;
    }
    GLuint tex = bound(binding_for(target));
    if (find_div(g_textures, g_texture_count, tex) == 1) {
        static int logged;
        if (logged++ < 8)
            macho_log("gl", "shadow map %u: %dx%d -> %dx%d", tex, w, h, w / g_shadow_div, h / g_shadow_div);
    }
    set_div(g_textures, &g_texture_count, tex, g_shadow_div);
    return g_shadow_div;
}

// ---------------------------------------------------------------------------
// Framebuffers drawing into a smaller shadow map

static void (*real_FramebufferTexture)(GLenum, GLenum, GLuint, GLint);
static void (*real_FramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
static void (*real_FramebufferTextureLayer)(GLenum, GLenum, GLuint, GLint, GLint);
static void (*real_BindFramebuffer)(GLenum, GLuint);
static void (*real_Scissor)(GLint, GLint, GLsizei, GLsizei);

static void forget_occlusion(GLuint fb);

static void note_attachment(GLenum target, GLuint texture)
{
    if (target == GL_FRAMEBUFFER_ || target == GL_DRAW_FRAMEBUFFER_)
        forget_occlusion(g_draw_fb), gl_passes_forget(g_draw_fb);
    if (g_texture_count == 0 || (target != GL_FRAMEBUFFER_ && target != GL_DRAW_FRAMEBUFFER_))
        return;
    int div = texture ? find_div(g_textures, g_texture_count, texture) : 1;
    GLuint fb = bound(GL_DRAW_FRAMEBUFFER_BINDING_);
    if (div > 1 || find_div(g_framebuffers, g_framebuffer_count, fb) > 1)
        set_div(g_framebuffers, &g_framebuffer_count, fb, div);
    g_bound_fb_div = find_div(g_framebuffers, g_framebuffer_count, fb);
}

static void w_FramebufferTexture(GLenum target, GLenum attachment, GLuint texture, GLint level)
{
    real_FramebufferTexture(target, attachment, texture, level);
    note_attachment(target, texture);
}

static void w_FramebufferTexture2D(GLenum target, GLenum attachment, GLenum textarget, GLuint texture,
                                   GLint level)
{
    real_FramebufferTexture2D(target, attachment, textarget, texture, level);
    note_attachment(target, texture);
}

static void w_FramebufferTextureLayer(GLenum target, GLenum attachment, GLuint texture, GLint level,
                                      GLint layer)
{
    real_FramebufferTextureLayer(target, attachment, texture, level, layer);
    note_attachment(target, texture);
}

// The last viewport and scissor the game asked for, in its own (full-size) units.
GLint g_vp[4];
static GLint g_sc[4];
static int g_have_vp, g_have_sc;
static void (*real_Viewport_)(GLint, GLint, GLsizei, GLsizei);

/// Called by gl.c's glViewport with the game's rectangle, before it is scaled.
void gl_tune_note_viewport(GLint x, GLint y, GLsizei w, GLsizei h)
{
    g_vp[0] = x, g_vp[1] = y, g_vp[2] = w, g_vp[3] = h;
    g_have_vp = 1;
}

// Framebuffers the occlusion pyramid is drawn into. The test that reads it is off (HiZCullVS in gl.c),
// so everything drawn there, some 150 000 vertices a frame, is skipped. A framebuffer is known by the
// programs used on it, and forgotten when it gets another attachment.
#define MAX_OCCLUSION 8
static GLuint g_occlusion_fb[MAX_OCCLUSION];
GLuint g_draw_fb;
static int g_occlusion_count;
int g_skip_occlusion = 1;

static int occlusion_index(GLuint fb)
{
    for (int i = 0; i < g_occlusion_count; i++)
        if (g_occlusion_fb[i] == fb)
            return i;
    return -1;
}

static void forget_occlusion(GLuint fb)
{
    int i = occlusion_index(fb);
    if (i >= 0)
        g_occlusion_fb[i] = g_occlusion_fb[--g_occlusion_count];
}

static int g_occlusion_program;

/// Called for every program used, with whether it builds the occlusion pyramid.
void gl_tune_occlusion_program(int builds)
{
    g_occlusion_program = builds;
    if (builds && g_draw_fb && g_occlusion_count < MAX_OCCLUSION && occlusion_index(g_draw_fb) < 0) {
        g_occlusion_fb[g_occlusion_count++] = g_draw_fb;
        static int logged;
        if (logged++ < 4)
            macho_log("gl", "occlusion pass on framebuffer %u skipped", g_draw_fb);
    }
}

int skipped_draw(void)
{
    return g_skip_occlusion && (g_occlusion_program || (g_occlusion_count && occlusion_index(g_draw_fb) >= 0));
}

static void w_BindFramebuffer(GLenum target, GLuint fb)
{
    real_BindFramebuffer(target, fb);
    if (target != GL_FRAMEBUFFER_ && target != GL_DRAW_FRAMEBUFFER_)
        return;
    g_draw_fb = fb;
    gl_passes_begin();
    begin_pass(fb);
    int div = g_framebuffer_count ? find_div(g_framebuffers, g_framebuffer_count, fb) : 1;
    if (div == g_bound_fb_div)
        return;
    g_bound_fb_div = div;
    // A viewport set before the bind belongs to the new target's scale.
    if (g_have_vp && real_Viewport_)
        real_Viewport_(g_vp[0] / div, g_vp[1] / div, g_vp[2] / div, g_vp[3] / div);
    if (g_have_sc && real_Scissor)
        real_Scissor(g_sc[0] / div, g_sc[1] / div, g_sc[2] / div, g_sc[3] / div);
}

/// The divisor for viewport and scissor rectangles on the bound draw framebuffer.
int gl_tune_viewport_div(void)
{
    return g_bound_fb_div;
}

static void w_Scissor(GLint x, GLint y, GLsizei w, GLsizei h)
{
    g_sc[0] = x, g_sc[1] = y, g_sc[2] = w, g_sc[3] = h;
    g_have_sc = 1;
    int div = g_bound_fb_div;
    real_Scissor(x / div, y / div, w / div, h / div);
}

// ---------------------------------------------------------------------------
// Copies and clears of a part of a texture. The game keeps shadow cascades from one frame to the
// next and moves or clears regions of the shadow map in its full-size units.

static void (*real_Blit)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);
static void (*real_CopyTexSubImage2D)(GLenum, GLint, GLint, GLint, GLint, GLint, GLsizei, GLsizei);

static int framebuffer_div(GLenum binding)
{
    return g_framebuffer_count ? find_div(g_framebuffers, g_framebuffer_count, bound(binding)) : 1;
}

static void w_BlitFramebuffer(GLint sx0, GLint sy0, GLint sx1, GLint sy1, GLint dx0, GLint dy0, GLint dx1,
                              GLint dy1, GLbitfield mask, GLenum filter)
{
    int s = framebuffer_div(GL_READ_FRAMEBUFFER_BINDING_), d = framebuffer_div(GL_DRAW_FRAMEBUFFER_BINDING_);
    static int logged;
    if (mask & 0x100 && logged < 6) {
        logged++;
        macho_log("gl", "depth blit %d,%d-%d,%d (1/%d) -> %d,%d-%d,%d (1/%d)", sx0, sy0, sx1, sy1, s, dx0, dy0, dx1, dy1, d);
    }
    real_Blit(sx0 / s, sy0 / s, sx1 / s, sy1 / s, dx0 / d, dy0 / d, dx1 / d, dy1 / d, mask, filter);
}

static void w_CopyTexSubImage2D(GLenum target, GLint level, GLint tx, GLint ty, GLint x, GLint y, GLsizei w, GLsizei h)
{
    int s = framebuffer_div(GL_READ_FRAMEBUFFER_BINDING_);
    int d = g_texture_count ? find_div(g_textures, g_texture_count, bound(binding_for(target))) : 1;
    static int logged;
    if (logged < 6) {
        logged++;
        macho_log("gl", "copy %d,%d %dx%d (1/%d) -> %d,%d (1/%d)", x, y, w, h, s, tx, ty, d);
    }
    if (s != d)
        macho_log("gl", "copy between scales 1/%d and 1/%d is wrong", s, d);
    real_CopyTexSubImage2D(target, level, tx / d, ty / d, x / s, y / s, w / d, h / d);
}

// glClearTexSubImage has an empty body in MobileGlues. Clears the region through a framebuffer.
static struct {
    void (*GenFramebuffers)(GLsizei, GLuint *);
    void (*BindFramebuffer)(GLenum, GLuint);
    void (*FramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
    void (*FramebufferTextureLayer)(GLenum, GLenum, GLuint, GLint, GLint);
    void (*ClearBufferfv)(GLenum, GLint, const GLfloat *);
    void (*Scissor)(GLint, GLint, GLsizei, GLsizei);
    void (*Enable)(GLenum);
    void (*Disable)(GLenum);
    GLboolean (*IsEnabled)(GLenum);
    void (*DepthMask)(GLboolean);
    void (*ColorMask)(GLboolean, GLboolean, GLboolean, GLboolean);
    void (*GetBooleanv)(GLenum, GLboolean *);
    GLenum (*CheckFramebufferStatus)(GLenum);
} c;

static void w_ClearTexSubImage(GLuint texture, GLint level, GLint x, GLint y, GLint z, GLsizei w, GLsizei h, GLsizei d,
                               GLenum format, GLenum type, const void *data)
{
    int div = find_div(g_textures, g_texture_count, texture), depth = format == GL_DEPTH_COMPONENT;
    static int logged;
    if (logged < 6) {
        logged++;
        macho_log("gl", "clear texture %u level %d %d,%d,%d %dx%dx%d (1/%d) format %#x type %#x", texture, level, x, y, z,
                  w, h, d, div, format, type);
    }
    GLfloat value[4] = { 0 };
    int components = format == GL_RED ? 1 : format == GL_RG ? 2 : format == GL_RGB ? 3 : format == GL_RGBA ? 4 : depth;
    if (data && type == GL_FLOAT)
        memcpy(value, data, (size_t)components * sizeof(GLfloat));
    else if (data && type == GL_UNSIGNED_BYTE)
        for (int i = 0; i < components; i++)
            value[i] = ((const uint8_t *)data)[i] / 255.0f;
    else if (data && depth && type == GL_UNSIGNED_INT)
        value[0] = (GLfloat)(*(const uint32_t *)data / 4294967295.0);
    else if (data)
        components = 0;
    if (!components || !c.GenFramebuffers) {
        macho_log("gl", "clear of format %#x type %#x not supported", format, type);
        return;
    }

    static GLuint framebuffers[2];
    if (!framebuffers[0])
        c.GenFramebuffers(2, framebuffers);
    GLuint before = bound(GL_DRAW_FRAMEBUFFER_BINDING_);
    GLint box[4];
    GLboolean mask[4], scissor = c.IsEnabled(GL_SCISSOR_TEST);
    gl_GetIntegerv_(GL_SCISSOR_BOX, box);
    c.GetBooleanv(depth ? GL_DEPTH_WRITEMASK : GL_COLOR_WRITEMASK, mask);
    c.BindFramebuffer(GL_DRAW_FRAMEBUFFER_, framebuffers[depth]);
    c.Enable(GL_SCISSOR_TEST);
    c.Scissor(x / div, y / div, w / div, h / div);
    if (depth)
        c.DepthMask(GL_TRUE);
    else
        c.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    GLenum attachment = depth ? GL_DEPTH_ATTACHMENT : GL_COLOR_ATTACHMENT0;
    for (GLint layer = z; layer < z + d; layer++) {
        if (layer > 0 || d > 1)
            c.FramebufferTextureLayer(GL_DRAW_FRAMEBUFFER_, attachment, texture, level, layer);
        else
            c.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER_, attachment, GL_TEXTURE_2D, texture, level);
        static int reported;
        GLenum status = c.CheckFramebufferStatus(GL_DRAW_FRAMEBUFFER_);
        if (status != GL_FRAMEBUFFER_COMPLETE && reported++ < 4)
            macho_log("gl", "clear of texture %u: framebuffer status %#x", texture, status);
        c.ClearBufferfv(depth ? GL_DEPTH : GL_COLOR, 0, value);
    }
    c.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER_, attachment, GL_TEXTURE_2D, 0, 0);
    if (depth)
        c.DepthMask(mask[0]);
    else
        c.ColorMask(mask[0], mask[1], mask[2], mask[3]);
    c.Scissor(box[0], box[1], box[2], box[3]);
    if (!scissor)
        c.Disable(GL_SCISSOR_TEST);
    c.BindFramebuffer(GL_DRAW_FRAMEBUFFER_, before);
}

static void *region_entry(const char *name, void *fn, void *(*resolve)(const char *))
{
    if (strcmp(name, "glBlitFramebuffer") == 0) {
        *(void **)&real_Blit = fn;
        return (void *)w_BlitFramebuffer;
    }
    if (strcmp(name, "glCopyTexSubImage2D") == 0) {
        *(void **)&real_CopyTexSubImage2D = fn;
        return (void *)w_CopyTexSubImage2D;
    }
    if (strcmp(name, "glClearTexSubImage") != 0)
        return NULL;
#define RESOLVE(f) *(void **)&c.f = resolve("gl" #f)
    RESOLVE(BindFramebuffer);
    RESOLVE(FramebufferTexture2D);
    RESOLVE(FramebufferTextureLayer);
    RESOLVE(ClearBufferfv);
    RESOLVE(Scissor);
    RESOLVE(Enable);
    RESOLVE(Disable);
    RESOLVE(IsEnabled);
    RESOLVE(DepthMask);
    RESOLVE(ColorMask);
    RESOLVE(GetBooleanv);
    RESOLVE(CheckFramebufferStatus);
    RESOLVE(GenFramebuffers);
#undef RESOLVE
    return (void *)w_ClearTexSubImage;
}

// ---------------------------------------------------------------------------

static const struct { const char *name; void **real; void *entry; } k_entries[] = {
    { "glFramebufferTexture", (void **)&real_FramebufferTexture, (void *)w_FramebufferTexture },
    { "glFramebufferTexture2D", (void **)&real_FramebufferTexture2D, (void *)w_FramebufferTexture2D },
    { "glFramebufferTextureLayer", (void **)&real_FramebufferTextureLayer, (void *)w_FramebufferTextureLayer },
    { "glBindFramebuffer", (void **)&real_BindFramebuffer, (void *)w_BindFramebuffer },
    { "glScissor", (void **)&real_Scissor, (void *)w_Scissor },
};

/// Wraps the GL entry points this file tunes; returns `fn` for the others.
void *gl_tune_entry(const char *name, void *fn, void *(*resolve)(const char *))
{
    gl_tune_settings();
    if (!gl_GetIntegerv_)
        gl_GetIntegerv_ = (void (*)(GLenum, GLint *))resolve("glGetIntegerv");
    if (!real_Viewport_)
        real_Viewport_ = (void (*)(GLint, GLint, GLsizei, GLsizei))resolve("glViewport");
    void *region = region_entry(name, fn, resolve);
    if (!region)
        region = gl_halve_entry(name, fn, resolve);
    if (!region)
        region = gl_profile_entry(name, fn);
    if (!region)
        region = gl_passes_entry(name, fn);
    if (region)
        return region;
    for (size_t i = 0; i < sizeof k_entries / sizeof k_entries[0]; i++) {
        if (strcmp(k_entries[i].name, name) != 0)
            continue;
        if (g_shadow_div <= 1)
            return fn;
        *k_entries[i].real = fn;
        return k_entries[i].entry;
    }
    return fn;
}
