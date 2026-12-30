/* SPDX-License-Identifier: GPL-2.0-or-later */
/* mkdtemp (nand_test_root.h): POSIX 2008, and on macOS the Darwin
 * extensions. Without them glibc does not declare it. */
#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE

#include "test.h"

#include <stdio.h>
#include <string.h>

#include "channel_test.h"
#include "nand_test_root.h"
#include "wii/channel_icon.h"
#include "wii/crypto.h"
#include "wii/nand_image.h"
#include "wii/title.h"
#include "wii/wad.h"

/* ---- Decryption and hashes -------------------------------------------- */

static void
from_hex(const char *text, uint8_t *out)
{
   for (; text[0] != '\0'; text += 2) {
      unsigned value;
      (void) sscanf(text, "%2x", &value);
      *out++ = (uint8_t) value;
   }
}

/* SP 800-38A, F.2.2: CBC-AES128.Decrypt. */
WII_TEST(aes_cbc_decrypts_the_published_example)
{
   uint8_t key[16], iv[16], data[64], plain[64];
   from_hex("2b7e151628aed2a6abf7158809cf4f3c", key);
   from_hex("000102030405060708090a0b0c0d0e0f", iv);
   from_hex("7649abac8119b246cee98e9b12e9197d5086cb9b507219ee95db113a917678b2"
            "73bed6b8e3c1743b7116e69e222295163ff1caa1681fac09120eca307586e1a7", data);
   from_hex("6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51"
            "30c81c46a35ce411e5fbc1191a0a52eff69f2445df4f9b17ad2b417be66c3710", plain);
   wii_aes_cbc aes;
   wii_aes_cbc_start(&aes, key, iv);
   wii_aes_cbc_decrypt(&aes, data, 16); /* in two parts, as a large file is */
   wii_aes_cbc_decrypt(&aes, data + 16, 48);
   WII_CHECK(memcmp(data, plain, sizeof(plain)) == 0);
}

/* FIPS 180's examples, and a length whose end does not fit in its block. */
WII_TEST(sha1_gives_the_published_hashes)
{
   static const struct
   {
      const char *text;
      unsigned times;
      const char *hash;
   } cases[] = {
      { "abc", 1, "a9993e364706816aba3e25717850c26c9cd0d89d" },
      { "", 1, "da39a3ee5e6b4b0d3255bfef95601890afd80709" },
      { "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 1,
        "84983e441c3bd26ebaae4aa1f95129e5e54670f1" },
      { "aaaaaaaaaa", 100000, "34aa973cd4c4daa4f61eeb2bdbad27316534016f" },
   };
   for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
      wii_sha1 sha1;
      uint8_t hash[20], expected[20];
      from_hex(cases[i].hash, expected);
      wii_sha1_start(&sha1);
      for (unsigned n = 0; n < cases[i].times; n++) {
         wii_sha1_add(&sha1, cases[i].text, strlen(cases[i].text));
      }
      wii_sha1_finish(&sha1, hash);
      WII_CHECK(memcmp(hash, expected, sizeof(hash)) == 0);
   }
}

/* ---- A made-up WAD ---------------------------------------------------- */

static const uint8_t s_console_key[16] = "not a real key!";
static const uint8_t s_title_key[16] = "nor is this one";
#define TEST_TITLE 0x0001000154455354ull

/* AES forwards, written plainly from FIPS 197 to make the test's WADs. */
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
box(uint8_t x)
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

static void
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

typedef struct test_wad
{
   uint8_t data[64u * 1024u];
   uint32_t size;
   uint32_t contents; /* where they start */
   uint32_t fail_at;  /* reads from here on fail; 0 for none */
} test_wad;

static void
put(uint8_t *at, uint64_t value, unsigned size)
{
   while (size-- > 0) {
      at[size] = (uint8_t) value;
      value >>= 8;
   }
}

static uint32_t
to_64(uint32_t value)
{
   return (value + 63u) & ~63u;
}

