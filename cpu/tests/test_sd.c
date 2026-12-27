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

/* Create a file in the root directory as a FAT driver would. */
static void
guest_adds(wii_sd *sd, const volume *v, uint32_t cluster, const char *short_name, const char *text)
{
   uint8_t *dir = malloc(v->spc * SECTOR);
   WII_CHECK(dir != NULL);
   WII_CHECK(wii_sd_read(sd, cluster_sector(v, v->root), v->spc, dir));
   uint32_t slot = 0;
   while (dir[slot] != 0) {
      slot += 32u;
   }
   uint8_t *e = dir + slot;
   memcpy(e, short_name, 11);
   e[11] = 0x20;
   e[20] = (uint8_t) (cluster >> 16);
   e[26] = (uint8_t) cluster;
   e[27] = (uint8_t) (cluster >> 8);
   put_le32(e + 28, (uint32_t) strlen(text));
   WII_CHECK(wii_sd_write(sd, cluster_sector(v, v->root), v->spc, dir));
   set_fat(sd, v, cluster, 0x0FFFFFFFu);
   uint8_t b[SECTOR] = { 0 };
   memcpy(b, text, strlen(text));
   WII_CHECK(wii_sd_write(sd, cluster_sector(v, cluster), 1, b));
   free(dir);
}

static void
guest_removes(wii_sd *sd, const volume *v, const char *name)
{
   uint8_t *dir = malloc(v->spc * SECTOR);
   WII_CHECK(dir != NULL);
   const uint32_t cluster = (wii_sd_file_sector(sd, name) - v->data_start) / v->spc + 2u;
   const uint32_t off = find_root_entry(sd, v, cluster, dir);
   WII_CHECK(off != UINT32_MAX);
   if (off != UINT32_MAX) {
      dir[off] = 0xE5;
      WII_CHECK(wii_sd_write(sd, cluster_sector(v, v->root), v->spc, dir));
      set_fat(sd, v, cluster, 0);
   }
   free(dir);
}

static void
note_change(void *ctx, wii_sd_change change, const char *path)
{
   char *log = ctx;
   const size_t n = strlen(log);
   snprintf(log + n, 256u - n, "%u:%s ", (unsigned) change, path);
}

static wii_sd_rules
rules_from(const char *text)
{
   wii_sd_rules rules;
   wii_sd_rules_parse(&rules, "me", text, strlen(text), NULL);
   return rules;
}

WII_TEST(sd_rules_hide_files_and_never_touch_them)
{
   nand_test_root root;
   nand_test_root_create(&root);
   make_dir(root.path, "apps");
   make_dir(root.path, "apps/me");
   make_dir(root.path, "apps/other");
   write_text(root.path, "apps/me/boot.dol", "me");
   write_text(root.path, "apps/other/boot.dol", "other");
   write_text(root.path, "HIDDEN.TXT", "secret");
   const wii_sd_rules rules = rules_from("me:\n  hidden.txt: None\n");
   wii_sd *sd = wii_sd_open_rules(root.path, &rules);
   WII_CHECK(sd != NULL);
   WII_CHECK(wii_sd_file_sector(sd, "apps/me/boot.dol") != 0);
   WII_CHECK(wii_sd_file_sector(sd, "apps/other/boot.dol") == 0);
   WII_CHECK(wii_sd_file_sector(sd, "HIDDEN.TXT") == 0);

   /* The guest cannot see the name, so it may well use it. */
   const volume v = read_volume(sd);
   guest_adds(sd, &v, v.next_free, "HIDDEN  TXT", "mine");
   char log[256] = "";
   wii_sd_set_change_fn(sd, note_change, log);
   wii_sd_sync_stats stats;
   WII_CHECK(wii_sd_sync(sd, &stats));
   WII_CHECK_U32(stats.rejected, 1);
   WII_CHECK_U32(stats.files_written, 0);
   WII_CHECK_U32(stats.removed, 0);
   WII_CHECK(strcmp(log, "3:HIDDEN.TXT ") == 0);
   char text[16];
   WII_CHECK(read_text(root.path, "HIDDEN.TXT", text, sizeof(text)));
   WII_CHECK(strcmp(text, "secret") == 0);
   WII_CHECK(read_text(root.path, "apps/other/boot.dol", text, sizeof(text)));
   WII_CHECK(strcmp(text, "other") == 0);
   wii_sd_close(sd);
   nand_test_root_destroy(&root);
}

