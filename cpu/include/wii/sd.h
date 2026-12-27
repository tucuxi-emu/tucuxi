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

#include "wii/sd_rules.h"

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
   /** Changes the rules do not allow; the folder keeps what it had. */
   uint32_t rejected;
   /** Removals held back because something was rejected (see wii_sd_sync()). */
   uint32_t kept;
} wii_sd_sync_stats;

/** @brief What happened to one path during wii_sd_sync(). */
typedef enum wii_sd_change
{
   WII_SD_WROTE,        /**< A new or changed file was written. */
   WII_SD_MADE_DIR,     /**< A folder was made. */
   WII_SD_REMOVED,      /**< A file or folder was removed. */
   WII_SD_REJECTED,     /**< A new or changed file or folder was not allowed. */
   WII_SD_REJECTED_REMOVAL, /**< A removal was not allowed. */
   WII_SD_KEPT,         /**< An allowed removal was held back. */
   WII_SD_FAILED        /**< The host refused the change. */
} wii_sd_change;

/** @brief Called for each change of a sync; @p path is from the card's root. */
typedef void (*wii_sd_change_fn)(void *ctx, wii_sd_change change, const char *path);

/** @brief A short name for a change, for logs. */
const char *
wii_sd_change_name(wii_sd_change change);

/**
 * @brief Build a card from @p root, creating the folder if it is missing.
 *
 * @param root Host folder, or NULL for an empty card that is never synced.
 * @return The card, or NULL if the folder cannot be read or does not fit.
 */
wii_sd *
wii_sd_open(const char *root);

/**
 * @brief As wii_sd_open(), with only what @p rules let the program see.
 *
 * The guest can still write anywhere: until it stops it reads back what it
 * wrote, and wii_sd_sync() then leaves out what the rules do not allow.
 *
 * @param rules Copied; NULL allows everything.
 */
wii_sd *
wii_sd_open_rules(const char *root, const wii_sd_rules *rules);

/** @brief Have wii_sd_sync() report each change to @p fn; NULL for none. */
void
wii_sd_set_change_fn(wii_sd *sd, wii_sd_change_fn fn, void *ctx);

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
 * A program is not told that a write was rejected, so it may remove the only
 * other copy, as when it moves a file. If a write was rejected, no file is
 * removed: a deleted file can come back, but none is lost.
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
