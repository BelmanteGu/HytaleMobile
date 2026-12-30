// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only
//
// Runs code built for Apple silicon on Arm cores without FEAT_LRCPC2 (LDAPUR, STLUR), FEAT_SHA3
// (EOR3, BCAX, RAX1, XAR) or FEAT_SHA512, such as Cortex-A78, A77, A76 and A55.
//
// The first time such an instruction raises SIGILL it is replaced with a branch to a small block
// that does the same with instructions every arm64 core has, so it traps once and not on every run.
// The memory access happens in the block, not in the signal handler: a null reference still reaches
// the .NET runtime as a fault, with the pc of the original instruction (macho_cpu_original_pc).
//
// The case was found and first solved, by emulation, by jh6618360-crypto on a Moto G54 (PR #28).
// HYPRISM_CPU_COMPAT=force rewrites them all at load, to test the blocks on a core that has them.

#include <errno.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "cpu_compat.h"
#include "macho.h"

#define BLOCK_WORDS 8
#define POOL_BYTES (1u << 20) // of a pool found by probing
#define MAX_POOLS 48
#define BRANCH_REACH ((int64_t)127 << 20)

struct pool {
    uint32_t *code;
    uint32_t blocks;
    uintptr_t *site;                   // the instruction each block replaces
    _Atomic uint32_t used;
};

static struct pool g_pools[MAX_POOLS];
static _Atomic int g_pool_count;
static atomic_flag g_lock = ATOMIC_FLAG_INIT;

int macho_cpu_expand(uint32_t insn, uint32_t *out)
{
    unsigned rd = insn & 31, rn = (insn >> 5) & 31, ra = (insn >> 10) & 31, rm = (insn >> 16) & 31;

    if ((insn & 0x3F200C00u) == 0x19000000u) { // LDAPUR*, STLUR*: same fields as LDUR*, STUR*
        unsigned size = insn >> 30, opc = (insn >> 22) & 3;
        if ((size == 3 && opc >= 2) || (size == 2 && opc == 3))
            return 0;
        uint32_t plain = insn ^ (0x19000000u ^ 0x38000000u);
        if (opc == 0) {
            out[0] = 0xD5033BBF; // dmb ish
            out[1] = plain;
        } else {
            out[0] = plain;
            out[1] = 0xD50339BF; // dmb ishld
        }
        return 2;
    }

    if ((insn & 0x3FFFFC00u) == 0x38BFC000u) { // LDAPR*: LDAR* orders at least as strongly
        out[0] = (insn & 0xC00003FFu) | 0x08DFFC00u;
        return 1;
    }

    int eor3 = (insn & 0xFFE08000u) == 0xCE000000u, bcax = (insn & 0xFFE08000u) == 0xCE200000u;
    int rax1 = (insn & 0xFFE0FC00u) == 0xCE608C00u, xar = (insn & 0xFFE00000u) == 0xCE800000u;
    if (!eor3 && !bcax && !rax1 && !xar)
        return 0;
    // A spare vector register, saved on the stack around the block.
    unsigned t = 0;
    while (t == rd || t == rn || t == rm || ((eor3 || bcax) && t == ra))
        t++;
#define EOR(d, n, m) (0x6E201C00u | (m) << 16 | (n) << 5 | (d))
    int n = 0;
    out[n++] = 0x3C9F0FE0u | t; // str qT, [sp, #-16]!
    if (eor3) {
        out[n++] = EOR(t, rn, rm);
        out[n++] = EOR(rd, t, ra);
    } else if (bcax) {
        out[n++] = 0x4E601C00u | ra << 16 | rm << 5 | t; // bic T, rm, ra
        out[n++] = EOR(rd, rn, t);
    } else if (rax1) {
        out[n++] = 0x4EE08400u | rm << 16 | rm << 5 | t; // add T.2d, rm.2d, rm.2d
        out[n++] = 0x6F414400u | rm << 5 | t;            // sri T.2d, rm.2d, #63
        out[n++] = EOR(rd, rn, t);
    } else {
        unsigned imm = (insn >> 10) & 63;
        out[n++] = EOR(t, rn, rm);
        if (imm) {
            out[n++] = 0x4F005400u | (64 + 64 - imm) << 16 | t << 5 | rd; // shl rd.2d, T.2d, #(64 - imm)
            out[n++] = 0x6F004400u | (128 - imm) << 16 | t << 5 | rd;     // sri rd.2d, T.2d, #imm
        } else {
            out[n++] = 0x4EA01C00u | t << 16 | t << 5 | rd; // mov rd, T
        }
    }
    out[n++] = 0x3CC107E0u | t; // ldr qT, [sp], #16
#undef EOR
    return n;
}

