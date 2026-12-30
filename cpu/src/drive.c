/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/drive.h"

#include <string.h>

#define MBR_ENTRIES 446u
#define MBR_ENTRY_SIZE 16u
#define MBR_ENTRY_COUNT 4u
#define MBR_SIGNATURE 510u

#define TYPE_EXTENDED 0x05u
#define TYPE_EXTENDED_LBA 0x0Fu
#define TYPE_EXTENDED_LINUX 0x85u
#define TYPE_GPT 0xEEu

#define GPT_ENTRY_MIN 128u
#define GPT_ENTRIES_MAX 128u

/* A chain of logical partitions may be a loop. */
#define LOGICAL_MAX 32u

typedef struct listing
{
   wii_drive_read read;
   void *context;
   uint32_t sector_size;
   wii_drive_part *parts;
   unsigned max;
   unsigned count;
} listing;

/* What is on a disk is little endian. */
static uint32_t
le32(const uint8_t *p)
{
   return (uint32_t) p[3] << 24 | (uint32_t) p[2] << 16 | (uint32_t) p[1] << 8 | p[0];
}

static uint64_t
le64(const uint8_t *p)
{
   return (uint64_t) le32(p + 4) << 32 | le32(p);
}

const char *
wii_drive_format_name(wii_drive_format format)
{
   switch (format) {
   case WII_DRIVE_FAT:
      return "FAT16";
   case WII_DRIVE_FAT32:
      return "FAT32";
   case WII_DRIVE_EXFAT:
      return "exFAT";
   case WII_DRIVE_NTFS:
      return "NTFS";
   case WII_DRIVE_WBFS:
      return "WBFS";
   case WII_DRIVE_UNKNOWN:
      break;
   }
   return "unknown";
}

static bool
has_signature(const uint8_t *sector)
{
   return sector[MBR_SIGNATURE] == 0x55u && sector[MBR_SIGNATURE + 1u] == 0xAAu;
}

static wii_drive_format
format_of(const uint8_t *sector)
{
   if (memcmp(sector, "WBFS", 4) == 0) {
      return WII_DRIVE_WBFS;
   }
   if (!has_signature(sector)) {
      return WII_DRIVE_UNKNOWN;
   }
   if (memcmp(sector + 3, "EXFAT   ", 8) == 0) {
      return WII_DRIVE_EXFAT;
   }
   if (memcmp(sector + 3, "NTFS    ", 8) == 0) {
      return WII_DRIVE_NTFS;
   }
   if (memcmp(sector + 82, "FAT32   ", 8) == 0) {
      return WII_DRIVE_FAT32;
   }
   if (memcmp(sector + 54, "FAT1", 4) == 0) {
      return WII_DRIVE_FAT;
   }
   return WII_DRIVE_UNKNOWN;
}

static void
add(listing *list, uint64_t first, uint64_t sectors)
{
   uint8_t sector[WII_DRIVE_SECTOR_MAX];
   if (first == 0 || sectors == 0 || list->count == list->max) {
      return;
   }
   wii_drive_part *part = &list->parts[list->count++];
   part->first = first;
   part->sectors = sectors;
   part->format =
      list->read(list->context, first, sector) ? format_of(sector) : WII_DRIVE_UNKNOWN;
}

static void
list_gpt(listing *list)
{
   uint8_t sector[WII_DRIVE_SECTOR_MAX];
   if (!list->read(list->context, 1, sector) || memcmp(sector, "EFI PART", 8) != 0) {
      return;
   }
   const uint64_t table = le64(sector + 72);
   uint32_t count = le32(sector + 80);
   const uint32_t size = le32(sector + 84);
   if (size < GPT_ENTRY_MIN || size > list->sector_size || (size & (size - 1u)) != 0) {
      return;
   }
   count = count < GPT_ENTRIES_MAX ? count : GPT_ENTRIES_MAX;
   const uint32_t per_sector = list->sector_size / size;
   for (uint32_t i = 0; i < count; i++) {
      static const uint8_t unused[16];
      if (i % per_sector == 0 &&
          !list->read(list->context, table + i / per_sector, sector)) {
         return;
      }
      const uint8_t *entry = sector + i % per_sector * size;
      const uint64_t first = le64(entry + 32);
      const uint64_t last = le64(entry + 40);
      if (memcmp(entry, unused, sizeof(unused)) != 0 && last >= first) {
         add(list, first, last - first + 1u);
      }
   }
}

/* Each logical partition has a table of its own: itself, and the next table.
 * The first is relative to that table, the second to the whole chain. */
static void
list_logical(listing *list, uint32_t chain)
{
   uint8_t sector[WII_DRIVE_SECTOR_MAX];
   uint64_t at = chain;
   for (unsigned i = 0; i < LOGICAL_MAX; i++) {
      if (!list->read(list->context, at, sector) || !has_signature(sector)) {
         return;
      }
      const uint8_t *entry = sector + MBR_ENTRIES;
      add(list, at + le32(entry + 8), le32(entry + 12));
      const uint32_t next = le32(entry + MBR_ENTRY_SIZE + 8);
      if (entry[MBR_ENTRY_SIZE + 4] == 0 || next == 0) {
         return;
      }
      at = (uint64_t) chain + next;
   }
}

int
wii_drive_list(wii_drive_read read,
               void *context,
               uint32_t sector_size,
               wii_drive_part *parts,
               unsigned max)
{
   uint8_t sector[WII_DRIVE_SECTOR_MAX];
   listing list = { read, context, sector_size, parts, max, 0 };
   if (sector_size < 512u || sector_size > WII_DRIVE_SECTOR_MAX ||
       (sector_size & (sector_size - 1u)) != 0 || !read(context, 0, sector)) {
      return -1;
   }
   if (max == 0) {
      return 0;
   }
   /* A file system's first sector has the same signature as a table. */
   const wii_drive_format whole = format_of(sector);
   if (whole != WII_DRIVE_UNKNOWN) {
      parts[0] = (wii_drive_part) { 0, 0, whole };
      return 1;
   }
   if (!has_signature(sector)) {
      return 0;
   }
   for (unsigned i = 0; i < MBR_ENTRY_COUNT; i++) {
      if (sector[MBR_ENTRIES + i * MBR_ENTRY_SIZE + 4u] == TYPE_GPT) {
         list_gpt(&list);
         return (int) list.count;
      }
   }
   for (unsigned i = 0; i < MBR_ENTRY_COUNT; i++) {
      const uint8_t *entry = sector + MBR_ENTRIES + i * MBR_ENTRY_SIZE;
      const uint8_t type = entry[4];
      if (type == TYPE_EXTENDED || type == TYPE_EXTENDED_LBA || type == TYPE_EXTENDED_LINUX) {
         list_logical(&list, le32(entry + 8));
      } else if (type != 0) {
         add(&list, le32(entry + 8), le32(entry + 12));
      }
   }
   return (int) list.count;
}
