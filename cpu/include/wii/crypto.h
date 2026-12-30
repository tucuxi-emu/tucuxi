/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file crypto.h
 * @brief What a channel's contents need: AES-128-CBC decryption (FIPS 197,
 *        SP 800-38A) and SHA-1 (FIPS 180-4).
 *
 * Portable, so that installing is tested on the host. There are no keys here.
 *
 * @defgroup wii_crypto Decryption and hashes
 * @{
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief A key made ready, and the block before the next one. */
typedef struct wii_aes_cbc
{
   uint32_t keys[44];
   uint32_t table[256];
   uint8_t inverse[256];
   uint8_t previous[16];
} wii_aes_cbc;

/** @brief Start a chain of blocks. Wipe it afterwards (wii_wipe()). */
void
wii_aes_cbc_start(wii_aes_cbc *aes, const uint8_t key[16], const uint8_t iv[16]);

/** @brief Decrypt the next bytes in place; @p size is a multiple of 16. */
void
wii_aes_cbc_decrypt(wii_aes_cbc *aes, uint8_t *data, size_t size);

/** @brief A hash under way. */
typedef struct wii_sha1
{
   uint32_t state[5];
   uint64_t size;
   uint8_t block[64];
} wii_sha1;

/** @brief Start a hash. */
void
wii_sha1_start(wii_sha1 *sha1);

/** @brief Hash more bytes. */
void
wii_sha1_add(wii_sha1 *sha1, const void *data, size_t size);

/** @brief The hash of all bytes added. */
void
wii_sha1_finish(wii_sha1 *sha1, uint8_t hash[20]);

/** @brief Clear memory that held a key; the compiler does not leave it out. */
void
wii_wipe(void *data, size_t size);

#ifdef __cplusplus
}
#endif

/** @} */
