/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Drives made here from Microsoft's exFAT and FAT specifications. */
#include "test.h"

#include <stdlib.h>
#include <string.h>

#include "wii/drive_files.h"

#define SECTOR 512u
#define PARTITION 64u /* where it starts */

/* exFAT, in clusters of 32 KB. */
#define EX_CLUSTER 0x8000u
#define EX_CLUSTERS 1400u
#define EX_FAT 128u  /* sectors into the partition */
#define EX_HEAP 256u
#define EX_WHOLE 40u    /* first cluster of the file in one piece */
#define EX_PIECES 700u  /* and of the one in pieces of two clusters */

/* FAT32, in clusters of one sector: it needs 65,525 of them. */
#define F32_CLUSTERS 70000u
#define F32_RESERVED 32u
#define F32_FAT_SECTORS 560u
#define F32_DATA (F32_RESERVED + F32_FAT_SECTORS)
#define F32_FIRST 1000u

#define BIG (20u << 20)

typedef struct fake_drive
{
   uint8_t *data;
   size_t sectors;
   uint32_t failing; /* sector that cannot be read, if not 0 */
   unsigned reads;
} fake_drive;

static bool
read_sectors(void *context, uint64_t sector, uint32_t count, void *data)
{
   fake_drive *drive = context;
   drive->reads++;
   if (sector + count > drive->sectors ||
       (drive->failing != 0 && sector <= drive->failing && drive->failing < sector + count)) {
      return false;
   }
   memcpy(data, drive->data + sector * SECTOR, (size_t) count * SECTOR);
   return true;
}

static wii_drive_source
source_of(fake_drive *drive)
{
   return (wii_drive_source) { read_sectors, drive, SECTOR };
}

static void
put(uint8_t *to, uint64_t value, unsigned bytes)
{
   for (unsigned i = 0; i < bytes; i++) {
      to[i] = (uint8_t) (value >> (8u * i));
   }
}

static uint8_t
pattern(uint32_t offset)
{
   return (uint8_t) ((offset * 2654435761u) >> 24);
}

static void
fill(uint8_t *to, uint32_t offset, uint32_t size)
{
   for (uint32_t i = 0; i < size; i++) {
      to[i] = pattern(offset + i);
   }
}

static fake_drive
make_drive(size_t sectors, uint8_t type)
{
   fake_drive drive = { calloc(sectors, SECTOR), sectors, 0, 0 };
   uint8_t *entry = drive.data + 446;
   entry[4] = type;
   put(entry + 8, PARTITION, 4);
   put(entry + 12, sectors - PARTITION, 4);
   put(drive.data + 510, 0xAA55, 2);
   return drive;
}

/* ---- exFAT ---- */

static uint8_t *
ex_cluster(fake_drive *drive, uint32_t cluster)
{
   return drive->data + (size_t) (PARTITION + EX_HEAP) * SECTOR +
          (size_t) (cluster - 2u) * EX_CLUSTER;
}

static uint16_t
rotate_add(uint16_t sum, uint8_t byte)
{
   return (uint16_t) ((uint16_t) (sum << 15 | sum >> 1) + byte);
}

/* Three entries: file, stream and name (at most 15 characters). */
static uint8_t *
ex_entry(uint8_t *to, const char *name, bool folder, bool whole, uint32_t cluster, uint64_t size)
{
   const size_t length = strlen(name);
   uint16_t hash = 0;
   uint16_t sum = 0;
   to[0] = 0x85;
   to[1] = 2;
   to[4] = folder ? 0x10 : 0x20;
   to[32] = 0xC0;
   to[33] = whole ? 0x03 : 0x01;
   to[35] = (uint8_t) length;
   put(to + 40, size, 8);
   put(to + 52, cluster, 4);
   put(to + 56, size, 8);
   to[64] = 0xC1;
   for (size_t i = 0; i < length; i++) {
      const uint8_t c = (uint8_t) name[i];
      to[66 + 2 * i] = c;
      hash = rotate_add(hash, c >= 'a' && c <= 'z' ? (uint8_t) (c - 32) : c);
      hash = rotate_add(hash, 0);
   }
   put(to + 36, hash, 2);
   for (unsigned i = 0; i < 96u; i++) {
      if (i != 2u && i != 3u) {
         sum = rotate_add(sum, to[i]);
      }
   }
   put(to + 2, sum, 2);
   return to + 96;
}

