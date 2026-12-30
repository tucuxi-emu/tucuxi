/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/crypto.h"

#include <string.h>

static uint32_t
load(const uint8_t *p)
{
   return (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3];
}

static void
store(uint8_t *p, uint32_t value)
{
   for (unsigned i = 0; i < 4u; i++) {
      p[i] = (uint8_t) (value >> (24u - 8u * i));
   }
}

static uint32_t
rotate_left(uint32_t value, unsigned bits)
{
   return value << bits | value >> (32u - bits);
}

void
wii_wipe(void *data, size_t size)
{
   volatile uint8_t *p = data;
   while (size-- > 0) {
      *p++ = 0;
   }
}

/* ---- AES -------------------------------------------------------------- */

/* A product in AES's field, GF(2^8) modulo x^8 + x^4 + x^3 + x + 1. */
static uint8_t
product(uint8_t a, uint8_t b)
{
   uint8_t sum = 0;
   for (; b != 0; b >>= 1) {
      sum ^= (b & 1u) != 0 ? a : 0u;
      a = (uint8_t) ((a << 1) ^ ((a & 0x80u) != 0 ? 0x1Bu : 0u));
   }
   return sum;
}

/* The S-box: each byte's inverse in the field, then a fixed mix of its bits.
 * 3 generates the field, and 0xF6 is its inverse. */
static void
make_box(uint8_t box[256])
{
   uint8_t value = 1;
   uint8_t inverse = 1;
   do {
      value = product(value, 3);
      inverse = product(inverse, 0xF6);
      uint8_t mixed = 0x63;
      for (unsigned i = 0; i < 5u; i++) {
         mixed ^= (uint8_t) (inverse << i | inverse >> (8u - i));
      }
      box[value] = mixed;
   } while (value != 1u);
   box[0] = 0x63;
}

/* InvMixColumns of a column that has only its first byte. */
static uint32_t
unmix_byte(uint8_t b)
{
   return (uint32_t) product(b, 14) << 24 | (uint32_t) product(b, 9) << 16 |
          (uint32_t) product(b, 13) << 8 | product(b, 11);
}

static uint32_t
rotate_right(uint32_t value, unsigned bits)
{
   return bits == 0 ? value : value >> bits | value << (32u - bits);
}

void
wii_aes_cbc_start(wii_aes_cbc *aes, const uint8_t key[16], const uint8_t iv[16])
{
   uint8_t box[256];
   make_box(box);
   for (unsigned i = 0; i < 256u; i++) {
      aes->inverse[box[i]] = (uint8_t) i;
   }
   for (unsigned i = 0; i < 256u; i++) {
      aes->table[i] = unmix_byte(aes->inverse[i]);
   }
   uint8_t round = 1;
   for (unsigned i = 0; i < 44u; i++) {
      if (i < 4u) {
         aes->keys[i] = load(key + 4u * i);
         continue;
      }
      uint32_t word = aes->keys[i - 1u];
      if (i % 4u == 0) {
         word = rotate_left(word, 8);
         word = (uint32_t) box[word >> 24] << 24 | (uint32_t) box[word >> 16 & 255u] << 16 |
                (uint32_t) box[word >> 8 & 255u] << 8 | box[word & 255u];
         word ^= (uint32_t) round << 24;
         round = product(round, 2);
      }
      aes->keys[i] = aes->keys[i - 4u] ^ word;
   }
   /* For the equivalent inverse cipher (FIPS 197, 5.3.5). */
   for (unsigned i = 4; i < 40u; i++) {
      uint32_t word = 0;
      for (unsigned b = 0; b < 4u; b++) {
         word ^= rotate_right(unmix_byte((uint8_t) (aes->keys[i] >> (24u - 8u * b))), 8u * b);
      }
      aes->keys[i] = word;
   }
   memcpy(aes->previous, iv, 16);
   wii_wipe(box, sizeof(box));
}

