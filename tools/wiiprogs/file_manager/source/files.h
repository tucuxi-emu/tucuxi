/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file files.h
 * @brief File operations of the file manager, in portable C and POSIX, so
 *        that the host tests run the code the Wii runs.
 *
 * Every function returns 0 or an errno value. Nothing here overwrites: an
 * operation whose target exists returns EEXIST and changes nothing.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** @brief Longest path handled, with its terminator. */
#define FM_PATH_MAX 1024u

typedef struct fm_entry
{
   char *name;
   bool folder;
} fm_entry;

typedef struct fm_list
{
   fm_entry *entries;
   size_t count;
} fm_list;

/** @brief What a long operation has done, and whom to tell. */
typedef struct fm_work
{
   unsigned files;
   unsigned folders;
   uint64_t bytes;
   /** Called for each entry and each block copied; false stops. May be NULL. */
   bool (*step)(void *ctx, const struct fm_work *work, const char *path);
   void *ctx;
} fm_work;

/** @brief Read a folder: folders first, then by name whatever the case.
 *         Free it with @ref fm_list_free. */
int
fm_list_read(fm_list *list, const char *path);

void
fm_list_free(fm_list *list);

/** @brief Write "folder/name" to @p out. ENAMETOOLONG if it does not fit. */
int
fm_join(char out[FM_PATH_MAX], const char *folder, const char *name);

/** @brief True if @p path is @p folder or lies in it (FAT ignores case). */
bool
fm_path_within(const char *path, const char *folder);

/** @brief Count a file, or a folder and all it holds. */
int
fm_measure(const char *path, fm_work *work);

/** @brief Copy a file or a folder. If it fails or is stopped (ECANCELED),
 *         what it had copied is deleted again. */
int
fm_copy(const char *from, const char *to, fm_work *work);

/** @brief Move or rename a file or a folder on the same card. */
int
fm_move(const char *from, const char *to);

/** @brief Delete a file, or a folder and all it holds. @p folder says which of
 *         them it is, as its @ref fm_entry does. */
int
fm_delete(const char *path, bool folder, fm_work *work);

int
fm_make_folder(const char *path);
