/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file config.h
 * @brief The user's settings, as an INI file edited by hand (ADR 0017).
 *
 * @defgroup wii_config Configuration
 * @{
 *
 * `key = value` lines under a `[section]`. `;` and `#` start a comment, also
 * after a value. Letter case, spaces around names, blank lines, CRLF line
 * ends and a UTF-8 byte order mark do not matter. When a key is set twice the
 * last valid value counts.
 *
 * A mistake never stops the loading: the setting keeps its value and a
 * warning says which line it was. docs/configuration.md is the user's guide.
 *
 * This module only handles text; the host finds the file (vm/config.h).
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "wii/pad_map.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Longest line, without its comment and the spaces around it. */
#define WII_CONFIG_LINE_MAX 120u
/** @brief Most warnings kept with their text; the rest are only counted. */
#define WII_CONFIG_WARNINGS_KEPT 8u
/** @brief Room for one warning's text. */
#define WII_CONFIG_WARNING_TEXT 96u
/** @brief Room that always fits what wii_config_format() writes. */
#define WII_CONFIG_FILE_MAX 2048u

/** @brief Every setting. */
typedef struct wii_config
{
   wii_pad_map gamepad;  /**< `[gamepad]` */
} wii_config;

/** @brief One mistake in the file. */
typedef struct wii_config_warning
{
   unsigned line;  /**< From 1, or 0 for the file as a whole. */
   char text[WII_CONFIG_WARNING_TEXT];  /**< Printable ASCII, one line. */
} wii_config_warning;

/** @brief The mistakes in a file. */
typedef struct wii_config_warnings
{
   unsigned count;  /**< All of them, also those not kept. */
   wii_config_warning entry[WII_CONFIG_WARNINGS_KEPT];  /**< The first ones. */
} wii_config_warnings;

/**
 * @brief Set every setting to its default.
 *
 * @param[out] config Settings to fill in.
 */
void
wii_config_defaults(wii_config *config);

/**
 * @brief Read a configuration file's text.
 *
 * @param[out] config   Receives the settings; those the text does not set, or
 *                      sets wrongly, are the defaults.
 * @param text          The file's contents; need not end in NUL.
 * @param size          Its length in bytes.
 * @param[out] warnings Receives the mistakes; may be NULL.
 */
void
wii_config_parse(wii_config *config, const char *text, size_t size,
                 wii_config_warnings *warnings);

/**
 * @brief Write settings as a file with comments, for the user to edit.
 *
 * @param config    Settings to write.
 * @param[out] text Receives the file's text and a terminating NUL.
 * @param size      Size of @p text; ::WII_CONFIG_FILE_MAX is enough.
 *
 * @return Bytes written without the NUL, or 0 if they do not fit.
 */
size_t
wii_config_format(const wii_config *config, char *text, size_t size);

/**
 * @brief Describe settings and mistakes for a report: one line of
 *        `key=value` pairs, then one line per warning.
 *
 * @param config    Settings in use.
 * @param warnings  Mistakes found while reading them; may be NULL.
 * @param[out] text Receives the text and a NUL, cut if it does not fit.
 * @param size      Size of @p text, at least 1.
 */
void
wii_config_summary(const wii_config *config, const wii_config_warnings *warnings,
                   char *text, size_t size);

#ifdef __cplusplus
}
#endif

/** @} */
