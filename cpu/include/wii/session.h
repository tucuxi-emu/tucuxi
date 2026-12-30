/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file session.h
 * @brief A record of one run of one program, as `key=value` text.
 *
 * Each run of a development build keeps its reports in a folder of its own,
 * named by the session's ID, so that runs do not replace each other's. The
 * record says what ran and how it ended; one that still says `running` is of
 * a program that is open or did not end properly.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Longest session ID, with the NUL. */
#define WII_SESSION_ID 64u
/** @brief Longest program name, with the NUL. */
#define WII_SESSION_NAME 64u

/** @brief A point in local time. */
typedef struct wii_session_time
{
   unsigned year, month, day; /**< Month and day from 1. */
   unsigned hour, minute, second;
} wii_session_time;

/** @brief One run. */
typedef struct wii_session
{
   char id[WII_SESSION_ID];     /**< wii_session_make_id(). */
   char name[WII_SESSION_NAME]; /**< wii_session_program_name(). */
   const char *build;           /**< Which build ran it, e.g. "Tucuxi Dev". */
   const char *commit;          /**< The source it was built from. */
   const char *program;         /**< Path of the program; "" for none. */
   uint32_t size;               /**< Its size in bytes. */
   uint32_t crc32;              /**< Its CRC-32, to tell versions apart. */
   wii_session_time started;    /**< When it was started. */
   const char *halt;            /**< Why it stopped; NULL while it runs. */
   uint32_t seconds;            /**< How long it ran; only once stopped. */
   uint32_t sd_written;         /**< Files written back to the SD folder. */
   uint32_t sd_removed;         /**< Files and folders removed from it. */
   uint32_t sd_failures;        /**< Files that could not be written back. */
} wii_session;

/** @brief CRC-32 as in zip files. */
uint32_t
wii_session_crc32(const uint8_t *bytes, size_t size);

/**
 * @brief The name to know a program by: the folder of a `boot.dol` or
 *        `boot.elf`, the code of an installed title (wii/title.h), otherwise
 *        the file's name without its extension. For `Name [ABCD01]/ABCD01.wbfs`,
 *        as disc images are often kept, the folder's name without the ID.
 *
 * Bytes that would break a line are replaced. "none" if @p path is empty.
 */
void
wii_session_program_name(const char *path, char name[WII_SESSION_NAME]);

/**
 * @brief Set the ID from the name and start time: `20261226-193512-name-3f2a`.
 *
 * IDs sort by time, and are safe as folder names: lower case letters, digits
 * and `-`.
 *
 * @param session Session with its name and start time.
 * @param unique  Any changing number, for two starts in one second.
 */
void
wii_session_make_id(wii_session *session, uint32_t unique);

/**
 * @brief Write the record as text.
 *
 * @return Characters written, without the NUL; 0 if @p size is too small.
 */
size_t
wii_session_format(const wii_session *session, char *text, size_t size);

#ifdef __cplusplus
}
#endif
