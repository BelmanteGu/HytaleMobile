// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only
//
// Hashing for clients built with .NET 11 or later (Hytale 0.8), whose Apple crypto layer is written
// in Swift over CryptoKit (System.Security.Cryptography.Native.Apple/pal_swiftbindings.swift in
// dotnet/runtime). CryptoKit is generic Swift with its own ABI, but the layer's entry points take plain integers and
// pointers, so the loader replaces those: it finds them in the client and points them at the digests of crypto.c.
//
// The client has no symbols. An entry point is a native function that managed code calls and is told
// apart by the CryptoKit functions it calls itself, which stay the same from one build to the next.

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "digest.h"
#include "macho.h"

// The CryptoKit imports that tell the entry points apart. They resolve to these functions, which no
// longer run once the entry points are replaced.
enum { MARK_METADATA, MARK_COUNT, MARK_INIT, MARK_UPDATE, MARK_FINALIZE, MARK_CAST, MARKS };

#define MARKER(name, symbol)                                                                      \
    static uint64_t name(void)                                                                    \
    {                                                                                             \
        macho_log("crypto", "%s has no implementation", symbol);                                  \
        return 0;                                                                                 \
    }
MARKER(mark_metadata, "CryptoKit.SHA512Digest metadata")
MARKER(mark_count, "CryptoKit.MD5.byteCount")
MARKER(mark_init, "CryptoKit.MD5.init")
MARKER(mark_update, "CryptoKit.HashFunction.update")
MARKER(mark_finalize, "CryptoKit.HashFunction.finalize")
MARKER(mark_cast, "swift_dynamicCast")

const struct shim dotnet_crypto_shims[] = {
    { "_$s9CryptoKit12SHA512DigestVMa", (void *)mark_metadata },
    { "_$s9CryptoKit8InsecureO3MD5V9byteCountSivgZ", (void *)mark_count },
    { "_$s9CryptoKit8InsecureO3MD5VAEycfC", (void *)mark_init },
    { "_$s9CryptoKit12HashFunctionPAAE6update4datayqd___t10Foundation12DataProtocolRd__lF", (void *)mark_update },
    { "_$s9CryptoKit12HashFunctionP8finalize6DigestQzyFTj", (void *)mark_finalize },
    { "_swift_dynamicCast", (void *)mark_cast },
};
const size_t dotnet_crypto_shims_count = SHIM_COUNT(dotnet_crypto_shims);

// The entry points' replacements, with the layer's return values. Algorithms are PAL_HashAlgorithm.

static int dotnet_algorithm(int32_t algorithm, uint32_t *alg)
{
    static const uint32_t algorithms[] = { HMAC_MD5, HMAC_SHA1, HMAC_SHA256, HMAC_SHA384, HMAC_SHA512 };
    if (algorithm < 1 || algorithm > 5)
        return 0;
    *alg = algorithms[algorithm - 1];
    return 1;
}

static int32_t dotnet_digest_one_shot(int32_t algorithm, const void *data, int32_t length, uint8_t *out, int32_t out_length, int32_t *digest)
{
    struct hmac_state h;
    if (!digest || !out || algorithm < 0 || algorithm > 5)
        return -1;
    *digest = 0;
    if (!dotnet_algorithm(algorithm, &h.alg))
        return -1;
    *digest = (int32_t)digest_len(h.alg);
    if (out_length < *digest)
        return -1;
    digest_init(&h);
    if (data && length > 0)
        digest_update(&h, data, (size_t)length);
    digest_final(&h, out);
    return 1;
}

static void *dotnet_digest_create(int32_t algorithm, int32_t *digest)
{
    uint32_t alg;
    if (!digest)
        return NULL;
    if (!dotnet_algorithm(algorithm, &alg)) {
        *digest = 0;
        return NULL;
    }
    struct hmac_state *h = calloc(1, sizeof *h);
    if (!h)
        return NULL;
    h->alg = alg;
    digest_init(h);
    *digest = (int32_t)digest_len(alg);
    return h;
}