static uint64_t ror(uint64_t x, int n) { return x >> n | x << (64 - n); }
static uint64_t sigma(uint64_t x, int a, int b, int c) { return ror(x, a) ^ ror(x, b) ^ ror(x, c); }

// FEAT_SHA512. Only handshakes run these, a few hundred at a time, so they stay in the signal handler.
int macho_cpu_emulate(uint32_t insn, __uint128_t *regs)
{
    uint64_t w[2], x[2], y[2], r[2];
    memcpy(w, &regs[insn & 31], 16);
    memcpy(x, &regs[insn >> 5 & 31], 16);
    memcpy(y, &regs[insn >> 16 & 31], 16);
    if ((insn & 0xFFE0FC00u) == 0xCE608000u) { // SHA512H Qd, Qn, Vm.2D
        r[1] = ((y[1] & x[0]) ^ (~y[1] & x[1])) + sigma(y[1], 14, 18, 41) + w[1];
        uint64_t t = r[1] + y[0];
        r[0] = ((t & y[1]) ^ (~t & x[0])) + sigma(t, 14, 18, 41) + w[0];
    } else if ((insn & 0xFFE0FC00u) == 0xCE608400u) { // SHA512H2 Qd, Qn, Vm.2D
        r[1] = ((x[0] & y[1]) ^ (x[0] & y[0]) ^ (y[1] & y[0])) + sigma(y[0], 28, 34, 39) + w[1];
        r[0] = ((r[1] & y[0]) ^ (r[1] & y[1]) ^ (y[1] & y[0])) + sigma(r[1], 28, 34, 39) + w[0];
    } else if ((insn & 0xFFFFFC00u) == 0xCEC08000u) { // SHA512SU0 Vd.2D, Vn.2D
        r[0] = w[0] + (ror(w[1], 1) ^ ror(w[1], 8) ^ w[1] >> 7);
        r[1] = w[1] + (ror(x[0], 1) ^ ror(x[0], 8) ^ x[0] >> 7);
    } else if ((insn & 0xFFE0FC00u) == 0xCE608800u) { // SHA512SU1 Vd.2D, Vn.2D, Vm.2D
        for (int i = 0; i < 2; i++)
            r[i] = w[i] + (ror(x[i], 19) ^ ror(x[i], 61) ^ x[i] >> 6) + y[i];
    } else {
        return 0;
    }
    memcpy(&regs[insn & 31], r, 16);
    return 1;
}

static int in_reach(uintptr_t from, uintptr_t to)
{
    int64_t d = (int64_t)(to - from);
    return d > -BRANCH_REACH && d < BRANCH_REACH;
}

static uint32_t branch(uintptr_t from, uintptr_t to)
{
    return 0x14000000u | (((uint32_t)((int64_t)(to - from) >> 2)) & 0x03FFFFFFu);
}

