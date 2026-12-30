// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only
#ifndef HYPRISM_CPU_COMPAT_H
#define HYPRISM_CPU_COMPAT_H

#include <stddef.h>
#include <stdint.h>

// Writes the baseline arm64 equivalent of insn to out (at most 7 words) and returns its length, or 0.
int macho_cpu_expand(uint32_t insn, uint32_t *out);

// Runs one SHA-512 instruction on the 32 vector registers; 0 when insn is another instruction.
int macho_cpu_emulate(uint32_t insn, __uint128_t *regs);

// Gives the rewriter page-aligned memory next to the code it will serve.
void macho_cpu_reserve(void *start, size_t bytes);

// Replaces the unsupported instruction at pc; 1 when running pc again now works.
int macho_cpu_rewrite(uintptr_t pc);

// The instruction a rewritten block stands for, when pc is inside one; pc otherwise.
uintptr_t macho_cpu_original_pc(uintptr_t pc);

#endif
