/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file nand_host.h
 * @brief The few host filesystem calls the NAND model needs.
 *
 * C99 stdio covers files, but not directories. These wrappers isolate the
 * POSIX calls (stat, mkdir, rmdir, opendir) so the NAND model stays portable:
 * glibc and macOS provide them on the host, and newlib/wut provide them on
 * the Wii U for `fs:/vol/external01/...` (SD card) paths. Paths are host
 * paths; validating guest paths is the caller's job.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

/** @brief What a host path names. */
typedef enum wii_nand_host_kind
{
   WII_NAND_HOST_MISSING = 0,
   WII_NAND_HOST_FILE,
   WII_NAND_HOST_DIR,
   /** Exists but is neither a regular file nor a directory. */
   WII_NAND_HOST_OTHER
} wii_nand_host_kind;

/**
 * @brief Look up a host path.
 *
 * @param path      Host path.
 * @param[out] size Receives the file size, clamped to UINT32_MAX; may be NULL.
 *
 * @return What the path names.
 */
wii_nand_host_kind
wii_nand_host_stat(const char *path, uint32_t *size);

/** @brief Create one directory level. @return true on success. */
bool
wii_nand_host_mkdir(const char *path);

/** @brief Remove an empty directory. @return true on success. */
bool
wii_nand_host_rmdir(const char *path);

/** @brief Return once what was written to a file is on the disk or card. */
bool
wii_nand_host_sync(FILE *file);

/**
 * @brief Keep other programs that ask for it from having this file as well,
 *        until it is closed. Only one program runs at a time on a Wii U.
 *
 * @return false if another has it.
 */
bool
wii_nand_host_lock(FILE *file);

/** @brief Remove a file. @return true on success. */
bool
wii_nand_host_remove(const char *path);

/** @brief Rename a file or directory. @return true on success. */
bool
wii_nand_host_rename(const char *from, const char *to);

/**
 * @brief Called for each directory entry other than "." and "..".
 *
 * @return false to stop the listing early.
 */
typedef bool (*wii_nand_host_entry_fn)(void *ctx, const char *name);

/**
 * @brief List a directory in host order.
 *
 * @param path Host directory path.
 * @param fn   Called once per entry.
 * @param ctx  Passed to @p fn.
 *
 * @return false if the directory could not be opened.
 */
bool
wii_nand_host_list(const char *path, wii_nand_host_entry_fn fn, void *ctx);

/**
 * @brief As wii_nand_host_entry_fn, with what wii_nand_host_stat() would say.
 *
 * @return false to stop the listing early.
 */
typedef bool (*wii_nand_host_stat_fn)(void *ctx, const char *name, wii_nand_host_kind kind,
                                      uint32_t size);

/**
 * @brief List a directory with each entry's kind and size.
 *
 * On the Wii U a lookup by path takes about 8 ms and the listing already
 * holds the answer, so this is much faster there than a stat of each entry.
 *
 * @return false if the directory could not be opened.
 */
bool
wii_nand_host_list_stat(const char *path, wii_nand_host_stat_fn fn, void *ctx);
