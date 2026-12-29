// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only
//
// Measurements of the client's OpenGL calls (see gl_entry in gl.c).
//
//  - GPU time per program (HYPRISM_GPU_PROFILE=1): a GL_TIME_ELAPSED query runs while each program
//    is in use; every five seconds the most expensive programs are logged with their share of the
//    frame. HYPRISM_DUMP_SHADERS names each program's shaders by number for a closer look.
//  - One frame's render passes (HYPRISM_GL_FRAME), graphics memory (HYPRISM_GL_MEM) and switches to
//    compare effects while the game runs (HYPRISM_TUNE).

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "gl_tune.h"
#include "macho.h"

static int g_mipmap_mask = -1, g_mipmap_index;
static unsigned g_detail_frame;

// HYPRISM_GL_MEM=1 logs every texture and buffer allocation of a megabyte or more, to see what the
// graphics memory goes to. Sizes are the game's, before this file makes any smaller.
void note_memory(const char *what, GLint level, GLenum internal, GLsizei w, GLsizei h, GLsizei d, GLsizei levels)
{
    static int enabled = -1;
    static double total;
    if (enabled < 0)
        enabled = getenv("HYPRISM_GL_MEM") != NULL;
    if (!enabled)
        return;
    double texel;
    switch (internal) {
    case 0x8229: case 0x1903: case 0x8D48: texel = 1; break;                       // R8, RED, STENCIL8
    case 0x822B: case 0x822D: case 0x81A5: case 0x8D62: case 0x8234: texel = 2; break; // RG8, R16F, DEPTH16, RGB565, R16UI
    case 0x881A: case 0x805B: case 0x8230: texel = 8; break;                       // RGBA16F, RGBA16, RG32F
    case 0x8814: texel = 16; break;                                                // RGBA32F
    case 0: texel = 1; break;                                                      // a buffer
    default: texel = 4;
    }
    double mb = texel * w * h * d / 1048576.0 * (levels > 1 ? 4 / 3.0 : 1);
    total += mb;
    if (mb >= 1)
        macho_log("glmem", "%s level %d format %#x %dx%dx%d levels %d: %.1f MB, %.0f MB so far", what, level, internal, w, h, d,
                  levels, mb, total);
}

// ---------------------------------------------------------------------------
// GPU time per program

#define MAX_QUERIES 256
#define MAX_TIMED 256
static void (*q_GenQueries)(GLsizei, GLuint *);
static void (*q_BeginQuery)(GLenum, GLuint);
static void (*q_EndQuery)(GLenum);
static void (*q_GetQueryObjectuiv)(GLuint, GLenum, GLuint *);
static GLuint g_query_pool[MAX_QUERIES];
static GLuint g_query_program[MAX_QUERIES];
static int g_query_head, g_query_tail, g_query_active = -1;
static struct { GLuint program; double ns; unsigned uses; } g_timed[MAX_TIMED];
static int g_timed_count;
static struct timespec g_profile_start;
static unsigned g_profile_frames;

static int profile_ready(void)
{
    static int state;
    if (state)
        return state > 0;
    // The device's own OpenGL ES, under MobileGlues, on the same context and thread.
    void *gles = dlopen("libGLESv3.so", RTLD_NOW);
    const GLubyte *(*get_string)(GLenum) = NULL;
    if (gles) {
        q_GenQueries = (void (*)(GLsizei, GLuint *))dlsym(gles, "glGenQueries");
        q_BeginQuery = (void (*)(GLenum, GLuint))dlsym(gles, "glBeginQuery");
        q_EndQuery = (void (*)(GLenum))dlsym(gles, "glEndQuery");
        q_GetQueryObjectuiv = (void (*)(GLuint, GLenum, GLuint *))dlsym(gles, "glGetQueryObjectuiv");
        get_string = (const GLubyte *(*)(GLenum))dlsym(gles, "glGetString");
    }
    const char *ext = get_string ? (const char *)get_string(GL_EXTENSIONS) : NULL;
    state = q_GenQueries && q_BeginQuery && q_EndQuery && q_GetQueryObjectuiv && ext &&
                    strstr(ext, "GL_EXT_disjoint_timer_query")
                ? 1
                : -1;
    if (state > 0) {
        q_GenQueries(MAX_QUERIES, g_query_pool);
        clock_gettime(CLOCK_MONOTONIC, &g_profile_start);
    }
    macho_log("gl", "GPU profile %s", state > 0 ? "on" : "unavailable (no GL_EXT_disjoint_timer_query)");
    return state > 0;
}

static void add_time(GLuint program, double ns)
{
    for (int i = 0; i < g_timed_count; i++)
        if (g_timed[i].program == program) {
            g_timed[i].ns += ns;
            g_timed[i].uses++;
            return;
        }
    if (g_timed_count < MAX_TIMED)
        g_timed[g_timed_count++] = (typeof(g_timed[0])){ program, ns, 1 };
}

