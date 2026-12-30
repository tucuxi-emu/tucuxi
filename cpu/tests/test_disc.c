/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Disc images on made-up discs (disc_test.h). The WBFS layout is written from
 * docs/disc-images.md, not from disc.c. */
#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE

#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "disc_test.h"
#include "wii/cpu.h"
#include "wii/disc.h"
#include "wii/disc_boot.h"
#include "wii/wad.h"

#define BLOCK 0x40000u /* 256 KiB, so that this disc has several */
#define BLOCK_SHIFT 18u
#define DISC_BLOCKS ((TEST_DISC_SIZE + BLOCK - 1u) / BLOCK)
#define WBFS_SIZE ((DISC_BLOCKS + 1u) * BLOCK)

/* The blocks of the disc in reverse, after the one with the map. */
static uint8_t *
make_wbfs(const uint8_t *disc)
{
   uint8_t *file = calloc(1, WBFS_SIZE);
   WII_CHECK(file != NULL);
   if (!file) {
      return NULL;
   }
   memcpy(file, "WBFS", 4);
   const uint32_t sectors = WBFS_SIZE / 512u;
   for (int i = 0; i < 4; i++) {
      file[4 + i] = (uint8_t) (sectors >> (24 - 8 * i));
   }
   file[8] = 9;
   file[9] = BLOCK_SHIFT;
   file[12] = 1;
   memcpy(file + 0x200, disc, 0x100);
   for (uint32_t i = 0; i < DISC_BLOCKS; i++) {
      const uint32_t place = DISC_BLOCKS - i;
      const uint32_t left = TEST_DISC_SIZE - i * BLOCK;
      file[0x300 + i * 2u] = (uint8_t) (place >> 8);
      file[0x301 + i * 2u] = (uint8_t) place;
      memcpy(file + place * BLOCK, disc + i * BLOCK, left < BLOCK ? left : BLOCK);
   }
   return file;
}

static void
check_reads(const wii_disc *disc, const uint8_t *expected)
{
   static const struct
   {
      uint32_t offset;
      uint32_t size;
   } reads[] = {
      { 0, 0x20 }, { 0x4E000, 4 }, { BLOCK - 5u, 11 }, { 2u * BLOCK - 1u, 2 },
      { 0x12345, 0x80000 }, { TEST_DISC_SIZE - 7u, 7 },
   };
   uint8_t *data = malloc(0x80000);
   WII_CHECK(data != NULL);
   for (unsigned i = 0; data && i < sizeof(reads) / sizeof(reads[0]); i++) {
      memset(data, 0xEE, 0x80000);
      WII_CHECK(wii_disc_read(disc, reads[i].offset, data, reads[i].size));
      WII_CHECK(memcmp(data, expected + reads[i].offset, reads[i].size) == 0);
   }
   free(data);
}

WII_TEST(disc_reads_an_iso_in_one_file_and_in_several)
{
   uint8_t *image = test_disc_make();
   char path[512], part[520];
   wii_disc disc;
   uint8_t byte;

   test_disc_path(path, sizeof(path), ".iso");
   test_disc_write(path, image, TEST_DISC_SIZE);
   WII_CHECK(wii_disc_open(&disc, path) == WII_DISC_OK);
   WII_CHECK(disc.size == TEST_DISC_SIZE);
   check_reads(&disc, image);
   WII_CHECK(!wii_disc_read(&disc, TEST_DISC_SIZE, &byte, 1));
   WII_CHECK(!wii_disc_read(&disc, UINT64_MAX, &byte, 1));
   WII_CHECK(wii_disc_read(&disc, TEST_DISC_SIZE, &byte, 0));
   wii_disc_close(&disc);

   /* game.iso and game.iso1. */
   snprintf(part, sizeof(part), "%s1", path);
   test_disc_write(path, image, 0x41235);
   test_disc_write(part, image + 0x41235, TEST_DISC_SIZE - 0x41235);
   WII_CHECK(wii_disc_open(&disc, path) == WII_DISC_OK);
   WII_CHECK(disc.parts == 2);
   check_reads(&disc, image);
   wii_disc_close(&disc);
   unlink(path);
   unlink(part);

   /* game.part0.iso and game.part1.iso. */
   test_disc_path(path, sizeof(path), ".part0.iso");
   snprintf(part, sizeof(part), "%s", path);
   part[strlen(part) - 5u] = '1';
   test_disc_write(path, image, 0x20000);
   test_disc_write(part, image + 0x20000, TEST_DISC_SIZE - 0x20000);
   WII_CHECK(wii_disc_open(&disc, path) == WII_DISC_OK);
   check_reads(&disc, image);
   wii_disc_close(&disc);
   unlink(path);
   unlink(part);
   free(image);
}

