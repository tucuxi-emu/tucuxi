/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file config.h
 * @brief The user's settings file on the SD card (ADR 0017).
 */
#pragma once

#include "wii/config.h"
#include "wii/sd_rules.h"

/** @brief What each program may do on the Wii's SD card, below the card's root. */
#define VM_PERMISSIONS_FILE "/wiiu/vm/permissions.yaml"

/** @brief The settings file, relative to the SD card's mount path. */
#define VM_CONFIG_FILE "/wiiu/vm/config.ini"

/** @brief Where titles have settings of their own, one file each. */
#define VM_CONFIG_TITLES_DIR "/wiiu/vm/titles"

/** @brief What vm_config_load() found. */
typedef enum vm_config_status
{
   VM_CONFIG_LOADED = 0,  /**< The file was read; see its warnings. */
   VM_CONFIG_CREATED,     /**< There was none; one with the defaults is there now. */
   VM_CONFIG_NOT_CREATED, /**< There was none, and it could not be written. */
   VM_CONFIG_UNREADABLE,  /**< There is something, but it could not be read. */
   VM_CONFIG_NONE         /**< A title without settings of its own. */
} vm_config_status;

/**
 * @brief Read VM_CONFIG_FILE, or write one with the defaults if there is none.
 *
 * The SD card must be mounted and sd:/wiiu/vm exist
 * (vm_machine_attach_sd_card() makes it). A file that exists is never written
 * to, whatever it holds.
 *
 * @param[out] config   Receives the settings: the defaults, except for what
 *                      the file changes.
 * @param[out] warnings Receives the file's mistakes.
 *
 * @return What was found; @p config is usable in every case.
 */
vm_config_status
vm_config_load(wii_config *config, wii_config_warnings *warnings);

/**
 * @brief Read a title's own settings over the general ones.
 *
 * @param[in,out] config The general settings; receives the title's.
 * @param id             The title (wii_config_title_id()).
 * @param[out] warnings  Receives its file's mistakes.
 *
 * @return ::VM_CONFIG_LOADED, ::VM_CONFIG_NONE or ::VM_CONFIG_UNREADABLE.
 */
vm_config_status
vm_config_load_title(wii_config *config, const char *id, wii_config_warnings *warnings);

/**
 * @brief Write a title's own settings: what differs from the general ones.
 *        Without a difference its file is removed.
 *
 * @param config   The title's settings.
 * @param general  The general ones.
 * @param id       The title (wii_config_title_id()).
 * @param name     Its name, for a comment in the file.
 *
 * @return false if the card would not take it; the old file is then still
 *         there, unless the card failed while it was being replaced.
 */
bool
vm_config_save_title(const wii_config *config, const wii_config *general, const char *id,
                     const char *name);

/**
 * @brief Keep a title's settings under another name from now on.
 *
 * Does nothing if there are none under @p from, or already some under @p to.
 *
 * @return Whether the file was renamed.
 */
bool
vm_config_move_title(const char *from, const char *to);

/**
 * @brief Read a program's rules from VM_PERMISSIONS_FILE, or write that file
 *        if there is none. As vm_config_load() otherwise.
 *
 * Makes sd:/wiiu/vm if needed, as it comes before the Wii's SD card is opened.
 *
 * @param[out] rules    Receives the rules; the defaults if there is no file.
 * @param app           The program's folder in `apps`.
 * @param[out] warnings Receives the file's mistakes.
 */
vm_config_status
vm_config_load_rules(wii_sd_rules *rules, const char *app, wii_config_warnings *warnings);

/**
 * @brief A short name for a status, for logs and reports.
 *
 * @param status What vm_config_load() returned.
 * @return A static string without spaces.
 */
const char *
vm_config_status_name(vm_config_status status);