static void collect_results(void)
{
    while (g_query_tail != g_query_head && g_query_tail != g_query_active) {
        GLuint q = g_query_pool[g_query_tail], available = 0, ns = 0;
        q_GetQueryObjectuiv(q, GL_QUERY_RESULT_AVAILABLE, &available);
        if (!available)
            break;
        q_GetQueryObjectuiv(q, GL_QUERY_RESULT, &ns);
        add_time(g_query_program[g_query_tail], ns);
        g_query_tail = (g_query_tail + 1) % MAX_QUERIES;
    }
}

static int by_time(const void *a, const void *b)
{
    double x = ((const typeof(g_timed[0]) *)a)->ns, y = ((const typeof(g_timed[0]) *)b)->ns;
    return x < y ? 1 : x > y ? -1 : 0;
}

static void report_profile(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    double elapsed = (now.tv_sec - g_profile_start.tv_sec) + (now.tv_nsec - g_profile_start.tv_nsec) / 1e9;
    if (elapsed < 5 || g_profile_frames == 0)
        return;
    qsort(g_timed, g_timed_count, sizeof g_timed[0], by_time);
    double total = 0;
    for (int i = 0; i < g_timed_count; i++)
        total += g_timed[i].ns;
    macho_log("gpu", "%u frames, %.2f ms of GPU time per frame in programs", g_profile_frames,
              total / 1e6 / g_profile_frames);
    for (int i = 0; i < g_timed_count && i < 10; i++)
        macho_log("gpu", "  program %u: %.2f ms/frame (%.0f%%), %u uses", g_timed[i].program,
                  g_timed[i].ns / 1e6 / g_profile_frames, total > 0 ? 100 * g_timed[i].ns / total : 0,
                  g_timed[i].uses / g_profile_frames);
    g_timed_count = 0;
    g_profile_frames = 0;
    g_profile_start = now;
}

static void note_program(GLuint program);
static void frame_recorder(void);

/// Called from glUseProgram: times the GPU work done with each program.
void gl_tune_use_program(GLuint program)
{
    gl_tune_settings();
    note_program(program);
    if (!g_profile || !profile_ready())
        return;
    if (g_query_active >= 0) {
        q_EndQuery(GL_TIME_ELAPSED_EXT);
        g_query_active = -1;
    }
    collect_results();
    int next = (g_query_head + 1) % MAX_QUERIES;
    if (!program || next == g_query_tail)
        return; // pool full until results come back
    g_query_program[g_query_head] = program;
    q_BeginQuery(GL_TIME_ELAPSED_EXT, g_query_pool[g_query_head]);
    g_query_active = g_query_head;
    g_query_head = next;
}

// HYPRISM_TUNE=<file>: switches read once a second while the game runs, to compare effects on the same
// view: "occlusion=1", "ao=<samples>".
static void read_switches(void)
{
    static const char *path;
    static int state;
    static time_t last;
    if (!state) {
        path = getenv("HYPRISM_TUNE");
        state = path ? 1 : -1;
    }
    time_t now = time(NULL);
    if (state < 0 || now == last)
        return;
    last = now;
    FILE *f = fopen(path, "r");
    char line[64];
    while (f && fgets(line, sizeof line, f)) {
        int v;
        if (sscanf(line, "occlusion=%d", &v) == 1)
            g_skip_occlusion = !v;
        else if (sscanf(line, "ao=%d", &v) == 1)
            g_ao_samples = v;
        else if (sscanf(line, "mipmaps=%d", &v) == 1)
            g_mipmap_mask = v;
        else if (sscanf(line, "invalidate=%d", &v) == 1)
            g_invalidate = v;
        else if (sscanf(line, "sun=%d", &v) == 1)
            g_sun_frames = v;
        else if (sscanf(line, "miplevels=%d", &v) == 1)
            g_mip_levels = v;
    }
    if (f)
        fclose(f);
}

/// Called once per presented frame.
void gl_calls_frame(void);

void gl_tune_frame(void)
{
    g_mipmap_index = 0;
    gl_passes_frame();
    g_detail_frame++;
    gl_calls_frame();
    frame_recorder();
    read_switches();
    if (g_profile <= 0)
        return;
    g_profile_frames++;
    report_profile();
}

// ---------------------------------------------------------------------------
// One frame's render passes (HYPRISM_GL_FRAME=1): every fifteen seconds the log lists each framebuffer
// the frame drew into, in order, with its size, draws, vertices, programs and GPU time.

