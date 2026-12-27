/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file sd_rules.h
 * @brief What one program may see and change on the Wii's SD card (ADR 0019).
 *
 * The rules come from a small YAML file, at most three levels deep:
 *
 * ```yaml
 * neverball:            # the program's folder in sd:/apps, or Default
 *   fonts: ReadOnly     # a folder of the card
 *   apps:
 *     Root: None        # its loose files, and the folders not named here
 *     supertux: ReadOnly
 * ```
 *
 * `Root` directly under the program stands for the card itself. The most
 * exact rule counts. Letter case does not matter. This module only handles
 * text and paths; wii/sd.h applies the rules.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "wii/config.h"

/** @brief Most rules one program can have. */
#define WII_SD_RULES_MAX 64u
/** @brief Room for one rule's path. */
#define WII_SD_RULE_PATH 128u

/** @brief Access to a file or folder; READ and WRITE are bits. */
typedef enum wii_sd_access
{
   WII_SD_NONE = 0,       /**< `None`: hidden, and never changed. */
   WII_SD_READ = 1,       /**< `ReadOnly` */
   WII_SD_WRITE = 2,      /**< `WriteOnly`: new files only; what is there is hidden. */
   WII_SD_READ_WRITE = 3  /**< `ReadWrite` */
} wii_sd_access;

/** @brief One folder's rule. */
typedef struct wii_sd_rule
{
   char path[WII_SD_RULE_PATH];  /**< From the card's root; "" is the root. */
   wii_sd_access access;
} wii_sd_rule;

/** @brief One program's rules. */
typedef struct wii_sd_rules
{
   wii_sd_rule rule[WII_SD_RULES_MAX];
   unsigned count;
} wii_sd_rules;

/**
 * @brief The rules of a program that no file mentions: its own folder and
 *        everything outside `apps` can be read and written, other programs'
 *        folders are hidden.
 *
 * @param[out] rules Rules to fill in.
 * @param app        The program's folder in `apps`.
 */
void
wii_sd_rules_defaults(wii_sd_rules *rules, const char *app);

/**
 * @brief Read the rules of @p app from a file's text: the defaults, changed by
 *        the `Default` entry and then by the program's own.
 *
 * @param[out] rules    Receives the rules.
 * @param app           The program's folder in `apps`.
 * @param text          The file's contents; need not end in NUL.
 * @param size          Its length in bytes.
 * @param[out] warnings Receives the mistakes, whichever program they are
 *                      about; may be NULL. A line with one is left out.
 */
void
wii_sd_rules_parse(wii_sd_rules *rules, const char *app, const char *text, size_t size,
                   wii_config_warnings *warnings);

/** @brief Access to @p path, '/'-separated from the card's root. */
wii_sd_access
wii_sd_rules_access(const wii_sd_rules *rules, const char *path);

/**
 * @brief true if the folder @p path is on the program's card: it can be read,
 *        or a rule that allows something names it or a folder inside it.
 */
bool
wii_sd_rules_shows_dir(const wii_sd_rules *rules, const char *path);

/**
 * @brief The program's folder from its guest path.
 *
 * @param path     `sd:/apps/<folder>/<file>`.
 * @param[out] app Receives the folder's name.
 * @param size     Size of @p app.
 *
 * @return false for any other path; such a program has no rules.
 */
bool
wii_sd_rules_app(const char *path, char *app, size_t size);

/** @brief The file written when there is none, with comments for the user. */
const char *
wii_sd_rules_default_file(void);