static int32_t dotnet_digest_update(struct hmac_state *h, const void *data, int32_t length)
{
    if (length == 0)
        return 1;
    if (!h || !data || length < 0)
        return -1;
    digest_update(h, data, (size_t)length);
    return 1;
}

static int32_t dotnet_digest_reset(struct hmac_state *h)
{
    if (!h)
        return -1;
    digest_init(h);
    return 1;
}

static int32_t dotnet_digest_final(struct hmac_state *h, uint8_t *out, int32_t length)
{
    if (!h || !out || length < (int32_t)digest_len(h->alg))
        return -1;
    digest_final(h, out);
    return dotnet_digest_reset(h);
}

static int32_t dotnet_digest_current(const struct hmac_state *h, uint8_t *out, int32_t length)
{
    if (!h || !out || length < (int32_t)digest_len(h->alg))
        return -1;
    struct hmac_state copy = *h;
    digest_final(&copy, out);
    return 1;
}

static void *dotnet_digest_clone(const struct hmac_state *h)
{
    struct hmac_state *copy = h ? malloc(sizeof *copy) : NULL;
    if (copy)
        *copy = *h;
    return copy;
}

struct function {
    uint32_t start;
    uint8_t marks;                  // bit per MARK_*
    uint8_t managed;                // called from managed code
};

static size_t function_of(const struct function *f, size_t count, uint32_t offset)
{
    size_t low = 0, high = count;
    while (high - low > 1) {
        size_t mid = (low + high) / 2;
        if (f[mid].start <= offset)
            low = mid;
        else
            high = mid;
    }
    return low;
}

static uint32_t branch_target(uint32_t insn, uint32_t offset)
{
    return offset + (uint32_t)(((int32_t)(insn << 6) >> 6) * 4);
}

static void replace(struct macho_image *image, uint32_t offset, const char *name, void *with)
{
    uint32_t code[4] = { 0x58000050, 0xD61F0200 }; // ldr x16, #8; br x16
    uint64_t address = (uint64_t)(uintptr_t)with;
    memcpy(code + 2, &address, sizeof address);
    memcpy(image->base + offset, code, sizeof code);
    __builtin___clear_cache((char *)image->base + offset, (char *)image->base + offset + sizeof code);
    macho_log("crypto", "%s at +%#x", name, offset);
}

