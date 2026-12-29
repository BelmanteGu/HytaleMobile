// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only
//
// Darwin functions the .NET 11 client and its libraries import beyond the ones the older clients did.

#define _GNU_SOURCE
#include <arpa/inet.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

#include "macho.h"

int shim_snprintf_stack(char *buf, size_t n, const char *fmt, void *slots); // posix.c
extern int apple_snprintf_chk(char *, size_t, int, size_t, const char *, ...); // trampolines.S

int shim_snprintf_chk_stack(char *buf, size_t n, int flag, size_t size, const char *fmt, void *slots)
{
    (void)flag; (void)size;
    return shim_snprintf_stack(buf, n, fmt, slots);
}

// Darwin's sendto is a sendmsg with one buffer, whose address conversion net.c has.
struct sendto_header {
    const void *name;
    uint32_t name_length;
    struct iovec *buffers;
    int count;
    void *control;
    uint32_t control_length;
    int flags;
};

static ssize_t apple_sendto(int fd, const void *data, size_t size, int flags, const void *addr, uint32_t length)
{
    static ssize_t (*send_message)(int, const struct sendto_header *, int);
    if (!send_message)
        send_message = (ssize_t (*)(int, const struct sendto_header *, int))shim_lookup("_sendmsg$NOCANCEL", NULL);
    struct iovec buffer = { (void *)data, size };
    struct sendto_header header = { .name = addr, .name_length = addr ? length : 0, .buffers = &buffer, .count = 1 };
    return send_message(fd, &header, flags);
}

static int apple_inet_pton(int family, const char *text, void *out)
{
    return inet_pton(family == 30 ? AF_INET6 : family, text, out);
}

// when: NOW (0), FOREVER (~0) or an earlier result, in mach_absolute_time nanoseconds.
static uint64_t (*mach_time)(void);

static uint64_t apple_dispatch_time(uint64_t when, int64_t delta)
{
    if (!mach_time)
        mach_time = (uint64_t (*)(void))shim_lookup("_mach_absolute_time", NULL);
    return when == ~0ULL ? when : (when ? when : mach_time()) + (uint64_t)delta;
}

// Darwin passes the context before the comparison function, and first to it.
static _Thread_local struct { void *context; int (*compare)(void *, const void *, const void *); } g_sort;

static int compare_with_context(const void *a, const void *b) { return g_sort.compare(g_sort.context, a, b); }

static void apple_qsort_r(void *base, size_t count, size_t size, void *context,
                          int (*compare)(void *, const void *, const void *))
{
    __typeof__(g_sort) outer = g_sort;
    g_sort.context = context;
    g_sort.compare = compare;
    qsort(base, count, size, compare_with_context);
    g_sort = outer;
}

#define DIRECT(fn) { "_" #fn, (void *)fn }
#define NOCANCEL(fn) { "_" #fn "$NOCANCEL", (void *)fn }

const struct shim darwin_extra_shims[] = {
    DIRECT(acos), DIRECT(atan), DIRECT(exp), DIRECT(exp2), DIRECT(log10),
    DIRECT(mlock), DIRECT(munlock), DIRECT(clock), DIRECT(fputc), DIRECT(strlcpy),
    NOCANCEL(writev), NOCANCEL(readv), NOCANCEL(fsync),
    { "___snprintf_chk", (void *)apple_snprintf_chk },
    { "_sendto$NOCANCEL", (void *)apple_sendto },
    { "_inet_pton", (void *)apple_inet_pton },
    { "_dispatch_time", (void *)apple_dispatch_time },
    { "_qsort_r", (void *)apple_qsort_r },
};
const size_t darwin_extra_shims_count = SHIM_COUNT(darwin_extra_shims);
