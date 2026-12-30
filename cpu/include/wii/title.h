/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file title.h
 * @brief WiiWare and other channels installed in the guest's NAND.
 *
 * The Wii Menu lists the titles under `/title/00010001`, names each from the
 * banner in its first content, and starts the content its TMD marks as the
 * boot one. These helpers do the same (wii/nand.h), so a menu can show the titles
 * and hand the chosen one to the VM host by its path.
 *
 * Layouts: WiiBrew "Title metadata" and "Opening.bnr".
 *
 * @defgroup wii_title Installed titles
 * @{
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "wii/nand.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Size of a title's name, with the NUL: two lines of 21 characters. */
#define WII_TITLE_NAME 136u
/** @brief Size of a title's code: four characters, or eight hex digits. */
#define WII_TITLE_CODE 9u

/** @brief One title in the NAND. */
typedef struct wii_title
{
   uint64_t id;
   /** Four characters such as `WABE`, or the low half of the ID in hex. */
   char code[WII_TITLE_CODE];
   /** UTF-8, the English name or the first there is; else @ref code. */
   char name[WII_TITLE_NAME];
   /** The program to start, below the NAND's root:
    *  `/title/<hi>/<lo>/content/<id>.app`. */
   char program[64];
} wii_title;

/** @brief Before a path in the NAND, where a host's path could be meant. */
#define WII_TITLE_NAND_PREFIX "nand:"

/**
 * @brief The title a program belongs to, from where it is installed.
 *
 * @param path Path holding `/title/<hi>/<lo>/content/`, as wii_title::program.
 * @return false if the path is not an installed content; @p id is unchanged.
 */
bool
wii_title_from_path(const char *path, uint64_t *id);

/** @brief Write a title's code (wii_title::code). */
void
wii_title_code(uint64_t id, char code[WII_TITLE_CODE]);

/**
 * @brief List the downloaded titles (`/title/00010001`), sorted by name.
 *
 * A title without a readable TMD or without its boot content is left out.
 *
 * @param nand   The NAND.
 * @param titles Receives up to @p max titles.
 * @return Titles found (at most @p max).
 */
unsigned
wii_title_scan(wii_nand *nand, wii_title *titles, unsigned max);

#ifdef __cplusplus
}
#endif

/** @} */
