// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only

#include <stdlib.h>
#include <string.h>
#include <sys/auxv.h>

#include "cpu_compat.h"
#include "macho.h"

// Answers hw.optional.* from what this CPU has (Linux HWCAP bits).
int macho_cpu_has(const char *name)
{
    if (strstr(name, "FEAT_LRCPC2")) return 1; // the .NET runtime refuses to start without it; cpu_compat.c supplies it
    unsigned long hc[3] = { 0, getauxval(AT_HWCAP), getauxval(AT_HWCAP2) };

    // { name, bit, which HWCAP word (1 or 2; 0 = never) }
    static const struct { const char *key; int bit; int which; } t[] = {
        { "FEAT_LRCPC",        15, 1 },
        { "FEAT_FlagM2",        7, 2 },
        { "FEAT_FlagM",        27, 1 },
        { "FEAT_DPB2",          0, 2 },
        { "FEAT_DPB",          16, 1 },
        { "FEAT_SHA512",       21, 1 },
        { "armv8_2_sha512",    21, 1 },
        { "FEAT_SHA3",         17, 1 },
        { "armv8_2_sha3",      17, 1 },
        { "FEAT_FCMA",         14, 1 },
        { "armv8_3_compnum",   14, 1 },
        { "FEAT_JSCVT",        13, 1 },
        { "FEAT_SB",           29, 1 },
        { "FEAT_SSBS",         28, 1 },
        { "FEAT_DIT",          24, 1 },
        { "FEAT_FHM",          23, 1 },
        { "armv8_2_fhm",       23, 1 },
        { "FEAT_DotProd",      20, 1 },
        { "FEAT_LSE",           8, 1 },
        { "armv8_1_atomics",    8, 1 },
        { "FEAT_FP16",          9, 1 },
        { "neon_fp16",          9, 1 },
        { "FEAT_RDM",          12, 1 },
        { "FEAT_FRINTTS",       8, 2 },
        { "FEAT_BF16",         14, 2 },
        { "FEAT_I8MM",         13, 2 },
        { "FEAT_BTI",          17, 2 },
        { "FEAT_PAuth",        30, 1 },
        { "FEAT_FPAC",          0, 0 },
        { "FEAT_SME",           0, 0 },
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        if (strstr(name, t[i].key)) {
            if (t[i].which == 0) return 0;
            return (hc[t[i].which] >> t[i].bit) & 1UL ? 1 : 0;
        }
    }
    return 1;
}

// HYPRISM_CPU_COMPAT=force: use the replacements of cpu_compat.c even where the CPU does not need them.
void macho_cpu_force(struct macho_image *image)
{
    const char *mode = getenv("HYPRISM_CPU_COMPAT");
    if (!mode || strcmp(mode, "force") != 0)
        return;
    size_t size = 0;
    static const char *const sections[] = { "__text", "__managedcode" };
    int count = 0;
    for (int s = 0; s < 2; s++) {
        uint32_t *code = macho_find_section(image, "__TEXT", sections[s], &size), words[8];
        for (size_t i = 0; code && i < size / 4; i++)
            if (macho_cpu_expand(code[i], words))
                count += macho_cpu_rewrite((uintptr_t)&code[i]);
    }
    macho_log("cpu", "forced: %d instructions rewritten", count);
}
