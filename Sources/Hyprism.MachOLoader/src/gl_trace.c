// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only
//
// HYPRISM_GL_TRACE: logs the GL functions the client resolves, the first uploads and framebuffer
// changes, draws into small offscreen viewports, and GL errors (see gl_entry in gl.c).

#include <GLES3/gl3.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "macho.h"

extern GLuint g_current_program; // gl.c
extern float g_viewport_height;
extern GLsizei g_viewport_width;

static GLenum (*gl_GetError)(void);
static void (*gl_GetIntegerv)(GLenum, GLint *);
static void (*gl_TexImage3D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
static void (*gl_TexStorage3D)(GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLsizei);
static void (*gl_TexSubImage3D)(GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLenum, GLenum,
                                const void *);
static void (*gl_TexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
static void (*gl_TexParameteri)(GLenum, GLenum, GLint);
static void (*gl_GenerateMipmap)(GLenum);

static int gl_budget(_Atomic int *n) { return atomic_fetch_add(n, 1) < 40; }

// Share of non-zero bytes in an RGBA8 upload, sampled; -1 when there is no client data.
static int nonzero_percent(const void *pixels, size_t bytes)
{
    if (!pixels || !bytes)
        return -1;
    const uint8_t *p = pixels;
    size_t seen = 0, nonzero = 0;
    for (size_t i = 0; i < bytes && seen < 65536; i += 61, seen++)
        nonzero += p[i] != 0;
    return (int)(nonzero * 100 / seen);
}

static void gl_report(const char *call)
{
    GLenum e = gl_GetError ? gl_GetError() : 0;
    if (e)
        macho_log("gl", "  %s -> GL error %#x", call, e);
}

static void gl_caps_once(void)
{
    static _Atomic int done;
    if (atomic_exchange(&done, 1) || !gl_GetIntegerv)
        return;
    GLint size = 0, layers = 0, units = 0;
    gl_GetIntegerv(0x0D33, &size);   // GL_MAX_TEXTURE_SIZE
    gl_GetIntegerv(0x88FF, &layers); // GL_MAX_ARRAY_TEXTURE_LAYERS
    gl_GetIntegerv(0x8872, &units);  // GL_MAX_TEXTURE_IMAGE_UNITS
    macho_log("gl", "caps: max texture %d, max array layers %d, texture units %d", size, layers, units);
}

static void t_TexImage3D(GLenum target, GLint level, GLint internal, GLsizei w, GLsizei h, GLsizei d, GLint border,
                         GLenum format, GLenum type, const void *pixels)
{
    static _Atomic int n;
    gl_caps_once();
    gl_TexImage3D(target, level, internal, w, h, d, border, format, type, pixels);
    if (gl_budget(&n)) {
        macho_log("gl", "glTexImage3D(target %#x, level %d, internal %#x, %dx%dx%d, format %#x, type %#x, pixels %p, nonzero %d%%)",
                  target, level, internal, w, h, d, format, type, pixels,
                  nonzero_percent(pixels, (size_t)w * h * d * 4));
        gl_report("glTexImage3D");
    }
}

static void t_TexStorage3D(GLenum target, GLsizei levels, GLenum internal, GLsizei w, GLsizei h, GLsizei d)
{
    static _Atomic int n;
    gl_caps_once();
    gl_TexStorage3D(target, levels, internal, w, h, d);
    if (gl_budget(&n)) {
        macho_log("gl", "glTexStorage3D(target %#x, levels %d, internal %#x, %dx%dx%d)", target, levels, internal, w,
                  h, d);
        gl_report("glTexStorage3D");
    }
}

static void t_TexSubImage3D(GLenum target, GLint level, GLint x, GLint y, GLint z, GLsizei w, GLsizei h, GLsizei d,
                            GLenum format, GLenum type, const void *pixels)
{
    static _Atomic int n;
    gl_TexSubImage3D(target, level, x, y, z, w, h, d, format, type, pixels);
    if (atomic_fetch_add(&n, 1) < 400) {
        macho_log("gl", "glTexSubImage3D(target %#x, level %d, at %d,%d,%d, %dx%dx%d, format %#x, type %#x, pixels %p, nonzero %d%%)",
                  target, level, x, y, z, w, h, d, format, type, pixels,
                  nonzero_percent(pixels, (size_t)w * h * d * 4));
        gl_report("glTexSubImage3D");
    }
}

static void t_TexImage2D(GLenum target, GLint level, GLint internal, GLsizei w, GLsizei h, GLint border, GLenum format,
                         GLenum type, const void *pixels)
{
    static _Atomic int n;
    gl_TexImage2D(target, level, internal, w, h, border, format, type, pixels);
    if (gl_budget(&n)) {
        macho_log("gl", "glTexImage2D(target %#x, level %d, internal %#x, %dx%d, format %#x, type %#x, pixels %p)",
                  target, level, internal, w, h, format, type, pixels);
        gl_report("glTexImage2D");
    }
}

static void t_TexParameteri(GLenum target, GLenum pname, GLint param)
{
    static _Atomic int n;
    gl_TexParameteri(target, pname, param);
    if (target == 0x8C1A && gl_budget(&n)) { // GL_TEXTURE_2D_ARRAY only
        macho_log("gl", "glTexParameteri(2D_ARRAY, %#x, %#x)", pname, param);
        gl_report("glTexParameteri");
    }
}

static void t_GenerateMipmap(GLenum target)
{
    static _Atomic int n;
    gl_GenerateMipmap(target);
    if (gl_budget(&n)) {
        macho_log("gl", "glGenerateMipmap(%#x)", target);
        gl_report("glGenerateMipmap");
    }
}

static void (*gl_BindFramebuffer)(GLenum, GLuint);
static void (*gl_FramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
static void (*gl_FramebufferTexture)(GLenum, GLenum, GLuint, GLint);
static void (*gl_FramebufferRenderbuffer)(GLenum, GLenum, GLenum, GLuint);
static void (*gl_RenderbufferStorage)(GLenum, GLenum, GLsizei, GLsizei);
static void (*gl_RenderbufferStorageMultisample)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
static GLenum (*gl_CheckFramebufferStatus)(GLenum);
static void (*gl_DrawElements)(GLenum, GLsizei, GLenum, const void *);
static void (*gl_DrawArrays)(GLenum, GLint, GLsizei);
static void (*gl_DrawElementsInstanced)(GLenum, GLsizei, GLenum, const void *, GLsizei);
static void (*gl_DrawArraysInstanced)(GLenum, GLint, GLsizei, GLsizei);
static void (*gl_DrawElementsBaseVertex)(GLenum, GLsizei, GLenum, const void *, GLint);
static void (*gl_DrawElementsInstancedBaseVertex)(GLenum, GLsizei, GLenum, const void *, GLsizei, GLint);

static GLuint t_current_fb;

static void t_BindFramebuffer(GLenum target, GLuint fb)
{
    static _Atomic int n;
    gl_BindFramebuffer(target, fb);
    t_current_fb = fb;
    if (atomic_fetch_add(&n, 1) < 80) {
        macho_log("gl", "glBindFramebuffer(%#x, %u)", target, fb);
        gl_report("glBindFramebuffer");
    }
}

static void t_FramebufferTexture2D(GLenum target, GLenum attachment, GLenum textarget, GLuint tex, GLint level)
{
    static _Atomic int n;
    gl_FramebufferTexture2D(target, attachment, textarget, tex, level);
    if (gl_budget(&n)) {
        macho_log("gl", "glFramebufferTexture2D(%#x, attachment %#x, %#x, tex %u, level %d) fb %u", target, attachment,
                  textarget, tex, level, t_current_fb);
        gl_report("glFramebufferTexture2D");
    }
}

static void t_FramebufferTexture(GLenum target, GLenum attachment, GLuint tex, GLint level)
{
    static _Atomic int n;
    gl_FramebufferTexture(target, attachment, tex, level);
    if (gl_budget(&n)) {
        macho_log("gl", "glFramebufferTexture(%#x, attachment %#x, tex %u, level %d) fb %u", target, attachment, tex,
                  level, t_current_fb);
        gl_report("glFramebufferTexture");
    }
}

static void t_FramebufferRenderbuffer(GLenum target, GLenum attachment, GLenum rbtarget, GLuint rb)
{
    static _Atomic int n;
    gl_FramebufferRenderbuffer(target, attachment, rbtarget, rb);
    if (gl_budget(&n)) {
        macho_log("gl", "glFramebufferRenderbuffer(%#x, attachment %#x, rb %u) fb %u", target, attachment, rb, t_current_fb);
        gl_report("glFramebufferRenderbuffer");
    }
}

static void t_RenderbufferStorage(GLenum target, GLenum internal, GLsizei w, GLsizei h)
{
    static _Atomic int n;
    gl_RenderbufferStorage(target, internal, w, h);
    if (gl_budget(&n)) {
        macho_log("gl", "glRenderbufferStorage(internal %#x, %dx%d)", internal, w, h);
        gl_report("glRenderbufferStorage");
    }
}

static void t_RenderbufferStorageMultisample(GLenum target, GLsizei samples, GLenum internal, GLsizei w, GLsizei h)
{
    static _Atomic int n;
    gl_RenderbufferStorageMultisample(target, samples, internal, w, h);
    if (gl_budget(&n)) {
        macho_log("gl", "glRenderbufferStorageMultisample(%d samples, internal %#x, %dx%d)", samples, internal, w, h);
        gl_report("glRenderbufferStorageMultisample");
    }
}

static GLenum t_CheckFramebufferStatus(GLenum target)
{
    static _Atomic int n;
    GLenum status = gl_CheckFramebufferStatus(target);
    if (status != 0x8CD5 || gl_budget(&n)) // GL_FRAMEBUFFER_COMPLETE
        macho_log("gl", "glCheckFramebufferStatus(%#x) fb %u -> %#x", target, t_current_fb, status);
    return status;
}

// Draws log when they raise a GL error, and when they target a small offscreen
// viewport (such as the avatar preview).
static void draw_report(const char *call, GLenum mode, GLsizei count)
{
    static _Atomic int n, small;
    GLenum e = gl_GetError ? gl_GetError() : 0;
    if (e && atomic_fetch_add(&n, 1) < 60)
        macho_log("gl", "%s(mode %#x, count %d) fb %u -> GL error %#x", call, mode, count, t_current_fb, e);
    else if (t_current_fb && g_viewport_width && g_viewport_width < 600 && atomic_fetch_add(&small, 1) < 120)
        macho_log("gl", "%s(mode %#x, count %d) fb %u program %u viewport %dx%.0f", call, mode, count, t_current_fb,
                  g_current_program, g_viewport_width, g_viewport_height);
}

static void t_DrawElements(GLenum mode, GLsizei count, GLenum type, const void *indices)
{
    gl_DrawElements(mode, count, type, indices);
    draw_report("glDrawElements", mode, count);
}

static void t_DrawArrays(GLenum mode, GLint first, GLsizei count)
{
    gl_DrawArrays(mode, first, count);
    draw_report("glDrawArrays", mode, count);
}

static void t_DrawElementsInstanced(GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei instances)
{
    gl_DrawElementsInstanced(mode, count, type, indices, instances);
    draw_report("glDrawElementsInstanced", mode, count);
}

static void t_DrawArraysInstanced(GLenum mode, GLint first, GLsizei count, GLsizei instances)
{
    gl_DrawArraysInstanced(mode, first, count, instances);
    draw_report("glDrawArraysInstanced", mode, count);
}

static void t_DrawElementsBaseVertex(GLenum mode, GLsizei count, GLenum type, const void *indices, GLint base)
{
    gl_DrawElementsBaseVertex(mode, count, type, indices, base);
    draw_report("glDrawElementsBaseVertex", mode, count);
}

static void t_DrawElementsInstancedBaseVertex(GLenum mode, GLsizei count, GLenum type, const void *indices,
                                               GLsizei instances, GLint base)
{
    gl_DrawElementsInstancedBaseVertex(mode, count, type, indices, instances, base);
    draw_report("glDrawElementsInstancedBaseVertex", mode, count);
}

static void (*gl_DrawBuffers)(GLsizei, const GLenum *);

static void t_DrawBuffers(GLsizei n, const GLenum *bufs)
{
    static _Atomic int cnt;
    gl_DrawBuffers(n, bufs);
    if (atomic_fetch_add(&cnt, 1) < 60) {
        GLenum status = gl_CheckFramebufferStatus ? gl_CheckFramebufferStatus(0x8D40) : 0;
        macho_log("gl", "glDrawBuffers(%d: %#x %#x %#x %#x) fb %u status %#x", n, n > 0 ? bufs[0] : 0,
                  n > 1 ? bufs[1] : 0, n > 2 ? bufs[2] : 0, n > 3 ? bufs[3] : 0, t_current_fb, status);
        gl_report("glDrawBuffers");
    }
}

void *gl_trace_entry(const char *name, void *fn, void *(*resolve)(const char *))
{
    static _Atomic int listed;
    if (atomic_fetch_add(&listed, 1) < 600)
        macho_log("gl", "resolved %s", name);
    if (!gl_GetError)
        gl_GetError = (GLenum (*)(void))resolve("glGetError");
    if (!gl_GetIntegerv)
        gl_GetIntegerv = (void (*)(GLenum, GLint *))resolve("glGetIntegerv");
#define TRACE(fname) if (strcmp(name, "gl" #fname) == 0) { gl_##fname = fn; return (void *)t_##fname; }
    TRACE(TexImage3D)
    TRACE(TexStorage3D)
    TRACE(TexSubImage3D)
    TRACE(TexImage2D)
    TRACE(TexParameteri)
    TRACE(GenerateMipmap)
    TRACE(BindFramebuffer)
    TRACE(FramebufferTexture2D)
    TRACE(FramebufferTexture)
    TRACE(FramebufferRenderbuffer)
    TRACE(RenderbufferStorage)
    TRACE(RenderbufferStorageMultisample)
    TRACE(CheckFramebufferStatus)
    TRACE(DrawBuffers)
    TRACE(DrawElements)
    TRACE(DrawArrays)
    TRACE(DrawElementsInstanced)
    TRACE(DrawArraysInstanced)
    TRACE(DrawElementsBaseVertex)
    TRACE(DrawElementsInstancedBaseVertex)
#undef TRACE
    return fn;
}