static struct pool *add_pool(void *code, size_t bytes)
{
    int count = atomic_load(&g_pool_count);
    uint32_t blocks = (uint32_t)(bytes / (BLOCK_WORDS * 4));
    if (count == MAX_POOLS)
        return NULL;
    uintptr_t *site = mmap(NULL, blocks * sizeof *site, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (site == MAP_FAILED)
        return NULL;
    g_pools[count].code = code;
    g_pools[count].blocks = blocks;
    g_pools[count].site = site;
    atomic_store(&g_pool_count, count + 1);
    return &g_pools[count];
}

// Memory mapped right after an image, so that its code always has blocks within reach.
void macho_cpu_reserve(void *start, size_t bytes)
{
    if (mprotect(start, bytes, PROT_READ | PROT_WRITE | PROT_EXEC) != 0 || !add_pool(start, bytes))
        macho_log("cpu", "cannot reserve %zu bytes at %p: %s", bytes, start, strerror(errno));
}

static struct pool *pool_near(uintptr_t pc)
{
    int count = atomic_load(&g_pool_count);
    for (int i = 0; i < count; i++) {
        struct pool *p = &g_pools[i];
        if (atomic_load(&p->used) < p->blocks && in_reach(pc, (uintptr_t)p->code) &&
            in_reach(pc, (uintptr_t)(p->code + p->blocks * BLOCK_WORDS)))
            return p;
    }
    // The kernel takes a free address hint as it is; probe outwards from the code.
    uintptr_t base = pc & ~(uintptr_t)(POOL_BYTES - 1);
    for (int64_t step = 1; step < 124; step++) {
        for (int side = -1; side <= 1; side += 2) {
            void *hint = (void *)(base + (uintptr_t)(side * step * (int64_t)POOL_BYTES));
            void *p = mmap(hint, POOL_BYTES, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (p == MAP_FAILED)
                continue;
            if (in_reach(pc, (uintptr_t)p) && in_reach(pc, (uintptr_t)p + POOL_BYTES)) {
                return add_pool(p, POOL_BYTES);
            }
            munmap(p, POOL_BYTES);
        }
    }
    return NULL;
}

// The block that holds pc, if any.
static struct pool *pool_of(uintptr_t pc, uint32_t *block)
{
    int count = atomic_load(&g_pool_count);
    for (int i = 0; i < count; i++) {
        uintptr_t base = (uintptr_t)g_pools[i].code;
        if (pc >= base && pc < base + (uintptr_t)g_pools[i].blocks * BLOCK_WORDS * 4) {
            *block = (uint32_t)((pc - base) / (BLOCK_WORDS * 4));
            return &g_pools[i];
        }
    }
    return NULL;
}

uintptr_t macho_cpu_original_pc(uintptr_t pc)
{
    uint32_t block;
    struct pool *p = pool_of(pc, &block);
    return p && block < atomic_load(&p->used) ? p->site[block] : pc;
}

int macho_cpu_rewrite(uintptr_t pc)
{
    static _Atomic int rewritten, unknown;
    uint32_t *where = (uint32_t *)pc, words[BLOCK_WORDS];
    int ok = 0;
    while (atomic_flag_test_and_set_explicit(&g_lock, memory_order_acquire))
        ;
    uint32_t insn = __atomic_load_n(where, __ATOMIC_ACQUIRE), block;
    if ((insn & 0xFC000000u) == 0x14000000u &&
        pool_of(pc + (uintptr_t)((int64_t)((int32_t)(insn << 6) >> 6) * 4), &block)) {
        ok = 1; // another thread got here first
        goto out;
    }
    int n = macho_cpu_expand(insn, words);
    if (!n) {
        if (atomic_fetch_add(&unknown, 1) < 8)
            macho_log("cpu", "this CPU lacks instruction %08x at %#lx", insn, (unsigned long)pc);
        goto out;
    }
    struct pool *p = pool_near(pc);
    if (!p) {
        macho_log("cpu", "no memory within a branch of %#lx", (unsigned long)pc);
        goto out;
    }
    block = atomic_load(&p->used);
    uint32_t *code = p->code + block * BLOCK_WORDS;
    memcpy(code, words, (size_t)n * 4);
    code[n] = branch((uintptr_t)(code + n), pc + 4);
    __builtin___clear_cache((char *)code, (char *)(code + n + 1));
    p->site[block] = pc;
    atomic_store(&p->used, block + 1);

    // The page stays executable throughout: other threads may be running it.
    uintptr_t size = (uintptr_t)getpagesize(), page = pc & ~(size - 1);
    if (mprotect((void *)page, size, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        macho_log("cpu", "mprotect %#lx: %s", (unsigned long)page, strerror(errno));
        goto out;
    }
    __atomic_store_n(where, branch(pc, (uintptr_t)code), __ATOMIC_RELEASE);
    __builtin___clear_cache((char *)where, (char *)(where + 1));
    mprotect((void *)page, size, PROT_READ | PROT_EXEC);
    ok = 1;
    int k = atomic_fetch_add(&rewritten, 1) + 1;
    if (k <= 4 || (k & (k - 1)) == 0)
        macho_log("cpu", "instruction %08x at %#lx rewritten for this CPU (%d so far)", insn, (unsigned long)pc, k);
out:
    atomic_flag_clear_explicit(&g_lock, memory_order_release);
    return ok;
}