/* Contents: a banner, a shared one, and a program that says its version. */
static void
make_wad(test_wad *wad, uint64_t title, uint16_t version)
{
   static channel_bytes banner;
   char program[24];
   memset(wad, 0, sizeof(*wad));
   channel_make(&banner, version == 1 ? "First" : "Second");
   snprintf(program, sizeof(program), "program, version %u", (unsigned) version);
   const struct
   {
      uint32_t id;
      uint32_t type;
      const void *data;
      uint32_t size;
   } contents[3] = {
      { 0x10u + version, 1, banner.data, banner.size },
      { 0x20, 0x8001, "a shared library", 16 },
      { 0x30, 1, program, (uint32_t) strlen(program) },
   };
   const uint32_t ticket = 0x40;
   const uint32_t tmd = to_64(ticket + 0x2A4u);
   const uint32_t tmd_size = 0x1E4u + 3u * 0x24u;
   put(wad->data, 0x20, 4);
   put(wad->data + 4, 0x4973, 2);
   put(wad->data + 0x10, 0x2A4, 4);
   put(wad->data + 0x14, tmd_size, 4);

   uint8_t iv[16] = { 0 };
   put(iv, title, 8);
   put(wad->data + ticket + 0x1DC, title, 8);
   memcpy(wad->data + ticket + 0x1BF, s_title_key, 16);
   encrypt_cbc(s_console_key, iv, wad->data + ticket + 0x1BF, 16);

   put(wad->data + tmd + 0x18C, title, 8);
   put(wad->data + tmd + 0x1DC, version, 2);
   put(wad->data + tmd + 0x1DE, 3, 2);
   put(wad->data + tmd + 0x1E0, 2, 2);
   uint32_t at = to_64(tmd + tmd_size);
   wad->contents = at;
   for (uint32_t i = 0; i < 3u; i++) {
      uint8_t *entry = wad->data + tmd + 0x1E4u + i * 0x24u;
      put(entry, contents[i].id, 4);
      put(entry + 4, i, 2);
      put(entry + 6, contents[i].type, 2);
      put(entry + 8, contents[i].size, 8);
      wii_sha1 sha1;
      wii_sha1_start(&sha1);
      wii_sha1_add(&sha1, contents[i].data, contents[i].size);
      wii_sha1_finish(&sha1, entry + 16);
      memcpy(wad->data + at, contents[i].data, contents[i].size);
      memset(iv, 0, sizeof(iv));
      iv[1] = (uint8_t) i;
      const uint32_t stored = (contents[i].size + 15u) & ~15u;
      encrypt_cbc(s_title_key, iv, wad->data + at, stored);
      wad->size = at + stored;
      at = to_64(wad->size);
   }
}

static bool
read_wad(void *context, uint32_t offset, void *data, uint32_t size)
{
   const test_wad *wad = context;
   if (offset > wad->size || size > wad->size - offset ||
       (wad->fail_at != 0 && offset + size > wad->fail_at)) {
      return false;
   }
   memcpy(data, wad->data + offset, size);
   return true;
}

static wii_wad_result
install(test_wad *file, wii_nand *nand, const uint8_t *key, wii_wad_progress_fn progress,
        void *context)
{
   wii_wad wad;
   wii_wad_result result = wii_wad_open(&wad, read_wad, file, file->size);
   if (result == WII_WAD_OK) {
      result = wii_wad_install(&wad, key, nand, progress, context);
   }
   wii_wad_close(&wad);
   return result;
}

static bool
holds(wii_nand *nand, const char *path, const char *text)
{
   size_t size = 0;
   uint8_t *data = wii_nand_load(nand, path, &size);
   const bool same = data && size == strlen(text) && memcmp(data, text, size) == 0;
   free(data);
   return same;
}

static test_wad s_wad;

typedef struct test_nand
{
   nand_test_root root;
   char path[NAND_TEST_PATH_MAX];
   wii_nand nand;
} test_nand;

static void
open_nand(test_nand *test)
{
   nand_test_root_create(&test->root);
   snprintf(test->path, sizeof(test->path), "%s/nand.bin", test->root.path);
   WII_CHECK(wii_nand_open_image(&test->nand, test->path, true, NULL));
}