static fake_drive
make_exfat(void)
{
   const size_t sectors = EX_HEAP + (size_t) EX_CLUSTERS * (EX_CLUSTER / SECTOR);
   fake_drive drive = make_drive(PARTITION + sectors, 0x07);
   uint8_t *boot = drive.data + PARTITION * SECTOR;
   uint8_t *fat = boot + EX_FAT * SECTOR;
   memcpy(boot, "\xEB\x76\x90" "EXFAT   ", 11);
   put(boot + 64, PARTITION, 8);
   put(boot + 72, sectors, 8);
   put(boot + 80, EX_FAT, 4);
   put(boot + 84, EX_HEAP - EX_FAT, 4);
   put(boot + 88, EX_HEAP, 4);
   put(boot + 92, EX_CLUSTERS, 4);
   put(boot + 96, 4, 4); /* the root */
   put(boot + 104, 0x0100, 2);
   boot[108] = 9; /* 512 bytes a sector */
   boot[109] = 6; /* 64 sectors a cluster */
   boot[110] = 1;
   put(boot + 510, 0xAA55, 2);

   put(fat, 0xFFFFFFF8u, 4);
   for (unsigned i = 1; i < 6u; i++) {
      put(fat + 4u * i, 0xFFFFFFFFu, 4);
   }
   uint8_t *root = ex_cluster(&drive, 4);
   root[0] = 0x81; /* the bitmap */
   put(root + 20, 2, 4);
   put(root + 24, (EX_CLUSTERS + 7u) / 8u, 8);
   root += 32;
   root[0] = 0x82; /* the table of capitals */
   put(root + 20, 3, 4);
   put(root + 24, 128, 8);
   root = ex_entry(root + 32, "games", true, false, 5, EX_CLUSTER);
   (void) ex_entry(root, "small.txt", false, true, 30, 5);
   memcpy(ex_cluster(&drive, 30), "hello", 5);

   uint8_t *games = ex_entry(ex_cluster(&drive, 5), "Whole.iso", false, true, EX_WHOLE, BIG);
   (void) ex_entry(games, "Pieces.iso", false, false, EX_PIECES, BIG);
   const uint32_t clusters = BIG / EX_CLUSTER;
   for (uint32_t i = 0; i < clusters; i++) {
      /* Pairs of clusters change places: 0 1 4 5 2 3 6 7 ... */
      static const uint8_t place[8] = { 0, 1, 4, 5, 2, 3, 6, 7 };
      const uint32_t here = EX_PIECES + i / 8u * 8u + place[i % 8u];
      const uint32_t next = EX_PIECES + (i + 1u) / 8u * 8u + place[(i + 1u) % 8u];
      put(fat + 4u * here, i + 1u == clusters ? 0xFFFFFFFFu : next, 4);
      fill(ex_cluster(&drive, here), i * EX_CLUSTER, EX_CLUSTER);
      fill(ex_cluster(&drive, EX_WHOLE + i), i * EX_CLUSTER, EX_CLUSTER);
   }
   return drive;
}

/* ---- FAT32 ---- */

static fake_drive
make_fat32(void)
{
   fake_drive drive = make_drive(PARTITION + F32_DATA + F32_CLUSTERS, 0x0C);
   uint8_t *boot = drive.data + PARTITION * SECTOR;
   uint8_t *fat = boot + F32_RESERVED * SECTOR;
   uint8_t *root = boot + F32_DATA * SECTOR; /* cluster 2 */
   memcpy(boot, "\xEB\x58\x90" "MSDOS5.0", 11);
   put(boot + 11, SECTOR, 2);
   boot[13] = 1; /* sector a cluster */
   put(boot + 14, F32_RESERVED, 2);
   boot[16] = 1; /* FAT */
   boot[21] = 0xF8;
   put(boot + 32, F32_DATA + F32_CLUSTERS, 4);
   put(boot + 36, F32_FAT_SECTORS, 4);
   put(boot + 44, 2, 4); /* the root */
   boot[66] = 0x29;
   memcpy(boot + 82, "FAT32   ", 8);
   put(boot + 510, 0xAA55, 2);

   put(fat, 0x0FFFFFF8u, 4);
   put(fat + 4, 0x0FFFFFFFu, 4);
   put(fat + 8, 0x0FFFFFFFu, 4);
   memcpy(root, "GAME    ISO", 11);
   root[11] = 0x20;
   put(root + 20, F32_FIRST >> 16, 2);
   put(root + 26, F32_FIRST & 0xFFFFu, 2);
   put(root + 28, BIG, 4);
   const uint32_t clusters = BIG / SECTOR;
   for (uint32_t i = 0; i < clusters; i++) {
      put(fat + 4u * (F32_FIRST + i),
          i + 1u == clusters ? 0x0FFFFFFFu : F32_FIRST + i + 1u, 4);
   }
   fill(root + (size_t) (F32_FIRST - 2u) * SECTOR, 0, BIG);
   return drive;
}

/* ---- Tests ---- */

static bool
right_at(wii_drive_file *file, uint32_t offset, uint32_t size)
{
   uint8_t *data = malloc(size);
   bool right = data && wii_drive_file_read(file, offset, data, size) == (int64_t) size;
   for (uint32_t i = 0; right && i < size; i++) {
      right = data[i] == pattern(offset + i);
   }
   free(data);
   return right;
}

