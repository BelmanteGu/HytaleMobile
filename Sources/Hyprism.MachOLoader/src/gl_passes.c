// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only
//
// Cheaper render passes for tile-based GPUs (see gl_entry in gl.c).
//
//  - A pass that covers its whole target with one triangle does not need the old contents, which a phone
//    otherwise reads back into tile memory: they are invalidated first (HYPRISM_INVALIDATE=0: off).
//  - The sun occlusion estimate (512x256) and its history (256x1) drive the slow change of fog brightness
//    between caves and daylight. The client rebuilds them with all their mipmaps, a render pass per level,
//    in every frame. HYPRISM_SUN_FRAMES=3 does it in one frame of three; off (1) by default, because a dark
//    temple once filled with daylight fog while it was on, and the cause was not settled.
//  - Scene copies for water keep HYPRISM_MIP_LEVELS (4) levels below the first instead of nine.

#include <GLES3/gl31.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gl_tune.h"
#include "macho.h"

int g_invalidate = 1, g_sun_frames = 1, g_mip_levels = 4;
static unsigned g_frame;
static int g_program_discards, g_program_sun, g_pass_started;

static struct {
    void (*GetTexLevelParameteriv)(GLenum, GLint, GLenum, GLint *);
    void (*GetFramebufferAttachmentParameteriv)(GLenum, GLenum, GLenum, GLint *);
    void (*InvalidateFramebuffer)(GLenum, GLsizei, const GLenum *);
    void (*GetIntegerv)(GLenum, GLint *);
    void (*GetBooleanv)(GLenum, GLboolean *);
    GLboolean (*IsEnabled)(GLenum);
    void (*TexParameteri)(GLenum, GLenum, GLint);
    void (*BindTexture)(GLenum, GLuint);
} d; // the driver's own functions, on the same context
static void (*real_GenerateMipmap)(GLenum);

static int driver_ready(void)
{
    static int state;
    if (!state) {
        void *gles = dlopen("libGLESv3.so", RTLD_NOW);
#define LOAD(f) *(void **)&d.f = gles ? dlsym(gles, "gl" #f) : NULL
        LOAD(GetTexLevelParameteriv);
        LOAD(GetFramebufferAttachmentParameteriv);
        LOAD(InvalidateFramebuffer);
        LOAD(GetIntegerv);
        LOAD(GetBooleanv);
        LOAD(IsEnabled);
        LOAD(TexParameteri);
        LOAD(BindTexture);
#undef LOAD
        state = d.GetTexLevelParameteriv && d.GetFramebufferAttachmentParameteriv && d.InvalidateFramebuffer && d.GetIntegerv &&
                        d.GetBooleanv && d.IsEnabled && d.TexParameteri && d.BindTexture ? 1 : -1;
        const char *s = getenv("HYPRISM_INVALIDATE");
        if (s)
            g_invalidate = atoi(s);
        s = getenv("HYPRISM_SUN_FRAMES");
        if (s)
            g_sun_frames = atoi(s);
        s = getenv("HYPRISM_MIP_LEVELS");
        if (s)
            g_mip_levels = atoi(s);
    }
    return state > 0;
}

/// Called for every program used: whether its fragment shader discards, and whether it estimates the sun occlusion.
void gl_passes_program(int discards, int sun)
{
    g_program_discards = discards;
    g_program_sun = sun;
}

void gl_passes_begin(void) { g_pass_started = 0; }
void gl_passes_touched(void) { g_pass_started = 1; }
void gl_passes_frame(void) { g_frame++; }

static int sun_rests(void) { return g_sun_frames > 1 && g_frame % (unsigned)g_sun_frames != 0; }

// The size of each framebuffer's first colour texture, looked up again when its attachments change.
#define MAX_SIZES 128
static struct { GLuint framebuffer; GLint width, height; } g_sizes[MAX_SIZES];
static int g_size_count;

void gl_passes_forget(GLuint framebuffer)
{
    for (int i = 0; i < g_size_count; i++)
        if (g_sizes[i].framebuffer == framebuffer)
            g_sizes[i--] = g_sizes[--g_size_count];
}

