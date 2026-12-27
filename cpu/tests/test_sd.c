/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Host tests for the folder-backed SD card (sd.c). Guest-side changes are
 * made the way a FAT driver makes them: by writing directory entries, FAT
 * entries and data sectors. */
#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE

#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../src/nand_host.h"
#include "nand_test_root.h"
#include "wii/sd.h"

#define SECTOR WII_SD_SECTOR
#define PART WII_SD_PARTITION_START

static uint32_t
le32(const uint8_t *p)
{
   return (uint32_t) p[0] | ((uint32_t) p[1] << 8) | ((uint32_t) p[2] << 16) |
          ((uint32_t) p[3] << 24);
}

static void
put_le32(uint8_t *p, uint32_t v)
{
   p[0] = (uint8_t) v;
   p[1] = (uint8_t) (v >> 8);
   p[2] = (uint8_t) (v >> 16);
   p[3] = (uint8_t) (v >> 24);
}

typedef struct volume
{
   uint32_t spc;
   uint32_t fat_start;
   uint32_t data_start;
   uint32_t root;
   uint32_t next_free;
} volume;

static volume
read_volume(wii_sd *sd)
{
   uint8_t b[SECTOR];
   volume v;
   WII_CHECK(wii_sd_read(sd, PART, 1, b));
   v.spc = b[13];
   v.fat_start = PART + (b[14] | (b[15] << 8));
   v.data_start = v.fat_start + b[16] * le32(b + 36);
   v.root = le32(b + 44);
   WII_CHECK(wii_sd_read(sd, PART + 1, 1, b));
   v.next_free = le32(b + 492);
   return v;
}

static uint32_t
cluster_sector(const volume *v, uint32_t cluster)
{
   return v->data_start + (cluster - 2u) * v->spc;
}

static void
set_fat(wii_sd *sd, const volume *v, uint32_t cluster, uint32_t value)
{
   uint8_t b[SECTOR];
   const uint32_t sector = v->fat_start + cluster / 128u;
   WII_CHECK(wii_sd_read(sd, sector, 1, b));
   put_le32(b + (cluster % 128u) * 4u, value);
   WII_CHECK(wii_sd_write(sd, sector, 1, b));
}

static void
write_text(const char *root, const char *rel, const char *text)
{
   char path[NAND_TEST_PATH_MAX];
   snprintf(path, sizeof(path), "%s/%s", root, rel);
   WII_CHECK(nand_test_write_host(path, text, strlen(text)));
}

static bool
read_text(const char *root, const char *rel, char *out, size_t size)
{
   char path[NAND_TEST_PATH_MAX];
   snprintf(path, sizeof(path), "%s/%s", root, rel);
   FILE *file = fopen(path, "rb");
   if (!file) {
      return false;
   }
   const size_t n = fread(out, 1, size - 1u, file);
   out[n] = '\0';
   fclose(file);
   return true;
}

static bool
exists(const char *root, const char *rel)
{
   char path[NAND_TEST_PATH_MAX];
   struct stat info;
   snprintf(path, sizeof(path), "%s/%s", root, rel);
   return stat(path, &info) == 0;
}

static void
make_dir(const char *root, const char *rel)
{
   char path[NAND_TEST_PATH_MAX];
   snprintf(path, sizeof(path), "%s/%s", root, rel);
   WII_CHECK(mkdir(path, 0755) == 0);
}

/* The 32-byte short entry in the root directory that points at @p cluster. */
static uint32_t
find_root_entry(wii_sd *sd, const volume *v, uint32_t cluster, uint8_t *dir)
{
   WII_CHECK(wii_sd_read(sd, cluster_sector(v, v->root), v->spc, dir));
   for (uint32_t off = 0; off < v->spc * SECTOR; off += 32u) {
      const uint8_t *e = dir + off;
      if (e[0] != 0 && e[0] != 0xE5 && e[11] != 0x0F &&
          (((uint32_t) (e[20] | (e[21] << 8)) << 16) | (uint32_t) (e[26] | (e[27] << 8))) ==
             cluster) {
         return off;
      }
   }
   return UINT32_MAX;
}

typedef struct listed
{
   unsigned files, dirs, others;
   uint32_t size;
} listed;

