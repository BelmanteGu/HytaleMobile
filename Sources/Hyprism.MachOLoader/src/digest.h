// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only

// Digest states of crypto.c. They live in the caller's Darwin context structures.

#pragma once

#include <stddef.h>
#include <stdint.h>

struct md5_state { uint32_t h[4]; uint64_t count; uint8_t buf[64]; };
struct sha1_state { uint32_t h[5]; uint64_t count; uint8_t buf[64]; };
struct sha256_state { uint32_t h[8]; uint64_t count; uint8_t buf[64]; };
struct sha512_state { uint64_t h[8]; uint64_t count; uint8_t buf[128]; };

enum { HMAC_SHA1, HMAC_MD5, HMAC_SHA256, HMAC_SHA384, HMAC_SHA512, HMAC_SHA224 };

struct hmac_state {
    uint32_t alg;
    union {
        struct md5_state md5;
        struct sha1_state sha1;
        struct sha256_state sha256;
        struct sha512_state sha512;
    } inner;
    uint8_t opad[128];
};

size_t digest_len(uint32_t alg);
void digest_init(struct hmac_state *h);
void digest_update(struct hmac_state *h, const void *d, size_t n);
void digest_final(struct hmac_state *h, uint8_t *out);