static int covers_target(void)
{
    int i = 0;
    while (i < g_size_count && g_sizes[i].framebuffer != g_draw_fb)
        i++;
    if (i == g_size_count) {
        GLint type = 0, name = 0, level = 0, w = 0, h = 0, before = 0;
        if (g_size_count == MAX_SIZES)
            g_size_count = i = 0;
        d.GetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &type);
        if (type == GL_TEXTURE) {
            d.GetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &name);
            d.GetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LEVEL, &level);
            d.GetIntegerv(GL_TEXTURE_BINDING_2D, &before);
            d.BindTexture(GL_TEXTURE_2D, (GLuint)name);
            d.GetTexLevelParameteriv(GL_TEXTURE_2D, level, GL_TEXTURE_WIDTH, &w);
            d.GetTexLevelParameteriv(GL_TEXTURE_2D, level, GL_TEXTURE_HEIGHT, &h);
            d.BindTexture(GL_TEXTURE_2D, (GLuint)before);
        }
        g_sizes[i].framebuffer = g_draw_fb;
        g_sizes[i].width = w;
        g_sizes[i].height = h;
        g_size_count++;
    }
    GLint viewport[4];
    d.GetIntegerv(GL_VIEWPORT, viewport);
    return g_sizes[i].width > 0 && viewport[0] == 0 && viewport[1] == 0 && viewport[2] >= g_sizes[i].width &&
           viewport[3] >= g_sizes[i].height;
}

/// Called before each draw; 1 when the draw should be left out.
int gl_passes_draw(GLenum mode, GLsizei count)
{
    int first = !g_pass_started;
    g_pass_started = 1;
    if (!g_draw_fb || !driver_ready())
        return 0;
    if (g_program_sun && sun_rests())
        return 1;
    if (!first || !g_invalidate || count != 3 || mode != GL_TRIANGLES || g_program_discards || d.IsEnabled(GL_BLEND) ||
        d.IsEnabled(GL_SCISSOR_TEST) || d.IsEnabled(GL_DEPTH_TEST) || d.IsEnabled(GL_STENCIL_TEST))
        return 0;
    GLboolean mask[4] = { 0 };
    d.GetBooleanv(GL_COLOR_WRITEMASK, mask);
    if (mask[0] && mask[1] && mask[2] && mask[3] && covers_target()) {
        static const GLenum colour = GL_COLOR_ATTACHMENT0;
        d.InvalidateFramebuffer(GL_DRAW_FRAMEBUFFER, 1, &colour);
    }
    return 0;
}

static void w_GenerateMipmap(GLenum target)
{
    if (target != GL_TEXTURE_2D || !driver_ready()) {
        real_GenerateMipmap(target);
        return;
    }
    GLint w = 0, h = 0, format = 0, last = 0;
    d.GetTexLevelParameteriv(target, 0, GL_TEXTURE_WIDTH, &w);
    d.GetTexLevelParameteriv(target, 0, GL_TEXTURE_HEIGHT, &h);
    d.GetTexLevelParameteriv(target, 0, GL_TEXTURE_INTERNAL_FORMAT, &format);
    if (format == GL_R8 && ((w == 512 && h == 256) || (w == 256 && h == 1))) {
        if (!sun_rests())
            real_GenerateMipmap(target);
        return;
    }
    // Only a texture that is drawn into: the others are generated once and need every level.
    static struct { GLuint name; int uses, levels; } seen[16];
    GLuint name = bound(GL_TEXTURE_BINDING_2D);
    int i = 0;
    while (i < 16 && seen[i].name && seen[i].name != name)
        i++;
    if (i < 16) {
        seen[i].name = name;
        if (++seen[i].uses > 30 && w > 256 && g_mip_levels > 0 && seen[i].levels != g_mip_levels) {
            last = g_mip_levels;
            d.TexParameteri(target, GL_TEXTURE_MAX_LEVEL, last);
            macho_log("gl", "texture %u (%dx%d) keeps %d mipmap levels", name, w, h, last);
            seen[i].levels = last;
        }
    }
    real_GenerateMipmap(target);
}

void *gl_passes_entry(const char *name, void *fn)
{
    if (strcmp(name, "glGenerateMipmap") != 0)
        return NULL;
    *(void **)&real_GenerateMipmap = fn;
    return (void *)w_GenerateMipmap;
}