WII_TEST(disc_reads_a_wbfs_in_one_file_and_in_several)
{
   uint8_t *image = test_disc_make();
   uint8_t *wbfs = make_wbfs(image);
   char path[512], part[512];
   wii_disc disc;
   uint8_t data[64];

   test_disc_path(path, sizeof(path), ".wbfs");
   test_disc_write(path, wbfs, WBFS_SIZE);
   WII_CHECK(wii_disc_open(&disc, path) == WII_DISC_OK);
   WII_CHECK(disc.size == 4699979776ull);
   check_reads(&disc, image);
   /* What the file leaves out is zeros, up to the end of a real disc. */
   memset(data, 0xEE, sizeof(data));
   WII_CHECK(wii_disc_read(&disc, 4699979776ull - sizeof(data), data, sizeof(data)));
   for (unsigned i = 0; i < sizeof(data); i++) {
      WII_CHECK_U32(data[i], 0);
   }
   WII_CHECK(!wii_disc_read(&disc, 4699979776ull - 1u, data, 2));
   wii_disc_close(&disc);

   memcpy(part, path, sizeof(part));
   part[strlen(part) - 1u] = '1';
   test_disc_write(path, wbfs, 0x61111);
   WII_CHECK(wii_disc_open(&disc, path) == WII_DISC_INCOMPLETE);
   wii_disc_close(&disc);
   test_disc_write(part, wbfs + 0x61111, WBFS_SIZE - 0x61111);
   WII_CHECK(wii_disc_open(&disc, path) == WII_DISC_OK);
   check_reads(&disc, image);
   wii_disc_close(&disc);
   unlink(part);

   /* Sizes that make no sense. */
   wbfs[9] = 70;
   test_disc_write(path, wbfs, WBFS_SIZE);
   WII_CHECK(wii_disc_open(&disc, path) == WII_DISC_NOT_A_DISC);
   wii_disc_close(&disc);
   unlink(path);
   free(wbfs);
   free(image);
}

WII_TEST(disc_with_data_in_its_second_layer_is_as_large_as_one)
{
   uint8_t *image = test_disc_make();
   uint8_t *wbfs = make_wbfs(image);
   const uint32_t block = (uint32_t) (5000000000ull >> BLOCK_SHIFT);
   char path[512];
   wii_disc disc;

   wbfs[0x300 + block * 2u + 1u] = 1;
   test_disc_path(path, sizeof(path), ".wbfs");
   test_disc_write(path, wbfs, WBFS_SIZE);
   WII_CHECK(wii_disc_open(&disc, path) == WII_DISC_OK);
   WII_CHECK(disc.size == 8511160320ull);
   wii_disc_close(&disc);
   unlink(path);
   free(wbfs);
   free(image);
}

WII_TEST(disc_names_of_images_and_of_their_other_parts)
{
   WII_CHECK(wii_disc_is_image_name("Game [RABC01].wbfs"));
   WII_CHECK(wii_disc_is_image_name("game.ISO"));
   WII_CHECK(wii_disc_is_image_name("game.part0.iso"));
   WII_CHECK(!wii_disc_is_image_name("game.part1.iso"));
   WII_CHECK(!wii_disc_is_image_name("game.wbf1"));
   WII_CHECK(!wii_disc_is_image_name("game.iso1"));
   WII_CHECK(!wii_disc_is_image_name("._game.iso"));
   WII_CHECK(!wii_disc_is_image_name(".iso"));
   WII_CHECK(!wii_disc_is_image_name("boot.dol"));
}

typedef struct disc_fixture
{
   uint8_t *image;
   char path[512];
   wii_disc disc;
   wii_disc_info info;
   wii_disc_keys keys;
   wii_disc_partition partition;
} disc_fixture;