static bool
note_entry(void *ctx, const char *name, wii_nand_host_kind kind, uint32_t size)
{
   listed *seen = ctx;
   if (kind == WII_NAND_HOST_FILE && strcmp(name, "five.txt") == 0) {
      seen->files++;
      seen->size = size;
   } else if (kind == WII_NAND_HOST_DIR && strcmp(name, "folder") == 0) {
      seen->dirs++;
   } else {
      seen->others++;
   }
   return true;
}

WII_TEST(host_listing_gives_kind_and_size)
{
   nand_test_root temp;
   nand_test_root_create(&temp);
   const char *root = temp.path;
   write_text(root, "five.txt", "12345");
   make_dir(root, "folder");
   listed seen = { 0 };
   WII_CHECK(wii_nand_host_list_stat(root, note_entry, &seen));
   WII_CHECK_U32(seen.files, 1);
   WII_CHECK_U32(seen.size, 5);
   WII_CHECK_U32(seen.dirs, 1);
   WII_CHECK_U32(seen.others, 0);
   char missing[NAND_TEST_PATH_MAX];
   snprintf(missing, sizeof(missing), "%s/none", root);
   WII_CHECK(!wii_nand_host_list_stat(missing, note_entry, &seen));
   nand_test_root_destroy(&temp);
}

WII_TEST(sd_empty_card_is_one_fat32_partition)
{
   wii_sd *sd = wii_sd_open(NULL);
   WII_CHECK(sd != NULL);
   uint8_t b[SECTOR];

   WII_CHECK(wii_sd_read(sd, 0, 1, b));
   WII_CHECK_U32(b[510] | (b[511] << 8), 0xAA55u);
   WII_CHECK_U32(b[0x1BE + 4], 0x0Cu);
   WII_CHECK_U32(le32(b + 0x1BE + 8), PART);
   WII_CHECK_U32(le32(b + 0x1BE + 12), wii_sd_sectors(sd) - PART);
   WII_CHECK_U32(wii_sd_sectors(sd), 8u * 1024u * 1024u * 2u);

   WII_CHECK(wii_sd_read(sd, PART, 1, b));
   WII_CHECK(memcmp(b + 82, "FAT32   ", 8) == 0);
   WII_CHECK_U32(b[11] | (b[12] << 8), SECTOR);
   WII_CHECK_U32(le32(b + 44), 2u);

   const volume v = read_volume(sd);
   WII_CHECK(wii_sd_read(sd, v.fat_start, 1, b));
   WII_CHECK_U32(le32(b + 8), 0x0FFFFFFFu); /* the root directory's chain */
   WII_CHECK(!wii_sd_read(sd, wii_sd_sectors(sd), 1, b));
   WII_CHECK(!wii_sd_dirty(sd));
   wii_sd_close(sd);
}

WII_TEST(sd_files_read_from_the_folder)
{
   nand_test_root root;
   nand_test_root_create(&root);
   make_dir(root.path, "apps");
   make_dir(root.path, "apps/libreshop");
   write_text(root.path, "apps/libreshop/config.json", "{\"repo\":\"x\"}");
   write_text(root.path, "Readme.txt", "hello");

   wii_sd *sd = wii_sd_open(root.path);
   WII_CHECK(sd != NULL);
   uint8_t b[SECTOR];
   const uint32_t sector = wii_sd_file_sector(sd, "apps/libreshop/config.json");
   WII_CHECK(sector != 0);
   WII_CHECK(wii_sd_read(sd, sector, 1, b));
   WII_CHECK(memcmp(b, "{\"repo\":\"x\"}", 12) == 0);
   WII_CHECK_U32(b[12], 0u);

   /* A mixed-case name gets long-name entries before its short entry. */
   const volume v = read_volume(sd);
   uint8_t *dir = malloc(v.spc * SECTOR);
   WII_CHECK(dir != NULL);
   const uint32_t readme = (wii_sd_file_sector(sd, "Readme.txt") - v.data_start) / v.spc + 2u;
   const uint32_t off = find_root_entry(sd, &v, readme, dir);
   WII_CHECK(off != UINT32_MAX && off >= 32u);
   WII_CHECK_U32(dir[off - 32u + 11], 0x0Fu);
   WII_CHECK_U32(dir[off - 32u + 1], 'R');
   WII_CHECK_U32(le32(dir + off + 28), 5u);
   free(dir);

   /* Nothing written: a sync leaves the folder alone. */
   wii_sd_sync_stats stats;
   WII_CHECK(wii_sd_sync(sd, &stats));
   WII_CHECK_U32(stats.files_written + stats.removed + stats.dirs_created, 0u);
   wii_sd_close(sd);
   nand_test_root_destroy(&root);
}

