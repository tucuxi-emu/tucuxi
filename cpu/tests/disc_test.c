/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE

#include "disc_test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "encrypt_test.h"
#include "test.h"
#include "wii/crypto.h"

static const uint8_t s_common_key[16] = "a made-up key 1";
static const uint8_t s_title_key[16] = "a made-up key 2";

static uint8_t s_plain[TEST_DISC_DATA];

static void
put32(uint8_t *at, uint32_t value)
{
   at[0] = (uint8_t) (value >> 24);
   at[1] = (uint8_t) (value >> 16);
   at[2] = (uint8_t) (value >> 8);
   at[3] = (uint8_t) value;
}

/* Instructions, from the PowerPC manual's formats. */
static uint32_t
d_form(unsigned opcode, unsigned rt, unsigned ra, unsigned immediate)
{
   return (uint32_t) opcode << 26 | rt << 21 | ra << 16 | (immediate & 0xFFFFu);
}
#define ADDI(rt, ra, i) d_form(14, rt, ra, i)
#define ADDIS(rt, ra, i) d_form(15, rt, ra, i)
#define ORI(ra, rs, i) d_form(24, rs, ra, i)
#define LWZ(rt, i, ra) d_form(32, rt, ra, i)
#define STW(rs, i, ra) d_form(36, rs, ra, i)
#define CMPWI(ra, i) d_form(11, 0, ra, i)
#define MULLI(rt, ra, i) d_form(7, rt, ra, i)
#define ADD(rt, ra, rb) (31u << 26 | (rt) << 21 | (ra) << 16 | (rb) << 11 | 266u << 1)
#define BNE(words) (16u << 26 | 4u << 21 | 2u << 16 | (words) * 4u)
#define BLR 0x4E800020u
#define BCTRL 0x4E800421u
#define MFLR(rt) (0x7C0802A6u | (rt) << 21)
#define MTLR(rs) (0x7C0803A6u | (rs) << 21)
#define MTCTR(rs) (0x7C0903A6u | (rs) << 21)

static void
put_code(uint32_t offset, const uint32_t *code, unsigned count)
{
   for (unsigned i = 0; i < count; i++) {
      put32(s_plain + offset + i * 4u, code[i]);
   }
}

/* The loader, at 0x81200000: its count of parts given is at +0x100 and the
 * parts, each an address, a size and an offset, from +0x110. */
static void
make_apploader(void)
{
   const uint32_t at = 0x2460u;
   const uint32_t start[] = {
      ADDIS(6, 0, 0x8120), ORI(7, 6, 0x40), STW(7, 0, 3), ORI(7, 6, 0x80), STW(7, 0, 4),
      ORI(7, 6, 0xE0), STW(7, 0, 5), BLR,
   };
   const uint32_t init[] = { /* it calls the function it is given */
      MFLR(7), MTCTR(3), BCTRL, MTLR(7), ADDIS(6, 0, 0x8120), ADDI(0, 0, 0), STW(0, 0x100, 6), BLR,
   };
   const uint32_t next[] = {
      ADDIS(6, 0, 0x8120), LWZ(7, 0x100, 6), CMPWI(7, 2), BNE(3), ADDI(3, 0, 0), BLR,
      MULLI(8, 7, 12), ADD(8, 8, 6), LWZ(0, 0x110, 8), STW(0, 0, 3), LWZ(0, 0x114, 8),
      STW(0, 0, 4), LWZ(0, 0x118, 8), STW(0, 0, 5), ADDI(7, 7, 1), STW(7, 0x100, 6),
      ADDI(3, 0, 1), BLR,
   };
   const uint32_t end[] = { ADDIS(3, 0, 0x8000), ORI(3, 3, 0x4000), BLR };
   const uint32_t parts[] = {
      TEST_DISC_ENTRY, TEST_DISC_PROGRAM_SIZE, TEST_DISC_PROGRAM >> 2,
      TEST_DISC_EXTRA_ADDRESS, TEST_DISC_EXTRA_SIZE, TEST_DISC_EXTRA >> 2,
   };
   memset(s_plain + 0x2440, 0, 0x160);
   put32(s_plain + 0x2450, 0x81200000u);
   put32(s_plain + 0x2454, 0x120); /* and the last part is in the rest */
   put32(s_plain + 0x2458, 0x20);
   put_code(at, start, 8);
   put_code(at + 0x40, init, 8);
   put_code(at + 0x80, next, 18);
   put_code(at + 0xE0, end, 3);
   put_code(at + 0x110, parts, 6);
}

