/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file disc_scan.h
 * @brief Find the disc images in a folder, for a menu.
 *
 * Images are in the folder itself, or each in a folder of its own, as tools
 * for the Wii write them (`Game [ABCD01]/ABCD01.wbfs`). No key is needed for
 * what is read here.
 *
 * @ingroup wii_disc
 */

#pragma once

#include <stdint.h>

#include "wii/disc.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Longest path of an image below the folder, and longest name. */
#define WII_DISC_FILE_PATH 240u
#define WII_DISC_FILE_NAME 136u

/** @brief One image. */
typedef struct wii_disc_file
{
   char path[WII_DISC_FILE_PATH]; /**< Below the folder. */
   /** From the file's or its folder's name, without the game's ID; else the
    *  name on the disc. */
   char name[WII_DISC_FILE_NAME];
   wii_disc_result result;        /**< ::WII_DISC_OK, or why it cannot start. */
   wii_disc_info info;            /**< Valid when it can be started. */
   uint64_t bytes;                /**< Size of its files. */
} wii_disc_file;

/**
 * @brief List the images in @p folder, sorted by name.
 *
 * A file that is named like an image but is none is listed too.
 *
 * @return How many were found (at most @p max).
 */
unsigned
wii_disc_scan(const char *folder, wii_disc_file *files, unsigned max);

/** @brief A region's name: "America"; "" for an unknown one. */
const char *
wii_disc_region_name(uint32_t region);

#ifdef __cplusplus
}
#endif
