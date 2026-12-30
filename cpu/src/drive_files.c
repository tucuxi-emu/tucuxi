/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/drive_files.h"

#include <stdlib.h>
#include <string.h>

#include "../third_party/fatfs/ff.h"

#include "../third_party/fatfs/diskio.h"

#define MAX_PARTS 16u

/* FatFs finds a cluster by following the FAT from the file's start: 1,000 reads
 * to the end of a 4 GB file on FAT32. Past this offset, make a map once. */
#define MAP_FROM (16u << 20)
#define MAP_ITEMS 64u
#define MAP_ITEMS_MAX (1u << 20)

struct wii_drive_file
{
   FIL file;
   DWORD *map;
   bool map_tried;
};

struct wii_drive_folder
{
   DIR folder;
};

static wii_drive_source s_source;
static uint64_t s_first;
static bool s_attached;
static FATFS s_volume;

/* ---- What FatFs asks for ---- */

DSTATUS
disk_initialize(BYTE drive)
{
   return disk_status(drive);
}

DSTATUS
disk_status(BYTE drive)
{
   return drive == 0 && s_attached ? 0 : STA_NOINIT;
}

DRESULT
disk_read(BYTE drive, BYTE *data, LBA_t sector, UINT count)
{
   if (disk_status(drive) != 0) {
      return RES_NOTRDY;
   }
   return s_source.read(s_source.context, s_first + sector, count, data) ? RES_OK : RES_ERROR;
}

DRESULT
disk_ioctl(BYTE drive, BYTE command, void *data)
{
   if (disk_status(drive) != 0) {
      return RES_NOTRDY;
   }
   if (command != GET_SECTOR_SIZE) {
      return RES_PARERR;
   }
   *(WORD *) data = (WORD) s_source.sector_size;
   return RES_OK;
}

/* ---- Mounting ---- */

static bool
read_one(void *context, uint64_t sector, void *data)
{
   const wii_drive_source *source = context;
   return source->read(source->context, sector, 1, data);
}

static bool
can_mount(wii_drive_format format)
{
   return format == WII_DRIVE_FAT || format == WII_DRIVE_FAT32 || format == WII_DRIVE_EXFAT;
}

wii_drive_mounted
wii_drive_mount(const wii_drive_source *source)
{
   wii_drive_mounted mounted = { false, WII_DRIVE_UNKNOWN, 0 };
   wii_drive_part parts[MAX_PARTS];
   wii_drive_unmount();
   s_source = *source;
   const int count =
      wii_drive_list(read_one, &s_source, s_source.sector_size, parts, MAX_PARTS);
   if (count > 0) {
      mounted.format = parts[0].format;
   }
   for (int i = 0; i < count && !mounted.ok; i++) {
      if (!can_mount(parts[i].format)) {
         continue;
      }
      /* FatFs sees the partition as a whole drive. */
      s_first = parts[i].first;
      s_attached = true;
      if (f_mount(&s_volume, "", 1) == FR_OK) {
         mounted = (wii_drive_mounted) { true, parts[i].format, parts[i].first };
      } else {
         wii_drive_unmount();
      }
   }
   return mounted;
}

void
wii_drive_unmount(void)
{
   (void) f_mount(NULL, "", 0);
   s_attached = false;
}

/* ---- Files ---- */

static void
describe(const FILINFO *info, wii_drive_entry *entry)
{
   strncpy(entry->name, info->fname, sizeof(entry->name) - 1u);
   entry->name[sizeof(entry->name) - 1u] = '\0';
   entry->is_folder = (info->fattrib & AM_DIR) != 0;
   entry->size = entry->is_folder ? 0 : info->fsize;
}

bool
wii_drive_stat(const char *path, wii_drive_entry *entry)
{
   FILINFO info;
   while (*path == '/') {
      path++;
   }
   if (*path == '\0') { /* FatFs has no entry for the root. */
      memset(entry, 0, sizeof(*entry));
      entry->is_folder = true;
      return s_attached;
   }
   if (f_stat(path, &info) != FR_OK) {
      return false;
   }
   describe(&info, entry);
   return true;
}

wii_drive_file *
wii_drive_file_open(const char *path)
{
   wii_drive_file *file = calloc(1, sizeof(*file));
   if (file && f_open(&file->file, path, FA_READ) != FR_OK) {
      free(file);
      file = NULL;
   }
   return file;
}

void
wii_drive_file_close(wii_drive_file *file)
{
   if (file) {
      (void) f_close(&file->file);
      free(file->map);
      free(file);
   }
}

uint64_t
wii_drive_file_size(const wii_drive_file *file)
{
   return f_size(&file->file);
}

/* Without a map everything still works, only slower. */
static void
make_map(wii_drive_file *file)
{
   DWORD items = MAP_ITEMS;
   file->map_tried = true;
   for (unsigned i = 0; i < 2u && items <= MAP_ITEMS_MAX; i++) {
      DWORD *map = malloc(items * sizeof(*map));
      if (!map) {
         return;
      }
      map[0] = items;
      file->file.cltbl = map;
      const FRESULT result = f_lseek(&file->file, CREATE_LINKMAP);
      if (result == FR_OK) {
         file->map = map;
         return;
      }
      items = map[0]; /* what it needs */
      file->file.cltbl = NULL;
      free(map);
      if (result != FR_NOT_ENOUGH_CORE) {
         return;
      }
   }
}

int64_t
wii_drive_file_read(wii_drive_file *file, uint64_t offset, void *data, size_t size)
{
   uint8_t *to = data;
   size_t done = 0;
   if (offset >= f_size(&file->file)) {
      return 0;
   }
   if (offset >= MAP_FROM && !file->map_tried) {
      make_map(file);
   }
   if (f_tell(&file->file) != offset && f_lseek(&file->file, offset) != FR_OK) {
      return -1;
   }
   while (done < size) {
      const size_t left = size - done;
      const UINT now = left < (1u << 30) ? (UINT) left : (1u << 30);
      UINT got = 0;
      if (f_read(&file->file, to + done, now, &got) != FR_OK) {
         return -1;
      }
      done += got;
      if (got < now) {
         break;
      }
   }
   return (int64_t) done;
}

/* ---- Folders ---- */

wii_drive_folder *
wii_drive_folder_open(const char *path)
{
   wii_drive_folder *folder = calloc(1, sizeof(*folder));
   if (folder && f_opendir(&folder->folder, path) != FR_OK) {
      free(folder);
      folder = NULL;
   }
   return folder;
}

bool
wii_drive_folder_next(wii_drive_folder *folder, wii_drive_entry *entry)
{
   FILINFO info;
   if (f_readdir(&folder->folder, &info) != FR_OK || info.fname[0] == '\0') {
      return false;
   }
   describe(&info, entry);
   return true;
}

void
wii_drive_folder_close(wii_drive_folder *folder)
{
   if (folder) {
      (void) f_closedir(&folder->folder);
      free(folder);
   }
}