static void
close_nand(test_nand *test)
{
   wii_nand_close_all(&test->nand);
   WII_CHECK(remove(test->path) == 0);
   nand_test_root_destroy(&test->root);
}

#define FOLDER "/title/00010001/54455354"

WII_TEST(wad_installs_a_channel_that_the_menu_lists)
{
   static test_nand test;
   open_nand(&test);
   make_wad(&s_wad, TEST_TITLE, 1);
   uint16_t version = 0;
   WII_CHECK(!wii_wad_installed_version(&test.nand, TEST_TITLE, &version));
   WII_CHECK_U32(install(&s_wad, &test.nand, s_console_key, NULL, NULL), WII_WAD_OK);

   /* It is there at the next start. */
   wii_nand_close_all(&test.nand);
   WII_CHECK(wii_nand_open_image(&test.nand, test.path, false, NULL));
   WII_CHECK(wii_wad_installed_version(&test.nand, TEST_TITLE, &version));
   WII_CHECK_U32(version, 1);
   WII_CHECK(holds(&test.nand, FOLDER "/content/00000030.app", "program, version 1"));
   WII_CHECK(holds(&test.nand, "/shared1/00000000.app", "a shared library"));
   wii_nand_attr attr;
   WII_CHECK(wii_nand_get_attr(&test.nand, "/ticket/00010001/54455354.tik", &attr) == WII_FS_OK);
   WII_CHECK(wii_nand_get_attr(&test.nand, FOLDER "/data", &attr) == WII_FS_OK);
   wii_title title;
   WII_CHECK_U32(wii_title_scan(&test.nand, &title, 1), 1);
   WII_CHECK(strcmp(title.name, "First") == 0);
   WII_CHECK(strcmp(title.program, FOLDER "/content/00000030.app") == 0);
   close_nand(&test);
}

WII_TEST(wad_update_keeps_the_saves_and_removes_the_old_contents)
{
   static test_nand test;
   int file;
   wii_nand_attr attr;
   open_nand(&test);
   make_wad(&s_wad, TEST_TITLE, 1);
   WII_CHECK_U32(install(&s_wad, &test.nand, s_console_key, NULL, NULL), WII_WAD_OK);
   WII_CHECK(wii_nand_create_file(&test.nand, FOLDER "/data/save", NULL) == WII_FS_OK);
   WII_CHECK(wii_nand_open(&test.nand, FOLDER "/data/save", WII_NAND_MODE_WRITE, &file) == 0);
   WII_CHECK(wii_nand_write(&test.nand, file, "progress", 8) == 8);
   WII_CHECK(wii_nand_close(&test.nand, file) == WII_FS_OK);

   make_wad(&s_wad, TEST_TITLE, 2);
   WII_CHECK_U32(install(&s_wad, &test.nand, s_console_key, NULL, NULL), WII_WAD_OK);
   WII_CHECK(holds(&test.nand, FOLDER "/data/save", "progress"));
   WII_CHECK(holds(&test.nand, FOLDER "/content/00000030.app", "program, version 2"));
   WII_CHECK(wii_nand_get_attr(&test.nand, FOLDER "/content/00000011.app", &attr) ==
             WII_FS_ENOENT);
   /* The shared content is there once. */
   size_t size = 0;
   uint8_t *map = wii_nand_load(&test.nand, "/shared1/content.map", &size);
   WII_CHECK_U32((uint32_t) size, 28);
   free(map);
   close_nand(&test);
}

static bool
stop_half_way(void *context, uint32_t done, uint32_t total)
{
   uint32_t *calls = context;
   (*calls)++;
   return done < total / 2u;
}

