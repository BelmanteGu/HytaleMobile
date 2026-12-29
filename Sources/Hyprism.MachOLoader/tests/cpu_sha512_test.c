// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only
//
// Compares macho_cpu_emulate with the CPU's SHA-512 instructions, on an Apple silicon Mac:
//   cc -O1 -Isrc tests/cpu_sha512_test.c src/cpu_compat.c -o /tmp/sha512test && /tmp/sha512test
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cpu_compat.h"

void macho_log(const char *tag, const char *fmt, ...) { (void)tag; (void)fmt; }

#define REAL(name, text, code)                                                                    \
    static void name(__uint128_t *v)                                                              \
    {                                                                                             \
        __asm__ volatile("ldp q0, q1, [%0]\nldr q2, [%0, #32]\n.arch_extension sha3\n" text       \
                         "\nstr q0, [%0]" : : "r"(v) : "v0", "v1", "v2", "memory");               \
    }                                                                                             \
    enum { name##_code = (int)code };
REAL(h, "sha512h q0, q1, v2.2d", 0xCE628020u)
REAL(h2, "sha512h2 q0, q1, v2.2d", 0xCE628420u)
REAL(su0, "sha512su0 v0.2d, v1.2d", 0xCEC08020u)
REAL(su1, "sha512su1 v0.2d, v1.2d, v2.2d", 0xCE628820u)

int main(void)
{
    static const struct { const char *name; void (*real)(__uint128_t *); uint32_t code; } k[] = {
        { "sha512h", h, (uint32_t)h_code }, { "sha512h2", h2, (uint32_t)h2_code },
        { "sha512su0", su0, (uint32_t)su0_code }, { "sha512su1", su1, (uint32_t)su1_code },
    };
    for (int i = 0; i < 400000; i++) {
        __uint128_t a[32] = { 0 }, b[32];
        arc4random_buf(a, 48);
        memcpy(b, a, sizeof b);
        k[i % 4].real(a);
        if (!macho_cpu_emulate(k[i % 4].code, b) || memcmp(a, b, sizeof a)) {
            printf("FAIL %s\n", k[i % 4].name);
            return 1;
        }
    }
    puts("ok: 400000 comparisons");
    return 0;
}