/* The program: a mark in r3, and the end of a test's run. */
static void
make_program(void)
{
   const uint32_t code[] = {
      ADDIS(3, 0, 0x600D), ORI(3, 3, 0xD15C), ADDIS(0, 0, 0x5455), ORI(0, 0, 0x4358), 0x44000002u,
   };
   put_code(TEST_DISC_PROGRAM, code, 5);
}

static void
make_plain(void)
{
   for (uint32_t i = 0; i < TEST_DISC_DATA; i++) {
      s_plain[i] = (uint8_t) (i * 13u + (i >> 9));
   }
   make_apploader();
   make_program();
}

uint8_t
test_disc_plain(uint32_t offset)
{
   return s_plain[offset];
}

static void
hash(const uint8_t *data, uint32_t size, uint8_t *out)
{
   wii_sha1 sha1;
   wii_sha1_start(&sha1);
   wii_sha1_add(&sha1, data, size);
   wii_sha1_finish(&sha1, out);
}

uint8_t *
test_disc_make(void)
{
   uint8_t *disc = calloc(1, TEST_DISC_SIZE);
   WII_CHECK(disc != NULL);
   if (!disc) {
      return NULL;
   }
   make_plain();
   memcpy(disc, "TDSE01", 6);
   disc[6] = 1;
   disc[7] = 2;
   put32(disc + 0x18, 0x5D1C9EA3u);
   memcpy(disc + 0x20, "A made-up disc", 14);
   /* An update partition first, then the game. */
   put32(disc + 0x40000, 2);
   put32(disc + 0x40004, 0x40020 >> 2);
   put32(disc + 0x40020, 0x4F000 >> 2);
   put32(disc + 0x40024, 1);
   put32(disc + 0x40028, TEST_DISC_PARTITION >> 2);
   put32(disc + 0x4002C, 0);
   put32(disc + 0x4E000, 2);

   uint8_t *partition = disc + TEST_DISC_PARTITION;
   uint8_t iv[16] = { 0 };
   put32(partition, 0x00010001);
   memcpy(partition + 0x1BF, s_title_key, 16);
   put32(partition + 0x1DC, (uint32_t) (TEST_DISC_TITLE >> 32));
   put32(partition + 0x1E0, (uint32_t) TEST_DISC_TITLE);
   memcpy(iv, partition + 0x1DC, 8);
   encrypt_cbc(s_common_key, iv, partition + 0x1BF, 16);
   put32(partition + 0x2A4, TEST_DISC_TMD_SIZE);
   put32(partition + 0x2A8, 0x2C0 >> 2);
   put32(partition + 0x2B8, 0x20000 >> 2);
   put32(partition + 0x2BC, (TEST_DISC_CLUSTERS * 0x8000u) >> 2);
   uint8_t *tmd = partition + 0x2C0;
   put32(tmd, 0x00010001);
   put32(tmd + 0x184, 1);
   put32(tmd + 0x188, TEST_DISC_IOS);
   put32(tmd + 0x18C, (uint32_t) (TEST_DISC_TITLE >> 32));
   put32(tmd + 0x190, (uint32_t) TEST_DISC_TITLE);
   for (uint32_t c = 0; c < TEST_DISC_CLUSTERS; c++) {
      static const uint8_t zeros[16] = { 0 };
      uint8_t *cluster = partition + 0x20000 + c * 0x8000u;
      memcpy(cluster + 0x400, s_plain + c * 0x7C00u, 0x7C00);
      for (uint32_t i = 0; i < 31u; i++) {
         hash(cluster + 0x400 + i * 0x400u, 0x400, cluster + i * 20u);
      }
      memset(cluster + 0x3C0, (int) (c + 1u), 0x40);
      encrypt_cbc(s_title_key, zeros, cluster, 0x400);
      encrypt_cbc(s_title_key, cluster + 0x3D0, cluster + 0x400, 0x7C00);
   }
   return disc;
}

void
test_disc_keys(wii_disc_keys *keys, unsigned index)
{
   memset(keys, 0, sizeof(*keys));
   for (unsigned i = 0; i < WII_DISC_KEYS; i++) {
      memcpy(keys->key[i], i == index ? s_common_key : s_title_key, 16);
   }
}

void
test_disc_path(char *path, size_t size, const char *end)
{
   const char *base = getenv("TMPDIR");
   static unsigned count;
   snprintf(path, size, "%s/tucuxi-disc-%ld-%u%s", base && base[0] ? base : "/tmp",
            (long) getpid(), count++, end);
}

void
test_disc_write(const char *path, const uint8_t *data, size_t size)
{
   FILE *file = fopen(path, "wb");
   WII_CHECK(file != NULL);
   if (file) {
      WII_CHECK(fwrite(data, 1, size, file) == size);
      WII_CHECK(fclose(file) == 0);
   }
}