/* Whatever goes wrong, the version before is still whole. */
WII_TEST(wad_failure_changes_nothing)
{
   static test_nand test;
   open_nand(&test);
   make_wad(&s_wad, TEST_TITLE, 1);
   WII_CHECK_U32(install(&s_wad, &test.nand, s_console_key, NULL, NULL), WII_WAD_OK);
   uint32_t used;
   uint32_t used_after;
   uint32_t available;
   wii_nand_image_usage(test.nand.image, &used, &available);

   uint8_t wrong[16];
   memcpy(wrong, s_console_key, sizeof(wrong));
   wrong[3] ^= 1u;
   uint32_t calls = 0;
   for (int step = 0; step < 4; step++) {
      make_wad(&s_wad, TEST_TITLE, 2);
      wii_wad_result result;
      wii_wad_result expected = WII_WAD_MISMATCH;
      if (step == 0) {
         result = install(&s_wad, &test.nand, wrong, NULL, NULL);
      } else if (step == 1) { /* in the last content */
         s_wad.data[s_wad.size - 1u] ^= 1u;
         result = install(&s_wad, &test.nand, s_console_key, NULL, NULL);
      } else if (step == 2) {
         s_wad.fail_at = s_wad.size - 1u;
         result = install(&s_wad, &test.nand, s_console_key, NULL, NULL);
         expected = WII_WAD_READ_ERROR;
      } else {
         result = install(&s_wad, &test.nand, s_console_key, stop_half_way, &calls);
         expected = WII_WAD_STOPPED;
         WII_CHECK_U32(calls, 1);
      }
      WII_CHECK_U32(result, expected);
      WII_CHECK(holds(&test.nand, FOLDER "/content/00000030.app", "program, version 1"));
      WII_CHECK_U32((uint32_t) wii_nand_image_check(test.nand.image, NULL), 0);
      wii_nand_image_usage(test.nand.image, &used_after, &available);
      WII_CHECK_U32(used_after, used);
   }
   close_nand(&test);
}

WII_TEST(wad_shows_its_name_and_picture_before_it_is_installed)
{
   static uint8_t picture[WII_CHANNEL_ICON_BYTES];
   uint8_t head[WII_TITLE_BANNER_HEAD];
   char name[WII_TITLE_NAME];
   wii_wad wad;
   size_t size = 0;
   make_wad(&s_wad, TEST_TITLE, 2);
   WII_CHECK_U32(wii_wad_open(&wad, read_wad, &s_wad, s_wad.size), WII_WAD_OK);
   WII_CHECK_U32(wii_wad_read_head(&wad, s_console_key, head), WII_WAD_OK);
   WII_CHECK(wii_title_banner_name(head, sizeof(head), name));
   WII_CHECK(strcmp(name, "Second") == 0);
   uint8_t *banner = wii_wad_read_banner(&wad, s_console_key, &size);
   WII_CHECK(banner && wii_channel_icon_draw(banner, size, picture));
   free(banner);
   WII_CHECK(wii_wad_read_banner(&wad, s_title_key, &size) == NULL);
   WII_CHECK_U32(wii_wad_read_head(&wad, s_title_key, head), WII_WAD_OK);
   WII_CHECK(!wii_title_banner_name(head, sizeof(head), name));
   wii_wad_close(&wad);
}

WII_TEST(wad_open_rejects_what_is_not_a_channel)
{
   wii_wad wad;
   make_wad(&s_wad, TEST_TITLE, 1);
   for (uint32_t size = 0; size < s_wad.size; size += 97u) {
      WII_CHECK(wii_wad_open(&wad, read_wad, &s_wad, size) != WII_WAD_OK);
      wii_wad_close(&wad);
   }
   const uint32_t tmd = to_64(0x40u + 0x2A4u);
   s_wad.data[tmd + 0x1E4 + 0x24 + 5] = 0; /* two contents with index 0 */
   WII_CHECK_U32(wii_wad_open(&wad, read_wad, &s_wad, s_wad.size), WII_WAD_NOT_A_WAD);
   wii_wad_close(&wad);

   make_wad(&s_wad, 0x0000000100000002ull, 1); /* the System Menu */
   WII_CHECK_U32(wii_wad_open(&wad, read_wad, &s_wad, s_wad.size), WII_WAD_NOT_CHANNEL);
   wii_wad_close(&wad);

   uint32_t seed = 1;
   for (uint32_t i = 0; i < 100u; i++) { /* with a sanitizer: no bad access */
      make_wad(&s_wad, TEST_TITLE, 1);
      for (int n = 0; n < 2; n++) {
         seed = seed * 1103515245u + 12345u;
         s_wad.data[(seed >> 8) % s_wad.contents] = (uint8_t) (seed >> 24);
      }
      (void) wii_wad_open(&wad, read_wad, &s_wad, s_wad.size);
      wii_wad_close(&wad);
   }
}

