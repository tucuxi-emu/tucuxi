/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file compat_loader.h
 * @brief Gets the compatibility list on a thread of its own.
 *
 * It first reads the copy kept on the SD card, so that the ratings are there
 * at once and without a network, then downloads the current list over HTTPS
 * and replaces the copy. Nothing about the user or their apps is sent: it is
 * a plain request for one file.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <coreinit/thread.h>

#include "compat.h"

/** @brief Where the list is (https://compat.tucuxi-emu.app/api.html). */
#define COMPAT_URL "https://compat.tucuxi-emu.app/api/compatibility.json"
/** @brief The copy on the SD card, relative to its mount path. */
#define COMPAT_CACHE_FILE "/wiiu/vm/compat.json"

/** @brief How one of the two ways to get the list went. */
typedef struct compat_result
{
   uint32_t done;      /**< Set last by the thread; then the rest is the menu's. */
   bool loaded;        /**< `list` holds the list. */
   char message[160];  /**< For the log. */
   compat_list list;
} compat_result;

/** @brief The loader. Zero before compat_loader_start(). */
typedef struct compat_loader
{
   compat_result cached;     /**< From the SD card. */
   compat_result downloaded; /**< From the site. */
   uint32_t cancelled;       /**< Set by the menu: end soon. */
   bool started;
   char cache_path[256];
   OSThread thread;
   uint8_t stack[128u * 1024u] __attribute__((aligned(16)));
} compat_loader;

/** @brief Start the thread. The SD card must stay mounted until
 *         compat_loader_stop(). */
bool
compat_loader_start(compat_loader *loader, const char *cache_path);

/** @brief Whether a result is there. */
bool
compat_result_ready(const compat_result *result);

/** @brief Give up a download that is under way and end the thread. */
void
compat_loader_stop(compat_loader *loader);
