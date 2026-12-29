// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only
//
// Compares the replacements of src/cpu_compat.c with the real instructions, on a phone that has them:
//   $CC -O1 -Isrc tests/cpu_compat_test.c src/cpu_compat.c -o cpu_compat_test
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <ucontext.h>
#include "cpu_compat.h"

void macho_log(const char *tag, const char *fmt, ...) { (void)tag; (void)fmt; }

struct state { uint64_t x[4]; __uint128_t v[32]; };
extern void run_block(void (*code)(void), struct state *s);
// x0-x3 and v0-v31 are loaded from the state, the code runs, and they are stored back.
__asm__(".text\n.global run_block\nrun_block:\n"
        "stp x29,x30,[sp,#-16]!\nstp x19,x20,[sp,#-16]!\n"
        "stp q8,q9,[sp,#-32]!\nstp q10,q11,[sp,#-32]!\nstp q12,q13,[sp,#-32]!\nstp q14,q15,[sp,#-32]!\n"
        "mov x19,x1\nmov x20,x0\nadd x9,x19,#32\n"
        "ld1 {v0.16b-v3.16b},[x9],#64\nld1 {v4.16b-v7.16b},[x9],#64\nld1 {v8.16b-v11.16b},[x9],#64\nld1 {v12.16b-v15.16b},[x9],#64\n"
        "ld1 {v16.16b-v19.16b},[x9],#64\nld1 {v20.16b-v23.16b},[x9],#64\nld1 {v24.16b-v27.16b},[x9],#64\nld1 {v28.16b-v31.16b},[x9],#64\n"
        "ldp x0,x1,[x19]\nldp x2,x3,[x19,#16]\nblr x20\nstp x0,x1,[x19]\nstp x2,x3,[x19,#16]\nadd x9,x19,#32\n"
        "st1 {v0.16b-v3.16b},[x9],#64\nst1 {v4.16b-v7.16b},[x9],#64\nst1 {v8.16b-v11.16b},[x9],#64\nst1 {v12.16b-v15.16b},[x9],#64\n"
        "st1 {v16.16b-v19.16b},[x9],#64\nst1 {v20.16b-v23.16b},[x9],#64\nst1 {v24.16b-v27.16b},[x9],#64\nst1 {v28.16b-v31.16b},[x9],#64\n"
        "ldp q14,q15,[sp],#32\nldp q12,q13,[sp],#32\nldp q10,q11,[sp],#32\nldp q8,q9,[sp],#32\n"
        "ldp x19,x20,[sp],#16\nldp x29,x30,[sp],#16\nret\n");

static uint32_t *g_code;
static uintptr_t g_fault;
static void on_fault(int sig, siginfo_t *info, void *context)
{
    (void)sig; (void)info;
    ucontext_t *uc = context;
    g_fault = macho_cpu_original_pc((uintptr_t)uc->uc_mcontext.pc);
    uc->uc_mcontext.pc = g_fault + 4;
}

static void execute(uint32_t insn, int rewrite, struct state *s)
{
    mprotect(g_code, 4096, PROT_READ | PROT_WRITE | PROT_EXEC);
    g_code[0] = insn;
    g_code[1] = 0xD65F03C0; // ret
    __builtin___clear_cache((char *)g_code, (char *)(g_code + 2));
    if (rewrite && !macho_cpu_rewrite((uintptr_t)g_code)) {
        printf("FAIL %08x not rewritten\n", insn);
        exit(1);
    }
    run_block((void (*)(void))g_code, s);
}

int main(void)
{
    static uint64_t memory[2][128];
    int checks = 0;
    g_code = mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    struct sigaction sa = { .sa_sigaction = on_fault, .sa_flags = SA_SIGINFO };
    sigaction(SIGSEGV, &sa, NULL);
    srand(1);
    for (int i = 0; i < 20000; i++) {
        uint32_t r = (uint32_t)rand() ^ ((uint32_t)rand() << 16), insn;
        int kind = i % 5, vector = kind != 0;
        // Few registers, so that operands often coincide.
        uint32_t regs = (r & 7) | (r >> 3 & 7) << 5 | (r >> 6 & 7) << 16, ra = (r >> 9 & 7) << 10;
        switch (kind) {
        case 0: {
            uint32_t size = r >> 12 & 3, opc = r >> 14 & 3;
            if ((size == 3 && opc >= 2) || (size == 2 && opc == 3))
                continue;
            // Aligned: the real instructions fault across 16 bytes, the replacements do not.
            insn = 0x19000000u | size << 30 | opc << 22 | (r >> 16 & 0x1FF & ~((1u << size) - 1)) << 12 | 1 << 5 | (r & 3);
            break;
        }
        case 1: insn = 0xCE000000u | regs | ra; break;
        case 2: insn = 0xCE200000u | regs | ra; break;
        case 3: insn = 0xCE608C00u | regs; break;
        default: insn = 0xCE800000u | regs | (r >> 9 & 63) << 10; break;
        }
        struct state s[2];
        for (size_t b = 0; b < sizeof s[0]; b++)
            ((uint8_t *)&s[0])[b] = (uint8_t)rand();
        for (int k = 0; k < 128; k++)
            memory[0][k] = memory[1][k] = (uint64_t)rand() << 32 ^ (uint64_t)rand();
        s[1] = s[0];
        for (int k = 0; k < 2; k++) {
            uintptr_t base = (uintptr_t)&memory[k][64];
            s[k].x[1] = base;
            execute(insn, k, &s[k]);
            if (s[k].x[1] == base)
                s[k].x[1] = 0;
        }
        if (memcmp(&s[0], &s[1], sizeof s[0]) || memcmp(memory[0], memory[1], sizeof memory[0])) {
            // A store of x1 itself writes the base, which differs between the two runs.
            if (!vector && (insn & 31) == 1 && (insn >> 22 & 3) == 0)
                continue;
            printf("FAIL %08x\n", insn);
            return 1;
        }
        checks++;
    }
    struct state s = { .x = { 0, 0, 0, 0 } };
    execute(0x19400020u | 3u << 30, 1, &s); // ldapur x0, [x1] with x1 = 0
    if (g_fault != (uintptr_t)g_code) {
        printf("FAIL null load reported at %#lx, not %#lx\n", (unsigned long)g_fault, (unsigned long)(uintptr_t)g_code);
        return 1;
    }
    printf("ok: %d comparisons, null load reported at the original instruction\n", checks);
    return 0;
}
