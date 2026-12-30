/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file wad.h
 * @brief Install a channel from a WAD into the NAND.
 *
 * A WAD packs one title: certificates, a ticket, a TMD and its encrypted
 * contents. Installing does what the Wii's ES module does: the ticket's title
 * key is decrypted with a key of the console, the contents with the title key,
 * and each must have the SHA-1 that the TMD gives. It is one change to the
 * NAND: all of the title, or nothing (ADR 0020).
 *
 * The console's key is never part of the project. The caller gives it, from
 * the console itself or from the user's own dump of it.
 *
 * Signatures are not checked: a WAD does not prove where it came from.
 *
 * Formats: WiiBrew "WAD files", "Ticket", "Title metadata" and
 * "/shared1/content.map"; WiiUBrew "Hardware/OTP".
 *
 * @defgroup wii_wad Installing channels
 * @{
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "wii/nand.h"
#include "wii/title.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Bytes of a Wii U's OTP, where its keys are. */
#define WII_OTP_SIZE 0x400u

/** @brief What came of it. */
typedef enum wii_wad_result
{
   WII_WAD_OK = 0,
   WII_WAD_NOT_A_WAD,   /**< Or cut short, or its lists make no sense. */
   WII_WAD_NOT_CHANNEL, /**< A system title or a disc's: not for the menu. */
   WII_WAD_NO_KEY,      /**< The OTP has no keys. */
   WII_WAD_MISMATCH,    /**< A content has another hash: damaged, or a wrong key. */
   WII_WAD_NO_SPACE,    /**< The NAND is full. */
   WII_WAD_READ_ERROR,  /**< The WAD could not be read. */
   WII_WAD_WRITE_ERROR, /**< The NAND could not be written, as with a full card. */
   WII_WAD_NAND_ERROR,  /**< For callers: the NAND could not be opened. */
   WII_WAD_NO_MEMORY,
   WII_WAD_STOPPED      /**< The caller stopped it. */
} wii_wad_result;

/** @brief Say it in words, for "<name>: <text>". */
const char *
wii_wad_result_text(wii_wad_result result);

/** @brief Read exactly @p size bytes at @p offset of the WAD. */
typedef bool (*wii_wad_read_fn)(void *context, uint32_t offset, void *data, uint32_t size);

/** @brief Called now and then. @return false to stop. */
typedef bool (*wii_wad_progress_fn)(void *context, uint32_t done, uint32_t total);

/** @brief An open WAD. */
typedef struct wii_wad
{
   wii_wad_read_fn read;
   void *context;
   uint64_t title;
   uint16_t version;
   uint16_t count;     /**< Contents. */
   uint32_t data;      /**< Where the contents start. */
   uint32_t bytes;     /**< Of all contents, decrypted. */
   uint8_t *ticket;
   uint32_t ticket_size;
   uint8_t *tmd;
   uint32_t tmd_size;
} wii_wad;

/**
 * @brief Read what a WAD holds. Nothing in it needs a key yet.
 *
 * @param size  Of the file.
 */
wii_wad_result
wii_wad_open(wii_wad *wad, wii_wad_read_fn read, void *context, uint32_t size);

/** @brief Free what wii_wad_open() read; also after a failure. */
void
wii_wad_close(wii_wad *wad);

/**
 * @brief Find which of a Wii U's keys a WAD was made for.
 *
 * A ticket has a number for it: the normal key, the Korean one or Wii mode's.
 * WADs that were packed again have anything in its place. So a content is
 * decrypted, and the key that gives the right hash is the one.
 *
 * @param key  Receives it. Wipe it afterwards (wii_wipe()).
 * @return ::WII_WAD_MISMATCH if none does, ::WII_WAD_NO_KEY if all are blank.
 */
wii_wad_result
wii_wad_find_key(const wii_wad *wad, const uint8_t otp[WII_OTP_SIZE], uint8_t key[16]);

/**
 * @brief Decrypt the start of a channel's content 0, where its names are.
 *
 * @param head  Receives ::WII_TITLE_BANNER_HEAD bytes (wii_title_banner_name()).
 *              They are not checked: with a wrong key they are noise.
 */
wii_wad_result
wii_wad_read_head(const wii_wad *wad, const uint8_t key[16], uint8_t *head);

/**
 * @brief Decrypt and check the whole content 0, for its picture.
 *
 * @param[out] size  Its size.
 * @return To be freed; NULL if there is none, it is wrong, or no memory.
 */
uint8_t *
wii_wad_read_banner(const wii_wad *wad, const uint8_t key[16], size_t *size);

/** @brief The version of an installed title. @return false if there is none. */
bool
wii_wad_installed_version(wii_nand *nand, uint64_t title, uint16_t *version);

/**
 * @brief Install the title. Its saves stay when it is there already.
 *
 * @param wad       An open WAD.
 * @param key       The console's key (wii_wad_find_key()).
 * @param nand      The NAND, in a file (wii_nand_begin()).
 * @param progress  Bytes done, of the total; may be NULL.
 * @param context   Passed to @p progress.
 *
 * @return ::WII_WAD_OK, or why the NAND is as it was before.
 */
wii_wad_result
wii_wad_install(const wii_wad *wad, const uint8_t key[16], wii_nand *nand,
                wii_wad_progress_fn progress, void *context);

#ifdef __cplusplus
}
#endif

/** @} */
