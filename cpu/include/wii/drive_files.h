/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file drive_files.h
 * @brief Files on a FAT32 or exFAT drive, for reading only.
 *
 * For drives the host hands over as raw sectors (wii/drive.h). FatFs does the
 * work, built without its functions that write.
 *
 * One drive at a time, and one thread at a time: the caller locks.
 *
 * @ingroup wii_disc
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "wii/drive.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Room for a name in UTF-8, with its end. */
#define WII_DRIVE_NAME_MAX 768u

/** @brief Where the sectors come from. */
typedef struct wii_drive_source
{
   /** Read `count` sectors to any address. @return false on an error. */
   bool (*read)(void *context, uint64_t sector, uint32_t count, void *data);
   void *context;
   uint32_t sector_size;
} wii_drive_source;

/** @brief What came of mounting. */
typedef struct wii_drive_mounted
{
   bool ok;
   wii_drive_format format; /**< Of what was mounted, else of the first
                             *   partition; unknown if there is none. */
   uint64_t first;          /**< Sector the partition starts at. */
} wii_drive_mounted;

/** @brief An open file. */
typedef struct wii_drive_file wii_drive_file;
/** @brief A folder being listed. */
typedef struct wii_drive_folder wii_drive_folder;

/** @brief What a path names. */
typedef struct wii_drive_entry
{
   char name[WII_DRIVE_NAME_MAX];
   bool is_folder;
   uint64_t size;
} wii_drive_entry;

/**
 * @brief Mount the first FAT or exFAT partition of a drive.
 *
 * `source` is copied; what its `context` points to must stay until
 * wii_drive_unmount(). A drive that was mounted before is let go.
 */
wii_drive_mounted
wii_drive_mount(const wii_drive_source *source);

/** @brief Let the drive go. Close its files first. */
void
wii_drive_unmount(void);

/** @brief Look a path up: "/games/a.iso", case ignored. */
bool
wii_drive_stat(const char *path, wii_drive_entry *entry);

/** @brief Open a file, or NULL. */
wii_drive_file *
wii_drive_file_open(const char *path);

/** @brief Close it. */
void
wii_drive_file_close(wii_drive_file *file);

/** @brief Its size. */
uint64_t
wii_drive_file_size(const wii_drive_file *file);

/** @brief Read at `offset`. @return bytes read, fewer at the end of the file;
 *         -1 on an error. */
int64_t
wii_drive_file_read(wii_drive_file *file, uint64_t offset, void *data, size_t size);

/** @brief Start listing a folder, or NULL. */
wii_drive_folder *
wii_drive_folder_open(const char *path);

/** @brief The next entry. @return false at the end or on an error. */
bool
wii_drive_folder_next(wii_drive_folder *folder, wii_drive_entry *entry);

/** @brief Stop listing. */
void
wii_drive_folder_close(wii_drive_folder *folder);

#ifdef __cplusplus
}
#endif
