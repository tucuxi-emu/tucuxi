/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Encryption for the made-up WADs and discs in the tests. The project itself
 * only decrypts. */
#pragma once

#include <stdint.h>

/* AES-128-CBC in place; the size is a multiple of 16. */
void
encrypt_cbc(const uint8_t key[16], const uint8_t iv[16], uint8_t *data, uint32_t size);
