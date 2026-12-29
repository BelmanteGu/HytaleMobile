// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only
//
// Large streaming buffers that stay mapped.
//
// Every frame the client maps a whole 24 MB buffer without synchronization, writes a little of it and
// unmaps it. On a desktop that is free; on a Mali-G52 the driver cleans the CPU caches for all 24 MB at
// each unmap, 3 to 4 ms of the frame's thread. A buffer of a megabyte or more that is allocated empty
// is given coherent storage and mapped once instead: glMapBufferRange returns that address, and
// glUnmapBuffer has nothing to do. HYPRISM_PERSISTENT_BUFFERS=0 turns it off.

#include <GLES3/gl3.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>

#include "macho.h"

#define PERSISTENT_BIT 0x0040
#define COHERENT_BIT 0x0080
#define MAX_BUFFERS 32
#define MAX_TARGETS 16
#define LARGE (1 << 20)

static struct { GLuint name; GLsizeiptr size; char *address; } g_buffers[MAX_BUFFERS];
static int g_count;
static _Thread_local struct { GLenum target; GLuint name; } g_bound[MAX_TARGETS];

static void (*real_BindBuffer)(GLenum, GLuint);
static void (*real_DeleteBuffers)(GLsizei, const GLuint *);
static void (*real_BufferData)(GLenum, GLsizeiptr, const void *, GLenum);
static void *(*real_MapBufferRange)(GLenum, GLintptr, GLsizeiptr, GLbitfield);
static GLboolean (*real_UnmapBuffer)(GLenum);
static void (*gl_BufferStorage)(GLenum, GLsizeiptr, const void *, GLbitfield);

static int persistent(GLenum target)
{
    for (int t = 0; g_count && t < MAX_TARGETS && g_bound[t].target; t++)
        if (g_bound[t].target == target)
            for (int i = 0; g_bound[t].name && i < g_count; i++)
                if (g_buffers[i].name == g_bound[t].name)
                    return i;
    return -1;
}

static void w_BindBuffer(GLenum target, GLuint buffer)
{
    for (int t = 0; t < MAX_TARGETS; t++)
        if (g_bound[t].target == target || !g_bound[t].target) {
            g_bound[t].target = target;
            g_bound[t].name = buffer;
            break;
        }
    real_BindBuffer(target, buffer);
}

static void w_DeleteBuffers(GLsizei n, const GLuint *buffers)
{
    for (GLsizei k = 0; k < n; k++) {
        for (int i = 0; buffers[k] && i < g_count; i++)
            if (g_buffers[i].name == buffers[k])
                g_buffers[i--] = g_buffers[--g_count];
        for (int t = 0; t < MAX_TARGETS; t++)
            if (g_bound[t].name == buffers[k])
                g_bound[t].name = 0;
    }
    real_DeleteBuffers(n, buffers);
}

static void w_BufferData(GLenum target, GLsizeiptr size, const void *data, GLenum usage)
{
    int known = persistent(target);
    if (known >= 0) {
        if (size != g_buffers[known].size || data)
            macho_log("gl", "persistent buffer %u cannot change from %zd to %zd bytes", g_buffers[known].name,
                      (size_t)g_buffers[known].size, (size_t)size);
        return;
    }
    GLuint name = 0;
    for (int t = 0; t < MAX_TARGETS && g_bound[t].target; t++)
        if (g_bound[t].target == target)
            name = g_bound[t].name;
    if (data || size < LARGE || !name || g_count == MAX_BUFFERS || usage == GL_STATIC_DRAW) {
        real_BufferData(target, size, data, usage);
        return;
    }
    GLbitfield access = GL_MAP_WRITE_BIT | PERSISTENT_BIT | COHERENT_BIT;
    gl_BufferStorage(target, size, NULL, access);
    char *address = real_MapBufferRange(target, 0, size, access);
    macho_log("gl", "buffer %u of %zd bytes %s mapped", name, (size_t)size, address ? "stays" : "could not be");
    if (!address)
        return;
    g_buffers[g_count].name = name;
    g_buffers[g_count].size = size;
    g_buffers[g_count++].address = address;
}

static void *w_MapBufferRange(GLenum target, GLintptr offset, GLsizeiptr length, GLbitfield access)
{
    int i = persistent(target);
    return i >= 0 ? g_buffers[i].address + offset : real_MapBufferRange(target, offset, length, access);
}

static GLboolean w_UnmapBuffer(GLenum target)
{
    return persistent(target) >= 0 ? GL_TRUE : real_UnmapBuffer(target);
}

/// Wraps the buffer functions; returns fn for the others.
void *gl_buffers_entry(const char *name, void *fn, void *(*resolve)(const char *))
{
    static const struct { const char *name; void **real; void *entry; } entries[] = {
        { "glBindBuffer", (void **)&real_BindBuffer, (void *)w_BindBuffer },
        { "glDeleteBuffers", (void **)&real_DeleteBuffers, (void *)w_DeleteBuffers },
        { "glBufferData", (void **)&real_BufferData, (void *)w_BufferData },
        { "glMapBufferRange", (void **)&real_MapBufferRange, (void *)w_MapBufferRange },
        { "glUnmapBuffer", (void **)&real_UnmapBuffer, (void *)w_UnmapBuffer },
    };
    static int state;
    if (!state) {
        const char *setting = getenv("HYPRISM_PERSISTENT_BUFFERS");
        void *gles = dlopen("libGLESv3.so", RTLD_NOW);
        const char *(*get_string)(GLenum) = gles ? (const char *(*)(GLenum))dlsym(gles, "glGetString") : NULL;
        const char *extensions = get_string ? get_string(GL_EXTENSIONS) : NULL;
        if (!extensions)
            return fn; // no context yet: ask again with the next function
        *(void **)&gl_BufferStorage = resolve("glBufferStorage");
        *(void **)&real_MapBufferRange = resolve("glMapBufferRange");
        state = strstr(extensions, "GL_EXT_buffer_storage") && gl_BufferStorage && real_MapBufferRange && !(setting && setting[0] == '0') ? 1 : -1;
    }
    for (size_t i = 0; state > 0 && i < sizeof entries / sizeof entries[0]; i++)
        if (strcmp(entries[i].name, name) == 0) {
            *entries[i].real = fn;
            return entries[i].entry;
        }
    return fn;
}