static void
check_big_file(const char *path)
{
   wii_drive_file *file = wii_drive_file_open(path);
   WII_CHECK(file != NULL);
   if (!file) {
      return;
   }
   WII_CHECK(wii_drive_file_size(file) == BIG);
   WII_CHECK(right_at(file, 0, 100));
   WII_CHECK(right_at(file, 1000, 0x30000));
   /* Far in, over the edges of clusters, back and forth. */
   WII_CHECK(right_at(file, BIG - 70001u, 70001));
   WII_CHECK(right_at(file, (17u << 20) - 5u, 0x20000));
   WII_CHECK(right_at(file, 3u << 20, 0x8000));
   WII_CHECK(right_at(file, (18u << 20) + 513u, 1));
   uint8_t end[16];
   WII_CHECK(wii_drive_file_read(file, BIG - 4u, end, sizeof(end)) == 4);
   WII_CHECK(wii_drive_file_read(file, BIG, end, sizeof(end)) == 0);
   wii_drive_file_close(file);
}

WII_TEST(drive_files_reads_exfat)
{
   fake_drive drive = make_exfat();
   const wii_drive_source source = source_of(&drive);
   const wii_drive_mounted mounted = wii_drive_mount(&source);
   WII_CHECK(mounted.ok);
   WII_CHECK_U32(mounted.format, WII_DRIVE_EXFAT);
   WII_CHECK(mounted.first == PARTITION);

   wii_drive_entry entry;
   WII_CHECK(wii_drive_stat("/", &entry) && entry.is_folder);
   WII_CHECK(wii_drive_stat("/GAMES", &entry) && entry.is_folder);
   WII_CHECK(wii_drive_stat("/games/whole.ISO", &entry) && !entry.is_folder);
   WII_CHECK(entry.size == BIG && strcmp(entry.name, "Whole.iso") == 0);
   WII_CHECK(!wii_drive_stat("/games/none.iso", &entry));
   WII_CHECK(wii_drive_file_open("/none.iso") == NULL);
   WII_CHECK(wii_drive_file_open("/games") == NULL);
   WII_CHECK(wii_drive_folder_open("/small.txt") == NULL);

   unsigned count = 0;
   wii_drive_folder *folder = wii_drive_folder_open("/games");
   WII_CHECK(folder != NULL);
   while (folder && wii_drive_folder_next(folder, &entry)) {
      count++;
   }
   wii_drive_folder_close(folder);
   WII_CHECK_U32(count, 2);

   check_big_file("/games/Whole.iso");
   check_big_file("/games/Pieces.iso");

   /* A sector that cannot be read is an error, not data. */
   wii_drive_file *file = wii_drive_file_open("/games/Whole.iso");
   uint8_t data[SECTOR];
   drive.failing = PARTITION + EX_HEAP + (EX_WHOLE - 2u) * (EX_CLUSTER / SECTOR);
   WII_CHECK(file && wii_drive_file_read(file, 0, data, sizeof(data)) == -1);
   wii_drive_file_close(file);

   wii_drive_unmount();
   WII_CHECK(!wii_drive_stat("/games", &entry));
   WII_CHECK(!wii_drive_stat("/", &entry));
   free(drive.data);
}

WII_TEST(drive_files_reads_fat32)
{
   fake_drive drive = make_fat32();
   const wii_drive_source source = source_of(&drive);
   const wii_drive_mounted mounted = wii_drive_mount(&source);
   WII_CHECK(mounted.ok);
   WII_CHECK_U32(mounted.format, WII_DRIVE_FAT32);
   check_big_file("/game.iso");

   /* Once the clusters are mapped, going back does not follow the FAT. */
   wii_drive_file *file = wii_drive_file_open("/game.iso");
   WII_CHECK(file && right_at(file, 19u << 20, 0x8000));
   drive.reads = 0;
   WII_CHECK(file && right_at(file, 17u << 20, 0x8000));
   WII_CHECK(drive.reads < 100u); /* 64 sectors, one a cluster */
   wii_drive_file_close(file);
   wii_drive_unmount();
   free(drive.data);
}

WII_TEST(drive_files_says_what_it_cannot_mount)
{
   fake_drive drive = make_drive(PARTITION + 8u, 0x07);
   const wii_drive_source source = source_of(&drive);
   uint8_t *boot = drive.data + PARTITION * SECTOR;
   memcpy(boot + 3, "NTFS    ", 8);
   put(boot + 510, 0xAA55, 2);
   wii_drive_mounted mounted = wii_drive_mount(&source);
   WII_CHECK(!mounted.ok);
   WII_CHECK_U32(mounted.format, WII_DRIVE_NTFS);
   /* Named exFAT, with nothing behind it. */
   memcpy(boot + 3, "EXFAT   ", 8);
   mounted = wii_drive_mount(&source);
   WII_CHECK(!mounted.ok);
   WII_CHECK_U32(mounted.format, WII_DRIVE_EXFAT);
   memset(drive.data, 0, SECTOR);
   mounted = wii_drive_mount(&source);
   WII_CHECK(!mounted.ok);
   WII_CHECK_U32(mounted.format, WII_DRIVE_UNKNOWN);
   free(drive.data);
}