WII_TEST(wad_finds_its_key_whatever_the_ticket_says)
{
   static const uint32_t places[3] = { 0x014, 0x348, 0x0D0 };
   uint8_t otp[WII_OTP_SIZE] = { 0 };
   uint8_t key[16];
   wii_wad wad;
   make_wad(&s_wad, TEST_TITLE, 1);
   WII_CHECK_U32(wii_wad_open(&wad, read_wad, &s_wad, s_wad.size), WII_WAD_OK);
   WII_CHECK_U32(wii_wad_find_key(&wad, otp, key), WII_WAD_NO_KEY); /* blank */
   for (unsigned right = 0; right < 3u; right++) {
      for (unsigned i = 0; i < 3u; i++) {
         memcpy(otp + places[i], "some other key 0", 16);
         otp[places[i] + 15u] = (uint8_t) i;
      }
      WII_CHECK_U32(wii_wad_find_key(&wad, otp, key), WII_WAD_MISMATCH);
      memcpy(otp + places[right], s_console_key, 16);
      static const uint8_t numbers[] = { 0, 1, 2, 0x99 }; /* the last: packed again */
      for (unsigned n = 0; n < sizeof(numbers); n++) {
         wad.ticket[0x1F1] = numbers[n];
         memset(key, 0, sizeof(key));
         WII_CHECK_U32(wii_wad_find_key(&wad, otp, key), WII_WAD_OK);
         WII_CHECK(memcmp(key, s_console_key, 16) == 0);
      }
   }
   wii_wad_close(&wad);
}

/* wii_nand_begin(): closing a file inside does not make it permanent. */
WII_TEST(nand_grouped_changes_are_kept_or_undone_together)
{
   static test_nand test;
   int file;
   wii_nand_attr attr;
   open_nand(&test);
   for (int keep = 0; keep < 2; keep++) {
      WII_CHECK(wii_nand_begin(&test.nand) == WII_FS_OK);
      WII_CHECK(wii_nand_begin(&test.nand) == WII_FS_EINVAL);
      WII_CHECK(wii_nand_create_file(&test.nand, "/a", NULL) == WII_FS_OK);
      WII_CHECK(wii_nand_open(&test.nand, "/a", WII_NAND_MODE_WRITE, &file) == WII_FS_OK);
      WII_CHECK(wii_nand_write(&test.nand, file, "text", 4) == 4);
      WII_CHECK(wii_nand_close(&test.nand, file) == WII_FS_OK);
      WII_CHECK(wii_nand_end(&test.nand, keep == 1) == WII_FS_OK);
      WII_CHECK(wii_nand_end(&test.nand, true) == WII_FS_EINVAL);
      WII_CHECK((wii_nand_get_attr(&test.nand, "/a", &attr) == WII_FS_OK) == (keep == 1));
   }
   /* Closing the NAND in the middle undoes it. */
   WII_CHECK(wii_nand_begin(&test.nand) == WII_FS_OK);
   WII_CHECK(wii_nand_delete(&test.nand, "/a") == WII_FS_OK);
   wii_nand_close_all(&test.nand);
   WII_CHECK(wii_nand_open_image(&test.nand, test.path, false, NULL));
   WII_CHECK(holds(&test.nand, "/a", "text"));
   close_nand(&test);

   /* A folder cannot do it. */
   nand_test_root root;
   nand_test_root_create(&root);
   WII_CHECK(wii_nand_init(&test.nand, root.path));
   WII_CHECK(wii_nand_begin(&test.nand) == WII_FS_EINVAL);
   nand_test_root_destroy(&root);
}