/* Open what is in f->image. */
static wii_disc_result
reopen(disc_fixture *f, const wii_disc_keys *keys)
{
   wii_disc_partition_close(&f->partition);
   wii_disc_close(&f->disc);
   test_disc_write(f->path, f->image, TEST_DISC_SIZE);
   WII_CHECK(wii_disc_open(&f->disc, f->path) == WII_DISC_OK);
   const wii_disc_result result = wii_disc_read_info(&f->disc, &f->info);
   return result != WII_DISC_OK ? result
                                : wii_disc_partition_open(&f->partition, &f->disc, &f->info,
                                                          f->info.game, keys);
}

static wii_disc_result
fixture_open(disc_fixture *f, unsigned key)
{
   memset(f, 0, sizeof(*f));
   f->image = test_disc_make();
   test_disc_path(f->path, sizeof(f->path), ".iso");
   test_disc_keys(&f->keys, key);
   return reopen(f, &f->keys);
}

static void
fixture_close(disc_fixture *f)
{
   wii_disc_partition_close(&f->partition);
   wii_disc_close(&f->disc);
   unlink(f->path);
   free(f->image);
}

static void
check_plain(disc_fixture *f, uint32_t offset, uint32_t size)
{
   uint8_t *data = malloc(size);
   WII_CHECK(data != NULL && wii_disc_partition_read(&f->partition, offset, data, size));
   unsigned wrong = 0;
   for (uint32_t i = 0; data && i < size; i++) {
      wrong += data[i] != test_disc_plain(offset + i);
   }
   WII_CHECK_U32(wrong, 0);
   free(data);
}

WII_TEST(disc_tells_what_it_is_and_finds_the_game)
{
   disc_fixture f;
   WII_CHECK(fixture_open(&f, 0) == WII_DISC_OK);
   WII_CHECK(strcmp(f.info.id, "TDSE01") == 0);
   WII_CHECK(strcmp(f.info.name, "A made-up disc") == 0);
   WII_CHECK_U32(f.info.number, 1);
   WII_CHECK_U32(f.info.version, 2);
   WII_CHECK_U32(f.info.region, 2);
   WII_CHECK(f.info.hashed && f.info.encrypted);
   WII_CHECK(f.info.game == TEST_DISC_PARTITION);
   WII_CHECK(f.partition.title == TEST_DISC_TITLE);
   WII_CHECK_U32(f.partition.ios, TEST_DISC_IOS);
   WII_CHECK_U32(f.partition.tmd_size, TEST_DISC_TMD_SIZE);
   WII_CHECK(f.partition.size == TEST_DISC_DATA);

   /* Only an update on it. */
   f.image[0x4002F] = 1;
   WII_CHECK(reopen(&f, &f.keys) == WII_DISC_NO_PARTITION);
   /* A GameCube disc, or anything else. */
   f.image[0x18] = 0;
   WII_CHECK(reopen(&f, &f.keys) == WII_DISC_NOT_A_DISC);
   fixture_close(&f);
}

WII_TEST(disc_partition_reads_decrypted_data)
{
   disc_fixture f;
   WII_CHECK(fixture_open(&f, 0) == WII_DISC_OK);
   check_plain(&f, 0, 1);
   check_plain(&f, 0x7C00 - 3, 9);     /* over the end of a cluster */
   check_plain(&f, 0x7C00 * 7 - 1, 3); /* and back, before what is kept */
   check_plain(&f, 0x20, 0x20);
   check_plain(&f, 0, TEST_DISC_DATA); /* more than is read at a time */
   check_plain(&f, TEST_DISC_DATA - 1, 1);
   uint8_t byte;
   WII_CHECK(!wii_disc_partition_read(&f.partition, TEST_DISC_DATA, &byte, 1));
   WII_CHECK(!wii_disc_partition_read(&f.partition, UINT64_MAX, &byte, 1));
   fixture_close(&f);
}

WII_TEST(disc_partition_finds_the_key_that_fits)
{
   disc_fixture f;
   /* The ticket names the first; packed images may be wrong about it. */
   for (unsigned i = 0; i < WII_DISC_KEYS; i++) {
      WII_CHECK(fixture_open(&f, i) == WII_DISC_OK);
      check_plain(&f, 0x100, 0x100);
      f.image[TEST_DISC_PARTITION + 0x1F1] = 0xC7;
      WII_CHECK(reopen(&f, &f.keys) == WII_DISC_OK);
      fixture_close(&f);
   }
   WII_CHECK(fixture_open(&f, WII_DISC_KEYS) == WII_DISC_WRONG_KEY);
   WII_CHECK(reopen(&f, NULL) == WII_DISC_NO_KEY);
   memset(&f.keys, 0, sizeof(f.keys));
   WII_CHECK(reopen(&f, &f.keys) == WII_DISC_NO_KEY);
   fixture_close(&f);
}

