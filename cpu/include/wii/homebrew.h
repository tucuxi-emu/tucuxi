/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file homebrew.h
 * @brief Homebrew apps on the guest's SD card, as the Homebrew Channel sees them.
 *
 * The Homebrew Channel lists the folders in `sd:/apps` that hold a
 * `boot.dol` (or `boot.elf`), names each from its `meta.xml` when there is
 * one, and starts it with `argv[0]` = `sd:/apps/<folder>/boot.dol` followed
 * by the `<arguments>` from `meta.xml`. These helpers do the same against
 * the host folder that backs the guest's card (wii/sd.h), so a launcher
 * only has to show the list and load the chosen program
 * (wii_image_set_argv() in wii/dol.h passes the arguments).
 *
 * @defgroup wii_homebrew Homebrew apps
 * @{
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Longest folder name, display name or argument kept. */
#define WII_HOMEBREW_TEXT 128u
/** @brief Most `meta.xml` arguments kept. */
#define WII_HOMEBREW_MAX_ARGS 8u

/** @brief What `meta.xml` says about an app. Missing fields are empty. */
typedef struct wii_homebrew_meta
{
   char name[WII_HOMEBREW_TEXT];
   char coder[WII_HOMEBREW_TEXT];
   char version[WII_HOMEBREW_TEXT];
   char short_description[WII_HOMEBREW_TEXT];
   /** `<arguments><arg>...</arg></arguments>`, in order. */
   char args[WII_HOMEBREW_MAX_ARGS][WII_HOMEBREW_TEXT];
   unsigned arg_count;
} wii_homebrew_meta;

/** @brief One app in `sd:/apps`. */
typedef struct wii_homebrew_app
{
   /** Folder name under `apps`. */
   char folder[WII_HOMEBREW_TEXT];
   /** `boot.dol` or `boot.elf`. */
   char program[16];
   /** From `meta.xml`; `name` falls back to the folder name. */
   wii_homebrew_meta meta;
} wii_homebrew_app;

/**
 * @brief Read the fields the Homebrew Channel uses from a `meta.xml`.
 *
 * A tolerant reader, not an XML parser: it finds the first `<name>`,
 * `<coder>` (or `<author>`), `<version>`, `<short_description>` and the
 * `<arg>` entries inside `<arguments>`, trims surrounding white space and
 * decodes the five predefined entities. Text too long for a field is cut.
 *
 * @return false if the text has no `<app` element.
 */
bool
wii_homebrew_parse_meta(const char *xml, size_t size, wii_homebrew_meta *meta);

/**
 * @brief List the apps in `<card_root>/apps`.
 *
 * An app is a folder holding `boot.dol` (preferred) or `boot.elf`. The list
 * is sorted by display name, case ignored.
 *
 * @param card_root Host folder backing the guest's SD card.
 * @param apps      Receives up to @p max apps.
 * @param max       Capacity of @p apps.
 *
 * @return Apps found (at most @p max); 0 when there is no `apps` folder.
 */
unsigned
wii_homebrew_scan(const char *card_root, wii_homebrew_app *apps, unsigned max);

/**
 * @brief Build an app's command line as the Homebrew Channel passes it.
 *
 * @param app   The app.
 * @param path  Receives `sd:/apps/<folder>/<program>`, argv[0].
 * @param size  Size of @p path.
 * @param args  Receives pointers to argv[0] and the `meta.xml` arguments;
 *              room for 1 + WII_HOMEBREW_MAX_ARGS.
 *
 * @return Number of arguments in @p args.
 */
unsigned
wii_homebrew_argv(const wii_homebrew_app *app, char *path, size_t size, const char **args);

#ifdef __cplusplus
}
#endif

/** @} */
