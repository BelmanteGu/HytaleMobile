// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only

// Shared by gl_tune.c (shadow maps, framebuffers and occlusion passes), gl_halve.c (texture sizes) and
// gl_profile.c (measurements).

#pragma once

#include <GLES3/gl3.h>

#define GL_TIME_ELAPSED_EXT 0x88BF
#define GL_TEXTURE_2D_ARRAY_ 0x8C1A
#define GL_TEXTURE_BINDING_2D_ARRAY_ 0x8C1D
#define GL_DRAW_FRAMEBUFFER_BINDING_ 0x8CA6
#define GL_DRAW_FRAMEBUFFER_ 0x8CA9
#define GL_FRAMEBUFFER_ 0x8D40
#define GL_TEXTURE_BASE_LEVEL_ 0x813C
#define GL_TEXTURE_MAX_LEVEL_ 0x813D
#define GL_READ_FRAMEBUFFER_BINDING_ 0x8CAA

extern int g_shadow_div, g_texture_half, g_array_half, g_profile, g_ao_samples, g_skip_occlusion;
void gl_tune_settings(void);

// Textures made smaller than the game asked, by name, with the divisor.
#define MAX_SCALED 512
struct scaled { GLuint name; int div; };
extern struct scaled g_textures[MAX_SCALED];
extern int g_texture_count;
int find_div(const struct scaled *t, int count, GLuint name);
void set_div(struct scaled *t, int *count, GLuint name, int div);
int shadow_div_for(GLenum target, GLenum internal, GLsizei w, GLsizei h, const void *pixels);

extern void (*gl_GetIntegerv_)(GLenum, GLint *);
GLuint bound(GLenum binding);
GLenum binding_for(GLenum target);
extern GLint g_vp[4]; // the last viewport the game asked for
extern GLuint g_draw_fb;
int skipped_draw(void);

void note_memory(const char *what, GLint level, GLenum internal, GLsizei w, GLsizei h, GLsizei d, GLsizei levels);
void begin_pass(GLuint framebuffer);

// Passes (gl_passes.c).
extern int g_invalidate, g_sun_frames, g_mip_levels;
void gl_passes_program(int discards, int sun);
void gl_passes_begin(void);
void gl_passes_touched(void);
void gl_passes_frame(void);
void gl_passes_forget(GLuint framebuffer);
int gl_passes_draw(GLenum mode, GLsizei count);
void *gl_passes_entry(const char *name, void *fn);

// The wrapper of a GL function, or NULL when the file has none for it.
void *gl_halve_entry(const char *name, void *fn, void *(*resolve)(const char *));
void *gl_profile_entry(const char *name, void *fn);
