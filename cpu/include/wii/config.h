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
#include <stdint.h>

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
#define WII_CONFIG_FILE_MAX 4096u

/** @brief Range and default of `draw_limit`. */
#define WII_CONFIG_DRAW_LIMIT_MIN 512u
#define WII_CONFIG_DRAW_LIMIT_DEFAULT 2048u
#define WII_CONFIG_DRAW_LIMIT_MAX 4096u
/** @brief Room for a title's name in file names (wii_config_title_id()). */
#define WII_CONFIG_TITLE_ID_MAX 264u

/** @brief Lines the overlay can show over a program's picture. */
typedef enum wii_overlay_item
{
   WII_OVERLAY_FPS = 0,   /**< Pictures a second. */
   WII_OVERLAY_SPEED,     /**< Guest time against real time. */
   WII_OVERLAY_DRAWS,     /**< Draws a picture, their limit and what was dropped. */
   WII_OVERLAY_VERTICES,  /**< Vertices a picture and a second. */
   WII_OVERLAY_TIME,      /**< What the processor cores spend their time on. */
   WII_OVERLAY_ITEMS
} wii_overlay_item;

/** @brief Where the overlay is. */
typedef enum wii_overlay_corner
{
   WII_OVERLAY_TOP_LEFT = 0,
   WII_OVERLAY_TOP_RIGHT,
   WII_OVERLAY_BOTTOM_LEFT,
   WII_OVERLAY_BOTTOM_RIGHT,
   WII_OVERLAY_CORNERS
} wii_overlay_corner;

/** @brief Which screens show it. */
typedef enum wii_overlay_screens
{
   WII_OVERLAY_BOTH = 0,
   WII_OVERLAY_TV,
   WII_OVERLAY_GAMEPAD,
   WII_OVERLAY_SCREENS
} wii_overlay_screens;

/** @brief `[overlay]`: numbers over the picture. */
typedef struct wii_overlay_config
{
   bool item[WII_OVERLAY_ITEMS];
   wii_overlay_corner corner;
   wii_overlay_screens screens;
} wii_overlay_config;

/** @brief Every setting. */
typedef struct wii_config
{
   uint32_t draw_limit;  /**< `[graphics]`: draws a frame takes. */
   wii_overlay_config overlay;  /**< `[overlay]` */
   bool frame_dump;      /**< `[debug]`: ZL, ZR and - save a frame. */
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
 * @brief Read a second file over settings that are already there: those that
 *        the text does not set, or sets wrongly, stay as they are.
 *
 * As wii_config_parse() otherwise. A title's own settings are read this way
 * over the general ones.
 */
void
wii_config_apply(wii_config *config, const char *text, size_t size,
                 wii_config_warnings *warnings);

/**
 * @brief What a program's own settings are kept under.
 *
 * `nand-WXYZ` for a title in the NAND, `app-<folder>` for one started from
 * `apps/<folder>`, and `file-<name>` for any other file. A disc has
 * wii_config_disc_title_id().
 *
 * @param program   The path that the VM host loads.
 * @param[out] id   Receives the name, usable in a file name.
 * @param size      Size of @p id; ::WII_CONFIG_TITLE_ID_MAX is enough.
 *
 * @return false if @p program names no file or the name does not fit.
 */
bool
wii_config_title_id(const char *program, char *id, size_t size);

/**
 * @brief What a disc's own settings are kept under: `disc-ABCD01`, whatever
 *        its image is called and wherever it is.
 *
 * @param disc_id   The six characters of the disc's header.
 * @param[out] id   Receives the name, usable in a file name.
 * @param size      Size of @p id; ::WII_CONFIG_TITLE_ID_MAX is enough.
 *
 * @return false if @p disc_id is not six letters and digits.
 */
bool
wii_config_disc_title_id(const char *disc_id, char *id, size_t size);

/**
 * @brief Write a title's settings: only those that differ from the general
 *        ones, so that it follows a later change of the others.
 *
 * @param config    The title's settings.
 * @param general   What they are compared with.
 * @param name      The title's name, for a comment.
 * @param[out] text Receives the file's text and a NUL.
 * @param size      Size of @p text; ::WII_CONFIG_FILE_MAX is enough.
 *
 * @return Bytes written without the NUL. 0 if nothing differs (the file is
 *         then not needed) or if they do not fit.
 */
size_t
wii_config_format_changes(const wii_config *config, const wii_config *general,
                          const char *name, char *text, size_t size);

/** @name Settings by number, for a menu. @p key is below wii_config_keys(). */
/** @{ */

/** @brief How many settings there are. */
unsigned
wii_config_keys(void);

/** @brief The heading above a setting, or NULL if it has the one before's. */
const char *
wii_config_heading(unsigned key);

/** @brief What a setting is called in a menu. */
const char *
wii_config_label(unsigned key);

/** @brief One line about what a setting does. */
const char *
wii_config_help(unsigned key);

/** @brief A setting's value as a menu shows it. */
void
wii_config_value(const wii_config *config, unsigned key, char *text, size_t size);

/** @brief Give a setting its next value, or the one before; round at the ends. */
void
wii_config_step(wii_config *config, unsigned key, bool forward);

/** @brief Give a setting the value it has in another configuration. */
void
wii_config_copy(wii_config *config, const wii_config *from, unsigned key);

/** @brief Whether a setting is the same in both. */
bool
wii_config_equal(const wii_config *a, const wii_config *b, unsigned key);
/** @} */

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
 *        `key=value` pairs for each section, then one line per warning.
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