static void
decrypt_block(const wii_aes_cbc *aes, const uint8_t in[16], uint8_t out[16])
{
   const uint32_t *table = aes->table;
   uint32_t s[4];
   for (unsigned i = 0; i < 4u; i++) {
      s[i] = load(in + 4u * i) ^ aes->keys[40u + i];
   }
   for (unsigned round = 9; round > 0; round--) {
      uint32_t t[4];
      for (unsigned i = 0; i < 4u; i++) {
         t[i] = table[s[i] >> 24] ^ rotate_right(table[s[(i + 3u) & 3u] >> 16 & 255u], 8) ^
                rotate_right(table[s[(i + 2u) & 3u] >> 8 & 255u], 16) ^
                rotate_right(table[s[(i + 1u) & 3u] & 255u], 24) ^ aes->keys[4u * round + i];
      }
      memcpy(s, t, sizeof(s));
   }
   for (unsigned i = 0; i < 4u; i++) {
      const uint32_t word = (uint32_t) aes->inverse[s[i] >> 24] << 24 |
                            (uint32_t) aes->inverse[s[(i + 3u) & 3u] >> 16 & 255u] << 16 |
                            (uint32_t) aes->inverse[s[(i + 2u) & 3u] >> 8 & 255u] << 8 |
                            aes->inverse[s[(i + 1u) & 3u] & 255u];
      store(out + 4u * i, word ^ aes->keys[i]);
   }
}

void
wii_aes_cbc_decrypt(wii_aes_cbc *aes, uint8_t *data, size_t size)
{
   for (; size >= 16u; size -= 16u, data += 16) {
      uint8_t plain[16];
      decrypt_block(aes, data, plain);
      for (unsigned i = 0; i < 16u; i++) {
         plain[i] ^= aes->previous[i];
      }
      memcpy(aes->previous, data, 16);
      memcpy(data, plain, 16);
   }
}

/* ---- SHA-1 ------------------------------------------------------------ */

static void
hash_block(uint32_t state[5], const uint8_t block[64])
{
   uint32_t w[80];
   for (unsigned i = 0; i < 16u; i++) {
      w[i] = load(block + 4u * i);
   }
   for (unsigned i = 16; i < 80u; i++) {
      w[i] = rotate_left(w[i - 3u] ^ w[i - 8u] ^ w[i - 14u] ^ w[i - 16u], 1);
   }
   uint32_t a = state[0];
   uint32_t b = state[1];
   uint32_t c = state[2];
   uint32_t d = state[3];
   uint32_t e = state[4];
   for (unsigned i = 0; i < 80u; i++) {
      uint32_t mix;
      if (i < 20u) {
         mix = ((b & c) | (~b & d)) + 0x5A827999u;
      } else if (i < 40u) {
         mix = (b ^ c ^ d) + 0x6ED9EBA1u;
      } else if (i < 60u) {
         mix = ((b & c) | (b & d) | (c & d)) + 0x8F1BBCDCu;
      } else {
         mix = (b ^ c ^ d) + 0xCA62C1D6u;
      }
      const uint32_t next = rotate_left(a, 5) + mix + e + w[i];
      e = d;
      d = c;
      c = rotate_left(b, 30);
      b = a;
      a = next;
   }
   state[0] += a;
   state[1] += b;
   state[2] += c;
   state[3] += d;
   state[4] += e;
}

void
wii_sha1_start(wii_sha1 *sha1)
{
   static const uint32_t first[5] = { 0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u,
                                      0xC3D2E1F0u };
   memcpy(sha1->state, first, sizeof(first));
   sha1->size = 0;
}

void
wii_sha1_add(wii_sha1 *sha1, const void *data, size_t size)
{
   const uint8_t *p = data;
   while (size > 0) {
      const size_t used = (size_t) (sha1->size % 64u);
      if (used == 0 && size >= 64u) {
         hash_block(sha1->state, p);
         sha1->size += 64u;
         p += 64;
         size -= 64u;
         continue;
      }
      const size_t count = size < 64u - used ? size : 64u - used;
      memcpy(sha1->block + used, p, count);
      sha1->size += count;
      p += count;
      size -= count;
      if (used + count == 64u) {
         hash_block(sha1->state, sha1->block);
      }
   }
}

void
wii_sha1_finish(wii_sha1 *sha1, uint8_t hash[20])
{
   const uint64_t bits = sha1->size * 8u;
   uint8_t end[72] = { 0x80 };
   const size_t used = (size_t) (sha1->size % 64u);
   const size_t zeros = (used < 56u ? 56u : 120u) - used;
   store(end + zeros, (uint32_t) (bits >> 32));
   store(end + zeros + 4u, (uint32_t) bits);
   wii_sha1_add(sha1, end, zeros + 8u);
   for (unsigned i = 0; i < 5u; i++) {
      store(hash + 4u * i, sha1->state[i]);
   }
}