WII_TEST(sd_sync_writes_back_a_changed_file_only)
{
   nand_test_root root;
   nand_test_root_create(&root);
   write_text(root.path, "a.txt", "aaaa");
   write_text(root.path, "b.txt", "bbbb");

   wii_sd *sd = wii_sd_open(root.path);
   WII_CHECK(sd != NULL);
   uint8_t b[SECTOR];
   const uint32_t sector = wii_sd_file_sector(sd, "a.txt");
   WII_CHECK(wii_sd_read(sd, sector, 1, b));
   memcpy(b, "AAAA", 4);
   WII_CHECK(wii_sd_write(sd, sector, 1, b));
   WII_CHECK(wii_sd_dirty(sd));

   wii_sd_sync_stats stats;
   WII_CHECK(wii_sd_sync(sd, &stats));
   WII_CHECK_U32(stats.files_written, 1u);
   WII_CHECK_U32(stats.removed, 0u);
   char text[16];
   WII_CHECK(read_text(root.path, "a.txt", text, sizeof(text)));
   WII_CHECK(strcmp(text, "AAAA") == 0);
   WII_CHECK(read_text(root.path, "b.txt", text, sizeof(text)));
   WII_CHECK(strcmp(text, "bbbb") == 0);
   WII_CHECK(!exists(root.path, "a.txt.tucuxi-new"));
   wii_sd_close(sd);
   nand_test_root_destroy(&root);
}

WII_TEST(sd_sync_removes_deleted_and_adds_new_files)
{
   nand_test_root root;
   nand_test_root_create(&root);
   write_text(root.path, "gone.txt", "old");
   make_dir(root.path, "empty");

   wii_sd *sd = wii_sd_open(root.path);
   WII_CHECK(sd != NULL);
   const volume v = read_volume(sd);
   uint8_t *dir = malloc(v.spc * SECTOR);
   WII_CHECK(dir != NULL);

   /* Delete gone.txt: mark its short entry free. */
   const uint32_t gone = (wii_sd_file_sector(sd, "gone.txt") - v.data_start) / v.spc + 2u;
   uint32_t off = find_root_entry(sd, &v, gone, dir);
   WII_CHECK(off != UINT32_MAX);
   dir[off] = 0xE5;
   set_fat(sd, &v, gone, 0);

   /* Add NEW.TXT in the first free entry and the first free cluster. */
   uint32_t slot = 0;
   while (dir[slot] != 0) {
      slot += 32u;
   }
   uint8_t *e = dir + slot;
   memset(e, 0, 32);
   memcpy(e, "NEW     TXT", 11);
   e[11] = 0x20;
   e[20] = (uint8_t) (v.next_free >> 16);
   e[21] = (uint8_t) (v.next_free >> 24);
   e[26] = (uint8_t) v.next_free;
   e[27] = (uint8_t) (v.next_free >> 8);
   put_le32(e + 28, 5);
   WII_CHECK(wii_sd_write(sd, cluster_sector(&v, v.root), v.spc, dir));
   set_fat(sd, &v, v.next_free, 0x0FFFFFFFu);
   uint8_t b[SECTOR] = "fresh";
   WII_CHECK(wii_sd_write(sd, cluster_sector(&v, v.next_free), 1, b));

   wii_sd_sync_stats stats;
   WII_CHECK(wii_sd_sync(sd, &stats));
   WII_CHECK_U32(stats.files_written, 1u);
   WII_CHECK_U32(stats.removed, 1u);
   WII_CHECK(!exists(root.path, "gone.txt"));
   WII_CHECK(exists(root.path, "empty"));
   char text[16];
   WII_CHECK(read_text(root.path, "NEW.TXT", text, sizeof(text)));
   WII_CHECK(strcmp(text, "fresh") == 0);
   free(dir);
   wii_sd_close(sd);
   nand_test_root_destroy(&root);
}

WII_TEST(sd_open_creates_a_missing_folder)
{
   nand_test_root root;
   char path[NAND_TEST_PATH_MAX];
   nand_test_root_create(&root);
   snprintf(path, sizeof(path), "%s/sd", root.path);
   wii_sd *sd = wii_sd_open(path);
   WII_CHECK(sd != NULL);
   WII_CHECK(exists(root.path, "sd"));
   wii_sd_close(sd);
   nand_test_root_destroy(&root);
}
