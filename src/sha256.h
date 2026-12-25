/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct
{
    uint32_t h[8];
    uint64_t length;
    uint8_t block[64];
} Sha256;
void sha256_start(Sha256 *s);
void sha256_add(Sha256 *s, const void *data, size_t size);
void sha256_end(Sha256 *s, uint8_t out[32]);