#define MAX_PASSES 96
static struct pass {
    GLuint framebuffer, programs[4];
    GLint width, height;
    unsigned draws, vertices, clears, blits;
    int program_count;
} g_passes[MAX_PASSES];
static int g_pass_count, g_recording, g_frame_wanted = -1;
static GLuint g_pass_queries[MAX_PASSES];

static void end_pass_query(void)
{
    if (g_pass_count > 0 && g_pass_count <= MAX_PASSES)
        q_EndQuery(GL_TIME_ELAPSED_EXT);
}

void begin_pass(GLuint framebuffer)
{
    if (!g_recording || (g_pass_count > 0 && g_passes[g_pass_count - 1].framebuffer == framebuffer))
        return;
    end_pass_query();
    if (g_pass_count == MAX_PASSES) {
        g_recording = 0;
        return;
    }
    memset(&g_passes[g_pass_count], 0, sizeof g_passes[0]);
    g_passes[g_pass_count].framebuffer = framebuffer;
    q_BeginQuery(GL_TIME_ELAPSED_EXT, g_pass_queries[g_pass_count]);
    g_pass_count++;
}

static void note_draw(GLsizei count, GLsizei instances)
{
    if (!g_recording || !g_pass_count)
        return;
    struct pass *p = &g_passes[g_pass_count - 1];
    p->draws++;
    p->vertices += (unsigned)count * (unsigned)instances;
    p->width = g_vp[2];
    p->height = g_vp[3];
}

static void note_program(GLuint program)
{
    if (!g_recording || !g_pass_count || !program)
        return;
    struct pass *p = &g_passes[g_pass_count - 1];
    if (p->program_count < 4)
        p->programs[p->program_count] = program;
    p->program_count++;
}

static void frame_recorder(void)
{
    static time_t next;
    static int waiting;
    if (g_frame_wanted < 0)
        g_frame_wanted = getenv("HYPRISM_GL_FRAME") != NULL;
    if (!g_frame_wanted || !profile_ready())
        return;
    if (!g_pass_queries[0])
        q_GenQueries(MAX_PASSES, g_pass_queries);
    if (g_recording) {
        end_pass_query();
        g_recording = 0;
        waiting = 8; // frames until the results are in
        return;
    }
    if (waiting && --waiting == 0) {
        double total = 0;
        for (int i = 0; i < g_pass_count; i++) {
            struct pass *p = &g_passes[i];
            GLuint ns = 0;
            q_GetQueryObjectuiv(g_pass_queries[i], GL_QUERY_RESULT, &ns);
            total += ns / 1e6;
            macho_log("frame", "%2d fb %u %dx%d draws %u vertices %u clears %u blits %u programs %d: %u %u %u %u  %.2f ms", i,
                      p->framebuffer, p->width, p->height, p->draws, p->vertices, p->clears, p->blits, p->program_count,
                      p->programs[0], p->programs[1], p->programs[2], p->programs[3], ns / 1e6);
        }
        macho_log("frame", "%d passes, %.1f ms", g_pass_count, total);
        next = time(NULL) + 15;
        return;
    }
    if (!waiting && time(NULL) >= next) {
        g_pass_count = 0;
        g_recording = 1;
        begin_pass(bound(GL_DRAW_FRAMEBUFFER_BINDING_));
    }
}

static void (*real_Clear)(GLbitfield);
static void (*real_DrawArrays)(GLenum, GLint, GLsizei);
static void (*real_DrawElements)(GLenum, GLsizei, GLenum, const void *);
static void (*real_DrawArraysInstanced)(GLenum, GLint, GLsizei, GLsizei);
static void (*real_DrawElementsInstanced)(GLenum, GLsizei, GLenum, const void *, GLsizei);

static void w_Clear(GLbitfield mask)
{
    if (g_recording && g_pass_count)
        g_passes[g_pass_count - 1].clears++;
    gl_passes_touched();
    real_Clear(mask);
}

static void w_DrawArrays(GLenum mode, GLint first, GLsizei count)
{
    if (skipped_draw() || gl_passes_draw(mode, count))
        return;
    note_draw(count, 1);
    real_DrawArrays(mode, first, count);
}

static void w_DrawElements(GLenum mode, GLsizei count, GLenum type, const void *indices)
{
    if (skipped_draw())
        return;
    note_draw(count, 1);
    gl_passes_touched();
    real_DrawElements(mode, count, type, indices);
}

static void w_DrawArraysInstanced(GLenum mode, GLint first, GLsizei count, GLsizei instances)
{
    if (skipped_draw())
        return;
    note_draw(count, instances);
    gl_passes_touched();
    real_DrawArraysInstanced(mode, first, count, instances);
}

static void w_DrawElementsInstanced(GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei instances)
{
    if (skipped_draw())
        return;
    note_draw(count, instances);
    gl_passes_touched();
    real_DrawElementsInstanced(mode, count, type, indices, instances);
}

