/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "encrypt_test.h"

#include <string.h>

/* AES forwards, written plainly from FIPS 197 to make the tests' WADs
 * and discs. */
static uint8_t
times(uint8_t a, uint8_t b)
{
   uint8_t sum = 0;
   for (int i = 0; i < 8; i++) {
      sum ^= (b >> i & 1) != 0 ? a : 0;
      a = (uint8_t) (a << 1 ^ (a >> 7) * 0x1B);
   }
   return sum;
}

static uint8_t
slow_box(uint8_t x)
{
   uint8_t inverse = x;
   for (int i = 0; i < 6; i++) { /* x^254 */
      inverse = times(times(inverse, inverse), x);
   }
   inverse = times(inverse, inverse);
   uint8_t mixed = 0x63;
   for (int i = 0; i < 5; i++) {
      mixed ^= (uint8_t) (inverse << i | inverse >> (8 - i));
   }
   return mixed;
}

static uint8_t
box(uint8_t x)
{
   static uint8_t table[256];
   static int made;
   for (; made < 256; made++) {
      table[made] = slow_box((uint8_t) made);
   }
   return table[x];
}

static void
encrypt_block(const uint8_t key[16], uint8_t s[16])
{
   uint8_t k[16];
   uint8_t round = 1;
   memcpy(k, key, 16);
   for (int r = 0;; r++) {
      for (int i = 0; i < 16; i++) {
         s[i] ^= k[i];
      }
      if (r == 10) {
         return;
      }
      uint8_t t[16];
      for (int i = 0; i < 16; i++) {
         t[i] = box(s[(i + 4 * (i % 4)) % 16]);
      }
      for (int c = 0; c < 16; c += 4) {
         for (int i = 0; i < 4; i++) {
            s[c + i] = r == 9 ? t[c + i]
                              : (uint8_t) (times(t[c + i], 2) ^ times(t[c + (i + 1) % 4], 3) ^
                                           t[c + (i + 2) % 4] ^ t[c + (i + 3) % 4]);
         }
      }
      for (int i = 0; i < 16; i++) {
         k[i] ^= i < 4 ? (uint8_t) (box(k[12 + (i + 1) % 4]) ^ (i == 0 ? round : 0)) : k[i - 4];
      }
      round = times(round, 2);
   }
}

void
encrypt_cbc(const uint8_t key[16], const uint8_t iv[16], uint8_t *data, uint32_t size)
{
   uint8_t previous[16];
   memcpy(previous, iv, 16);
   for (uint32_t at = 0; at < size; at += 16u) {
      for (int i = 0; i < 16; i++) {
         data[at + (uint32_t) i] ^= previous[i];
      }
      encrypt_block(key, data + at);
      memcpy(previous, data + at, 16);
   }
}