WII_TEST(disc_keys_are_at_their_places_in_the_otp)
{
   static const uint16_t places[] = { 0x014, 0x348, 0x0D0 };
   uint8_t otp[WII_OTP_SIZE] = { 0 };
   wii_disc_keys keys;
   for (unsigned i = 0; i < 3; i++) {
      memset(otp + places[i], (int) (i + 1u), 16);
   }
   wii_disc_keys_from_otp(&keys, otp);
   for (unsigned i = 0; i < 3; i++) {
      WII_CHECK(keys.key[i][0] == i + 1u && keys.key[i][15] == i + 1u);
   }
}

/* Tools leave out what a game does not use; reading it must not give noise,
 * nor hide the data after it. */
WII_TEST(disc_clusters_that_were_left_out_are_zeros)
{
   disc_fixture f;
   WII_CHECK(fixture_open(&f, 0) == WII_DISC_OK);
   memset(f.image + TEST_DISC_PARTITION + 0x20000 + 0x8000, 0, 0x8000);
   WII_CHECK(reopen(&f, &f.keys) == WII_DISC_OK);
   uint8_t data[0x7C00];
   WII_CHECK(wii_disc_partition_read(&f.partition, 0x7C00, data, sizeof(data)));
   for (unsigned i = 0; i < sizeof(data); i++) {
      if (data[i] != 0) {
         WII_CHECK_U32(data[i], 0);
         break;
      }
   }
   check_plain(&f, 0x7C00 * 2, 0x7C00);
   fixture_close(&f);
}

WII_TEST(disc_boot_runs_the_loader_and_then_the_game)
{
   disc_fixture f;
   uint8_t *ram = calloc(1, WII_MEM1_SIZE + WII_MEM2_SIZE);
   wii_memory memory;
   uint32_t entry = 0;
   uint32_t value = 0;
   WII_CHECK(ram != NULL);
   WII_CHECK(wii_memory_init(&memory, ram, WII_MEM1_SIZE, ram + WII_MEM1_SIZE, WII_MEM2_SIZE));
   WII_CHECK(fixture_open(&f, 0) == WII_DISC_OK);
   WII_CHECK(wii_disc_boot(&memory, &f.disc, &f.info, &f.partition, &entry) == WII_DISC_OK);
   WII_CHECK_U32(entry, TEST_DISC_ENTRY);
   unsigned wrong = 0;
   for (uint32_t i = 0; i < TEST_DISC_EXTRA_SIZE; i++) {
      wrong += ram[WII_MEM1_SIZE + 0x1000 + i] != test_disc_plain(TEST_DISC_EXTRA + i);
   }
   WII_CHECK_U32(wrong, 0);
   /* The disc's header, its partition, and a European TV. */
   WII_CHECK(memcmp(ram, f.image, 0x20) == 0);
   WII_CHECK(memcmp(ram + 0x3180, "TDSE", 4) == 0);
   WII_CHECK(wii_mem_read(&memory, 0x80003198u, 4, &value));
   WII_CHECK_U32(value, TEST_DISC_PARTITION >> 2);
   WII_CHECK(wii_mem_read(&memory, 0x800000CCu, 4, &value));
   WII_CHECK_U32(value, 1);

   wii_cpu *cpu = malloc(sizeof(*cpu));
   WII_CHECK(cpu != NULL);
   if (cpu) {
      wii_cpu_init(cpu, &memory, entry);
      wii_cpu_set_guest_mode(cpu, true);
      wii_cpu_set_sc_exit(cpu);
      WII_CHECK(wii_cpu_run(cpu, 100) == WII_HALT_SC);
      WII_CHECK_U32(cpu->gpr[3], 0x600DD15Cu);
      free(cpu);
   }
   fixture_close(&f);

   /* A disc that ends before its loader. */
   WII_CHECK(fixture_open(&f, 0) == WII_DISC_OK);
   f.partition.size = 0x2440;
   WII_CHECK(wii_disc_boot(&memory, &f.disc, &f.info, &f.partition, &entry) ==
             WII_DISC_BAD_LOADER);
   fixture_close(&f);
   free(ram);
}
