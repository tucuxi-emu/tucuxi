/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file drive.h
 * @brief The partitions of a drive, and what each is formatted as.
 *
 * For USB drives, which the Wii U hands over as raw sectors: find where the
 * games are, or say why they cannot be read. A drive may have an MBR, a GPT, or
 * one file system and no table at all.
 *
 * Nothing on a drive is trusted: every size and count is checked, and only
 * reads are made.
 *
 * Formats: the UEFI specification (GPT and the MBR's layout), Microsoft's FAT
 * and exFAT specifications, and docs/disc-images.md (WBFS).
 *
 * @ingroup wii_disc
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Largest sector handled. */
#define WII_DRIVE_SECTOR_MAX 4096u

/** @brief What a partition is formatted as. */
typedef enum wii_drive_format
{
   WII_DRIVE_UNKNOWN = 0, /**< Among others, what the Wii U formats itself. */
   WII_DRIVE_FAT,         /**< FAT12 or FAT16. */
   WII_DRIVE_FAT32,
   WII_DRIVE_EXFAT,
   WII_DRIVE_NTFS,
   WII_DRIVE_WBFS         /**< Discs directly on the drive, with no files. */
} wii_drive_format;

/** @brief One partition. */
typedef struct wii_drive_part
{
   uint64_t first;   /**< Sector it starts at. */
   uint64_t sectors; /**< 0: not known, as there is no table. */
   wii_drive_format format;
} wii_drive_part;

/** @brief Read one sector. @return false on an error. */
typedef bool (*wii_drive_read)(void *context, uint64_t sector, void *data);

/** @brief The format's name, such as "FAT32". */
const char *
wii_drive_format_name(wii_drive_format format);

/**
 * @brief List a drive's partitions, in the order of its table.
 *
 * @param sector_size 512 to ::WII_DRIVE_SECTOR_MAX, a power of two.
 * @return How many there are in `parts`; 0 if none was found, or -1 if the
 *         first sector cannot be read.
 */
int
wii_drive_list(wii_drive_read read,
               void *context,
               uint32_t sector_size,
               wii_drive_part *parts,
               unsigned max);

#ifdef __cplusplus
}
#endif