static void (*real_BufferData)(GLenum, GLsizeiptr, const void *, GLenum);

static void w_BufferData(GLenum target, GLsizeiptr size, const void *data, GLenum usage)
{
    note_memory("glBufferData", (GLint)target, 0, (GLsizei)(size >> 10), 1024, 1, 1);
    real_BufferData(target, size, data, usage);
}

// The mipmaps and buffer mappings of one frame in every three hundred, with HYPRISM_GL_CALLS, and
// "mipmaps=<mask>" in the switches to leave out the n-th generation of each frame.
static void (*real_GenerateMipmap)(GLenum);
static void *(*real_MapBufferRange)(GLenum, GLintptr, GLsizeiptr, GLbitfield);
static GLboolean (*real_UnmapBuffer)(GLenum);
static void (*q_GetTexLevelParameteriv)(GLenum, GLint, GLenum, GLint *);

static double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}

static void t_GenerateMipmap(GLenum target)
{
    int index = g_mipmap_index++, skip = index < 31 && !(g_mipmap_mask & 1 << index);
    double start = now_ms();
    if (!skip)
        real_GenerateMipmap(target);
    if (g_detail_frame % 300 == 299) {
        GLint w = 0, h = 0, format = 0;
        if (!q_GetTexLevelParameteriv)
            *(void **)&q_GetTexLevelParameteriv = dlsym(dlopen("libGLESv3.so", RTLD_NOW), "glGetTexLevelParameteriv");
        if (q_GetTexLevelParameteriv && target == GL_TEXTURE_2D) {
            q_GetTexLevelParameteriv(target, 0, 0x1000, &w);
            q_GetTexLevelParameteriv(target, 0, 0x1001, &h);
            q_GetTexLevelParameteriv(target, 0, 0x1003, &format);
        }
        macho_log("detail", "mipmap %d: texture %u %dx%d format %#x framebuffer %u%s %.2f ms", index, bound(binding_for(target)), w, h,
                  format, g_draw_fb, skip ? " skipped" : "", now_ms() - start);
    }
}

static struct { GLenum target; GLsizeiptr length; GLbitfield access; } g_mapped;

static void *w_MapBufferRange(GLenum target, GLintptr offset, GLsizeiptr length, GLbitfield access)
{
    g_mapped = (typeof(g_mapped)){ target, length, access };
    return real_MapBufferRange(target, offset, length, access);
}

static GLboolean w_UnmapBuffer(GLenum target)
{
    double start = now_ms();
    GLboolean ok = real_UnmapBuffer(target);
    if (g_detail_frame % 300 == 299)
        macho_log("detail", "unmap target %#x length %zd access %#x: %.2f ms", target, (size_t)g_mapped.length, g_mapped.access,
                  now_ms() - start);
    return ok;
}

void *gl_profile_entry(const char *name, void *fn)
{
    if (getenv("HYPRISM_GL_CALLS")) {
        if (strcmp(name, "glGenerateMipmap") == 0) {
            *(void **)&real_GenerateMipmap = gl_passes_entry(name, fn);
            return (void *)t_GenerateMipmap;
        }
        if (strcmp(name, "glMapBufferRange") == 0) {
            *(void **)&real_MapBufferRange = fn;
            return (void *)w_MapBufferRange;
        }
        if (strcmp(name, "glUnmapBuffer") == 0) {
            *(void **)&real_UnmapBuffer = fn;
            return (void *)w_UnmapBuffer;
        }
    }
    static const struct { const char *name; void **real; void *entry; } entries[] = {
        { "glClear", (void **)&real_Clear, (void *)w_Clear },
        { "glDrawArrays", (void **)&real_DrawArrays, (void *)w_DrawArrays },
        { "glDrawElements", (void **)&real_DrawElements, (void *)w_DrawElements },
        { "glDrawArraysInstanced", (void **)&real_DrawArraysInstanced, (void *)w_DrawArraysInstanced },
        { "glDrawElementsInstanced", (void **)&real_DrawElementsInstanced, (void *)w_DrawElementsInstanced },
    };
    if (strcmp(name, "glBufferData") == 0 && getenv("HYPRISM_GL_MEM")) {
        *(void **)&real_BufferData = fn;
        return (void *)w_BufferData;
    }
    const char *cull = getenv("HYPRISM_HIZ_CULL");
    if (cull && cull[0] == '1')
        g_skip_occlusion = 0;
    for (size_t i = 0; i < sizeof entries / sizeof entries[0]; i++)
        if (strcmp(entries[i].name, name) == 0) {
            *entries[i].real = fn;
            return entries[i].entry;
        }
    return NULL;
}
