// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only
//
// HYPRISM_GL_CALLS=1: every five seconds, how often the frame's thread calls each GL function and how
// long the calls take on the CPU. Each function gets a small stub that times it without touching its
// arguments (gl_call_enter in trampolines.S).

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "macho.h"

#define MAX_CALLS 700
#define STUB_WORDS 8

static struct { const char *name; void *target; uint64_t ticks, worst; unsigned calls; } g_calls[MAX_CALLS];
static int g_count, g_thread;
static uint32_t *g_stubs;
static _Thread_local struct { uintptr_t back; uint64_t start; int index; } g_stack[8];
static _Thread_local int g_depth;

extern void gl_call_enter(void);

static uint64_t ticks(void)
{
    uint64_t t;
    __asm__ volatile("isb\nmrs %0, cntvct_el0" : "=r"(t));
    return t;
}

void *gl_call_begin(uint64_t index, uintptr_t back)
{
    g_stack[g_depth].back = back;
    g_stack[g_depth].index = (int)index;
    g_stack[g_depth++].start = ticks();
    return g_calls[index].target;
}

uintptr_t gl_call_end(void)
{
    uint64_t now = ticks();
    g_depth--;
    if (gettid() == g_thread) {
        uint64_t took = now - g_stack[g_depth].start;
        int i = g_stack[g_depth].index;
        g_calls[i].ticks += took;
        g_calls[i].calls++;
        if (took > g_calls[i].worst)
            g_calls[i].worst = took;
    }
    return g_stack[g_depth].back;
}

/// The timed entry point for a GL function, or fn itself when the option is off.
void *gl_calls_entry(const char *name, void *fn)
{
    static int enabled = -1;
    if (enabled < 0)
        enabled = getenv("HYPRISM_GL_CALLS") != NULL;
    if (!enabled || !fn || g_count == MAX_CALLS)
        return fn;
    for (int i = 0; i < g_count; i++)
        if (g_calls[i].target == fn)
            return g_stubs + i * STUB_WORDS;
    if (!g_stubs) {
        void *p = mmap(NULL, MAX_CALLS * STUB_WORDS * 4, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED)
            return fn;
        g_stubs = p;
    }
    int i = g_count++;
    g_calls[i].name = strdup(name);
    g_calls[i].target = fn;
    uint32_t *stub = g_stubs + i * STUB_WORDS;
    uint64_t enter = (uint64_t)(uintptr_t)gl_call_enter;
    stub[0] = 0xD2800010u | (uint32_t)i << 5; // mov x16, #i
    stub[1] = 0x58000071u;                    // ldr x17, #12
    stub[2] = 0xD61F0220u;                    // br x17
    stub[3] = 0xD503201Fu;
    memcpy(stub + 4, &enter, sizeof enter);
    __builtin___clear_cache((char *)stub, (char *)(stub + STUB_WORDS));
    return stub;
}

/// Called once per presented frame.
void gl_calls_frame(void)
{
    static unsigned frames;
    static time_t next;
    if (!g_count)
        return;
    g_thread = gettid();
    frames++;
    if (time(NULL) < next)
        return;
    uint64_t frequency;
    __asm__("mrs %0, cntfrq_el0" : "=r"(frequency));
    double ms = 1000.0 / (double)frequency, total = 0;
    unsigned calls = 0;
    for (int i = 0; i < g_count; i++)
        total += (double)g_calls[i].ticks * ms, calls += g_calls[i].calls;
    if (next)
        macho_log("calls", "%u frames: %.0f GL calls, %.2f ms per frame", frames, (double)calls / frames, total / frames);
    for (int n = 0; next && n < 24; n++) {
        int top = -1;
        for (int i = 0; i < g_count; i++)
            if (g_calls[i].ticks && (top < 0 || g_calls[i].ticks > g_calls[top].ticks))
                top = i;
        if (top < 0)
            break;
        macho_log("calls", "  %6.3f ms  %6.1f x  worst %5.2f ms  %s", (double)g_calls[top].ticks * ms / frames,
                  (double)g_calls[top].calls / frames, (double)g_calls[top].worst * ms, g_calls[top].name);
        g_calls[top].ticks = 0;
    }
    for (int i = 0; i < g_count; i++)
        g_calls[i].ticks = g_calls[i].worst = g_calls[i].calls = 0;
    frames = 0;
    next = time(NULL) + 5;
}