WII_TEST(sd_rules_read_only_drops_changes)
{
   nand_test_root root;
   nand_test_root_create(&root);
   write_text(root.path, "CHANGE.TXT", "old");
   write_text(root.path, "DELETE.TXT", "keep");
   const wii_sd_rules rules = rules_from("me:\n  Root: ReadOnly\n");
   wii_sd *sd = wii_sd_open_rules(root.path, &rules);
   WII_CHECK(sd != NULL);
   const volume v = read_volume(sd);
   const uint32_t sector = wii_sd_file_sector(sd, "CHANGE.TXT");
   WII_CHECK(sector != 0);
   uint8_t b[SECTOR] = "new";
   WII_CHECK(wii_sd_write(sd, sector, 1, b));
   guest_removes(sd, &v, "DELETE.TXT");
   /* Until it stops, the guest sees its own change. */
   memset(b, 0, sizeof(b));
   WII_CHECK(wii_sd_read(sd, sector, 1, b));
   WII_CHECK(memcmp(b, "new", 3) == 0);
   wii_sd_sync_stats stats;
   WII_CHECK(wii_sd_sync(sd, &stats));
   WII_CHECK_U32(stats.rejected, 2);
   char text[16];
   WII_CHECK(read_text(root.path, "CHANGE.TXT", text, sizeof(text)));
   WII_CHECK(strcmp(text, "old") == 0);
   WII_CHECK(exists(root.path, "DELETE.TXT"));
   wii_sd_close(sd);
   nand_test_root_destroy(&root);
}

WII_TEST(sd_rules_write_only_adds_but_does_not_replace)
{
   nand_test_root root;
   nand_test_root_create(&root);
   write_text(root.path, "TAKEN.TXT", "first");
   const wii_sd_rules rules = rules_from("me:\n  Root: WriteOnly\n");
   wii_sd *sd = wii_sd_open_rules(root.path, &rules);
   WII_CHECK(sd != NULL);
   WII_CHECK(wii_sd_file_sector(sd, "TAKEN.TXT") == 0);
   const volume v = read_volume(sd);
   guest_adds(sd, &v, v.next_free, "TAKEN   TXT", "second");
   guest_adds(sd, &v, v.next_free + 1u, "ADDED   TXT", "third");
   wii_sd_sync_stats stats;
   WII_CHECK(wii_sd_sync(sd, &stats));
   WII_CHECK_U32(stats.rejected, 1);
   WII_CHECK_U32(stats.files_written, 1);
   char text[16];
   WII_CHECK(read_text(root.path, "TAKEN.TXT", text, sizeof(text)));
   WII_CHECK(strcmp(text, "first") == 0);
   WII_CHECK(read_text(root.path, "ADDED.TXT", text, sizeof(text)));
   WII_CHECK(strcmp(text, "third") == 0);
   wii_sd_close(sd);
   nand_test_root_destroy(&root);
}

WII_TEST(sd_rules_keep_the_original_when_its_new_place_is_rejected)
{
   nand_test_root root;
   nand_test_root_create(&root);
   write_text(root.path, "SAVE.TXT", "only");
   const wii_sd_rules rules = rules_from("me:\n  moved.txt: None\n");
   wii_sd *sd = wii_sd_open_rules(root.path, &rules);
   WII_CHECK(sd != NULL);
   const volume v = read_volume(sd);
   guest_adds(sd, &v, v.next_free, "MOVED   TXT", "only");
   guest_removes(sd, &v, "SAVE.TXT");
   wii_sd_sync_stats stats;
   WII_CHECK(wii_sd_sync(sd, &stats));
   WII_CHECK_U32(stats.rejected, 1);
   WII_CHECK_U32(stats.kept, 1);
   WII_CHECK_U32(stats.removed, 0);
   WII_CHECK(exists(root.path, "SAVE.TXT"));
   WII_CHECK(!exists(root.path, "MOVED.TXT"));
   wii_sd_close(sd);
   nand_test_root_destroy(&root);
}

/* libfat writes whole cache pages, so a file's own sectors come back unchanged
 * when a new file lies beside it. */
WII_TEST(sd_sync_leaves_a_file_written_back_unchanged)
{
   nand_test_root root;
   nand_test_root_create(&root);
   write_text(root.path, "SAME.TXT", "same");
   wii_sd *sd = wii_sd_open(root.path);
   WII_CHECK(sd != NULL);
   const uint32_t sector = wii_sd_file_sector(sd, "SAME.TXT");
   uint8_t b[2u * SECTOR];
   WII_CHECK(wii_sd_read(sd, sector, 2, b));
   memset(b + 4, 0xAA, sizeof(b) - 4u); /* past the end: not the file's */
   WII_CHECK(wii_sd_write(sd, sector, 2, b));
   wii_sd_sync_stats stats;
   WII_CHECK(wii_sd_sync(sd, &stats));
   WII_CHECK_U32(stats.files_written, 0);
   b[3] = 'E';
   WII_CHECK(wii_sd_write(sd, sector, 1, b));
   WII_CHECK(wii_sd_sync(sd, &stats));
   WII_CHECK_U32(stats.files_written, 1);
   char text[16];
   WII_CHECK(read_text(root.path, "SAME.TXT", text, sizeof(text)));
   WII_CHECK(strcmp(text, "samE") == 0);
   wii_sd_close(sd);
   nand_test_root_destroy(&root);
}
