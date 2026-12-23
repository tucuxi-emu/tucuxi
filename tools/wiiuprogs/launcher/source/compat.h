/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file compat.h
 * @brief How well each app runs, from the compatibility site's JSON list.
 *
 * https://compat.tucuxi-emu.app/api.html describes the format. The list is a
 * file from the network, so nothing in it is trusted: a text that is not
 * valid is refused as a whole, long strings are cut, and what is not known is
 * skipped. This file has no Wii U call; compat_loader.h gets the list.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** @brief The version of the format this reads (`schema`). */
#define COMPAT_SCHEMA 1
/** @brief Most entries kept; the rest are left out. */
#define COMPAT_MAX_ENTRIES 512u
/** @brief Largest list that is read, in bytes. */
#define COMPAT_MAX_FILE (512u * 1024u)

/** @brief The site's four ratings. */
typedef enum compat_status
{
   COMPAT_UNTESTED = 0,
   COMPAT_BROKEN,
   COMPAT_BOOTS,
   COMPAT_RUNS
} compat_status;

/** @brief One app's result. Texts are UTF-8 and empty when not known. */
typedef struct compat_entry
{
   compat_status status;
   char name[96];
   char slug[64];   /**< Its Open Shop Channel folder, as under sd:/apps. */
   char speed[24];  /**< Such as "96%". */
   char build[32];  /**< The Tucuxi version it was tested with. */
   char notes[512];
} compat_entry;

/** @brief The list. */
typedef struct compat_list
{
   uint32_t count;
   compat_entry entries[COMPAT_MAX_ENTRIES];
} compat_list;

/**
 * @brief Read a list.
 *
 * @param[out] list Receives the entries; empty if the text is refused.
 * @param text      The JSON text; need not end in NUL.
 * @param size      Its length.
 *
 * @return false if it is not valid JSON, not COMPAT_SCHEMA, or has no
 *         `entries`.
 */
bool
compat_parse(compat_list *list, const char *text, size_t size);

/**
 * @brief Find an app's result.
 *
 * The folder is compared with `slug` first. Entries without a slug are found
 * by name, without case, spaces, signs, anything in brackets, or a "GX" at
 * the end: "WiiDoom (fork)" is WiiDoom.
 *
 * @param list   The list.
 * @param folder The app's folder under sd:/apps.
 * @param name   Its name in meta.xml.
 *
 * @return The entry, or NULL.
 */
const compat_entry *
compat_find(const compat_list *list, const char *folder, const char *name);

/** @brief The rating as a word: "Runs". */
const char *
compat_status_name(compat_status status);
