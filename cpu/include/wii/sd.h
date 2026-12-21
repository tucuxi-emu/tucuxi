/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file sd.h
 * @brief The Wii's front SD card, built from a host folder.
 *
 * Homebrew expects a FAT32 card holding `apps/`, its own data folder and so
 * on. The card is presented as an SDHC card with one FAT32 partition whose
 * files are those of a host folder (`sd:/wiiu/vm/sd/` on the Wii U), like
 * Dolphin's SD folder sync:
 *
 * - wii_sd_open() walks the folder and lays it out as FAT32. File data is
 *   not copied: a data sector is read from its host file when the guest
 *   asks for it, so opening costs a directory walk, not the folder's size.
 * - Guest writes go to an in-memory overlay; the host folder is not touched
 *   while the guest runs.
 * - wii_sd_sync() reads the card's FAT back and brings the folder in line:
 *   new and changed files are written, new directories made, and what the
 *   guest deleted or renamed away is removed. Files the guest left alone are
 *   not rewritten.
 *
 * A card with no folder starts empty and is never synced. The card is 8 GiB
 * unless the folder needs more (32 KiB clusters, so file data takes at most
 * 32 GiB). Sector numbers are 512-byte blocks from the start of the card.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** @brief Bytes in an SD block. */
#define WII_SD_SECTOR 512u

/** @brief First sector of the FAT32 partition (4 MiB, as SD formatters align). */
#define WII_SD_PARTITION_START 8192u

typedef struct wii_sd wii_sd;

/** @brief What wii_sd_sync() changed in the host folder. */
typedef struct wii_sd_sync_stats
{
   /** Files written because they are new or their contents changed. */
   uint32_t files_written;
   /** Directories created. */
   uint32_t dirs_created;
   /** Files and directories removed. */
   uint32_t removed;
   /** Host operations that failed; the folder may be partly synced. */
   uint32_t failures;
} wii_sd_sync_stats;

/**
 * @brief Build a card from @p root, creating the folder if it is missing.
 *
 * @param root Host folder, or NULL for an empty card that is never synced.
 * @return The card, or NULL if the folder cannot be read or does not fit.
 */
wii_sd *
wii_sd_open(const char *root);

/** @brief Free the card without syncing it. NULL is ignored. */
void
wii_sd_close(wii_sd *sd);

/** @brief Number of 512-byte sectors on the card. */
uint32_t
wii_sd_sectors(const wii_sd *sd);

/**
 * @brief Read @p count sectors starting at @p sector into @p data.
 * @return false if the range is past the end of the card.
 */
bool
wii_sd_read(wii_sd *sd, uint32_t sector, uint32_t count, void *data);

/**
 * @brief Write @p count sectors starting at @p sector.
 * @return false if the range is past the end of the card or memory ran out.
 */
bool
wii_sd_write(wii_sd *sd, uint32_t sector, uint32_t count, const void *data);

/** @brief true once the guest has written anything. */
bool
wii_sd_dirty(const wii_sd *sd);

/**
 * @brief Bring the host folder in line with the card (see the file comment).
 *
 * Call it once, when the guest has stopped. The card is not rebuilt
 * afterwards, so writes after a sync are synced again from the same base.
 *
 * @param[out] stats What changed; may be NULL.
 * @return true if every host operation succeeded (also when there was
 *         nothing to do).
 */
bool
wii_sd_sync(wii_sd *sd, wii_sd_sync_stats *stats);

/**
 * @brief First sector of a file the card was built with, for tests and
 * diagnostics.
 *
 * @param path Path relative to the folder, '/'-separated (`apps/x/boot.dol`).
 * @return The sector, or 0 if the path is not a non-empty file of the card.
 */
uint32_t
wii_sd_file_sector(const wii_sd *sd, const char *path);