// starts is LC_FUNCTION_STARTS.
static void replace_entry_points(struct macho_image *image, const uint8_t *starts, size_t starts_size)
{
    size_t text_size = 0, stubs_size = 0, managed_size = 0;
    const uint8_t *text = macho_find_section(image, "__TEXT", "__text", &text_size);
    const uint8_t *stubs = macho_find_section(image, "__TEXT", "__stubs", &stubs_size);
    const uint8_t *managed = macho_find_section(image, "__TEXT", "__managedcode", &managed_size);
    if (!text || !stubs || !managed || !starts)
        return;
    uint32_t text_start = (uint32_t)(text - image->base), stubs_start = (uint32_t)(stubs - image->base);

    // Which stubs jump to a marker: adrp x16; ldr x16, [x16, #n]; br x16.
    void *const markers[MARKS] = { mark_metadata, mark_count, mark_init, mark_update, mark_finalize, mark_cast };
    size_t stub_count = stubs_size / 12;
    uint8_t *stub_marks = calloc(stub_count, 1);
    int found = 0;
    for (size_t i = 0; i < stub_count; i++) {
        const uint32_t *insn = (const uint32_t *)(stubs + i * 12);
        if ((insn[0] & 0x9F00001F) != 0x90000010 || (insn[1] & 0xFFC003FF) != 0xF9400210)
            continue;
        int64_t pages = (int64_t)((int32_t)((insn[0] >> 5 & 0x7FFFF) << 13) >> 13) * 4 + (insn[0] >> 29 & 3);
        uintptr_t slot = ((uintptr_t)insn & ~(uintptr_t)4095) + (uintptr_t)(pages * 4096) + (insn[1] >> 10 & 0xFFF) * 8;
        if (slot < (uintptr_t)image->base || slot + 8 > (uintptr_t)image->base + image->size)
            continue;
        for (int k = 0; k < MARKS; k++)
            if (*(void **)slot == markers[k]) {
                stub_marks[i] = (uint8_t)(1 << k);
                found++;
            }
    }
    if (!found) {
        free(stub_marks);
        return;
    }

    struct function *f = calloc(starts_size + 1, sizeof *f);
    size_t count = 0;
    uint32_t offset = 0;
    for (const uint8_t *p = starts, *end = starts + starts_size; p < end;) {
        uint32_t delta = 0;
        int shift = 0;
        do
            delta |= (uint32_t)(*p & 0x7F) << shift, shift += 7;
        while (*p++ & 0x80 && p < end);
        if (!delta)
            break;
        offset += delta;
        if (offset >= text_start && offset < text_start + text_size)
            f[count++].start = offset;
    }

    uint32_t low = UINT32_MAX, high = 0;
    for (uint32_t i = 0; count && i < text_size; i += 4) {
        uint32_t insn = *(const uint32_t *)(text + i);
        if ((insn & 0x7C000000) != 0x14000000)
            continue;
        uint32_t stub = branch_target(insn, text_start + i) - stubs_start;
        if (stub >= stubs_size || !stub_marks[stub / 12])
            continue;
        struct function *owner = &f[function_of(f, count, text_start + i)];
        owner->marks |= stub_marks[stub / 12];
        if (owner->start < low)
            low = owner->start;
        if (owner->start > high)
            high = owner->start;
    }
    free(stub_marks);

    // The functions between them that managed code calls, in the order of the source file.
    uint32_t managed_start = (uint32_t)(managed - image->base), past = high + 0x1000;
    for (uint32_t i = 0; low < high && i + 4 <= managed_size; i += 4) {
        uint32_t insn = *(const uint32_t *)(managed + i);
        if ((insn & 0xFC000000) != 0x94000000)
            continue;
        uint32_t target = branch_target(insn, managed_start + i);
        if (target < low || target > past)
            continue;
        struct function *callee = &f[function_of(f, count, target)];
        if (callee->start == target)
            callee->managed = 1;
    }

    int finals = 0, helpers = 0, current = 0;
    for (size_t i = 0; i < count; i++) {
        if (!f[i].managed)
            continue;
        uint8_t m = f[i].marks;
        uint32_t at = f[i].start;
        if (m & 1 << MARK_METADATA)
            replace(image, at, "DigestOneShot", dotnet_digest_one_shot);
        else if (m & 1 << MARK_COUNT)
            replace(image, at, "DigestCreate", dotnet_digest_create);
        else if (m & 1 << MARK_UPDATE)
            replace(image, at, "DigestUpdate", dotnet_digest_update);
        else if (m & 1 << MARK_CAST && m & 1 << MARK_INIT)
            replace(image, at, "DigestReset", dotnet_digest_reset);
        else if (m & 1 << MARK_FINALIZE && !finals++)
            replace(image, at, "DigestFinal", dotnet_digest_final);
        else if (m & 1 << MARK_FINALIZE && !current++)
            replace(image, at, "DigestCurrent", dotnet_digest_current);
        else if (!m && finals && !current && helpers == 0 && ++helpers)
            replace(image, at, "DigestFree", free);
        else if (!m && finals && !current && helpers == 1 && ++helpers)
            replace(image, at, "DigestClone", dotnet_digest_clone);
        else
            macho_log("crypto", "unsupported .NET crypto function at +%#x (marks %#x)", at, m);
    }
    free(f);
}

/// Runs after binding and before the segments are protected.
void macho_replace_dotnet_crypto(struct macho_image *image)
{
    FOREACH_CMD(image->header, lc)
        if (lc->cmd == LC_FUNCTION_STARTS) {
            struct linkedit_data_command *starts = (struct linkedit_data_command *)lc;
            replace_entry_points(image, macho_linkedit_data(image, starts->dataoff), starts->datasize);
        }
}
