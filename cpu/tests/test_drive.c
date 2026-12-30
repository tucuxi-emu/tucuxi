/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <stdlib.h>
#include <string.h>

#include "wii/drive.h"

#define SECTORS 256u

typedef struct fake_drive
{
   uint8_t *data;
   uint32_t sector_size;
   unsigned reads;
} fake_drive;

static fake_drive
make(uint32_t sector_size)
{
   return (fake_drive) { calloc(SECTORS, sector_size), sector_size, 0 };
}

static bool
read_sector(void *context, uint64_t sector, void *data)
{
   fake_drive *drive = context;
   drive->reads++;
   if (sector >= SECTORS) {
      return false;
   }
   memcpy(data, drive->data + sector * drive->sector_size, drive->sector_size);
   return true;
}

static uint8_t *
at(fake_drive *drive, unsigned sector)
{
   return drive->data + sector * drive->sector_size;
}

static void
put32(uint8_t *to, uint32_t value)
{
   for (unsigned i = 0; i < 4u; i++) {
      to[i] = (uint8_t) (value >> (8u * i));
   }
}

static void
sign(uint8_t *sector)
{
   sector[510] = 0x55;
   sector[511] = 0xAA;
}

static void
entry(uint8_t *sector, unsigned index, uint8_t type, uint32_t first, uint32_t count)
{
   uint8_t *to = sector + 446u + index * 16u;
   to[4] = type;
   put32(to + 8, first);
   put32(to + 12, count);
   sign(sector);
}

static void
format(uint8_t *sector, const char *name, unsigned offset)
{
   memcpy(sector + offset, name, 8);
   sign(sector);
}

static int
list(fake_drive *drive, wii_drive_part *parts, unsigned max)
{
   memset(parts, 0xEE, max * sizeof(*parts));
   return wii_drive_list(read_sector, drive, drive->sector_size, parts, max);
}

WII_TEST(drive_lists_an_mbr)
{
   fake_drive drive = make(512);
   wii_drive_part parts[8];
   entry(at(&drive, 0), 0, 0x0C, 8, 10);
   entry(at(&drive, 0), 1, 0x07, 20, 30);
   entry(at(&drive, 0), 3, 0x07, 60, 5);
   format(at(&drive, 8), "FAT32   ", 82);
   format(at(&drive, 20), "EXFAT   ", 3);
   format(at(&drive, 60), "NTFS    ", 3);
   WII_CHECK_U32((uint32_t) list(&drive, parts, 8), 3);
   WII_CHECK(parts[0].first == 8 && parts[0].sectors == 10);
   WII_CHECK_U32(parts[0].format, WII_DRIVE_FAT32);
   WII_CHECK(parts[1].first == 20 && parts[1].sectors == 30);
   WII_CHECK_U32(parts[1].format, WII_DRIVE_EXFAT);
   WII_CHECK_U32(parts[2].format, WII_DRIVE_NTFS);
   WII_CHECK_U32((uint32_t) list(&drive, parts, 2), 2);
   free(drive.data);
}

WII_TEST(drive_lists_logical_partitions)
{
   fake_drive drive = make(512);
   wii_drive_part parts[8];
   entry(at(&drive, 0), 0, 0x0C, 4, 4);
   entry(at(&drive, 0), 1, 0x0F, 40, 60);
   entry(at(&drive, 40), 0, 0x07, 2, 10); /* at 42 */
   entry(at(&drive, 40), 1, 0x05, 20, 20);
   entry(at(&drive, 60), 0, 0x07, 3, 10); /* at 63 */
   memcpy(at(&drive, 42), "WBFS", 4);
   WII_CHECK_U32((uint32_t) list(&drive, parts, 8), 3);
   WII_CHECK(parts[1].first == 42);
   WII_CHECK_U32(parts[1].format, WII_DRIVE_WBFS);
   WII_CHECK(parts[2].first == 63);
   WII_CHECK_U32(parts[2].format, WII_DRIVE_UNKNOWN);

   /* A chain that comes back to itself ends. */
   entry(at(&drive, 60), 1, 0x05, 20, 20);
   wii_drive_part many[64];
   WII_CHECK(list(&drive, many, 64) < 64);
   free(drive.data);
}

static void
check_gpt(uint32_t sector_size)
{
   fake_drive drive = make(sector_size);
   wii_drive_part parts[8];
   entry(at(&drive, 0), 0, 0xEE, 1, 0xFFFFFFFFu);
   uint8_t *header = at(&drive, 1);
   memcpy(header, "EFI PART", 8);
   put32(header + 72, 2);
   put32(header + 80, 128);
   put32(header + 84, 128);
   /* The first and the sixth: with small sectors, in different ones. */
   uint8_t *entries = at(&drive, 2);
   entries[0] = 0xA2;
   put32(entries + 32, 40);
   put32(entries + 40, 49);
   entries[5 * 128] = 0xA2;
   put32(entries + 5 * 128 + 32, 50);
   put32(entries + 5 * 128 + 40, 50);
   format(at(&drive, 40), "EXFAT   ", 3);
   WII_CHECK_U32((uint32_t) list(&drive, parts, 8), 2);
   WII_CHECK(parts[0].first == 40 && parts[0].sectors == 10);
   WII_CHECK_U32(parts[0].format, WII_DRIVE_EXFAT);
   WII_CHECK(parts[1].first == 50 && parts[1].sectors == 1);

   /* Entries that make no sense. */
   put32(header + 84, 0);
   WII_CHECK_U32((uint32_t) list(&drive, parts, 8), 0);
   put32(header + 84, 0x10000);
   WII_CHECK_U32((uint32_t) list(&drive, parts, 8), 0);
   free(drive.data);
}

WII_TEST(drive_lists_a_gpt)
{
   check_gpt(512);
   check_gpt(4096);
}

WII_TEST(drive_without_a_table)
{
   fake_drive drive = make(512);
   wii_drive_part parts[2];
   /* Blank, or formatted by the Wii U. */
   WII_CHECK_U32((uint32_t) list(&drive, parts, 2), 0);
   memcpy(at(&drive, 0), "WBFS", 4);
   WII_CHECK_U32((uint32_t) list(&drive, parts, 2), 1);
   WII_CHECK(parts[0].first == 0);
   WII_CHECK_U32(parts[0].format, WII_DRIVE_WBFS);
   memset(at(&drive, 0), 0, 512);
   format(at(&drive, 0), "FAT32   ", 82);
   WII_CHECK_U32((uint32_t) list(&drive, parts, 2), 1);
   WII_CHECK_U32(parts[0].format, WII_DRIVE_FAT32);
   memset(at(&drive, 0), 0, 512);
   format(at(&drive, 0), "FAT16   ", 54);
   WII_CHECK_U32((uint32_t) list(&drive, parts, 2), 1);
   WII_CHECK_U32(parts[0].format, WII_DRIVE_FAT);
   free(drive.data);
}

WII_TEST(drive_refuses_odd_sectors)
{
   fake_drive drive = make(512);
   wii_drive_part parts[2];
   WII_CHECK(wii_drive_list(read_sector, &drive, 0, parts, 2) == -1);
   WII_CHECK(wii_drive_list(read_sector, &drive, 8192, parts, 2) == -1);
   WII_CHECK(wii_drive_list(read_sector, &drive, 1000, parts, 2) == -1);
   WII_CHECK_U32(drive.reads, 0);
   free(drive.data);
}
