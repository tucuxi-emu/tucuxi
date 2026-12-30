/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file icon_loader.h
 * @brief Read and decode app icons and channel pictures on a thread of their
 *        own.
 *
 * An SD card read on the thread that draws can hold it for a long time
 * (lib/README.md), so the menu would stutter while a long list fills in. The
 * loader takes one icon at a time; it makes no GX2 call.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <coreinit/messagequeue.h>
#include <coreinit/thread.h>

#include "menu.h"
#include "wii/nand.h"

/** @brief Bytes of stack: libpng and the C library's file code. */
#define ICON_LOADER_STACK (128u * 1024u)

/** @brief The thread and the one icon it works on. Give it static storage. */
typedef struct icon_loader
{
   OSThread thread;
   OSMessageQueue requests;
   OSMessage request_message;
   uint32_t state;      /**< Whose turn it is; read and written atomically. */
   uint32_t ticket;     /**< The caller's name for the request. */
   char path[512];
   uint64_t title;      /**< Read this channel's picture, not `path`; or 0. */
   bool loaded;         /**< `pixels` holds the icon. */
   uint8_t pixels[MENU_PICTURE_WIDTH * MENU_PICTURE_HEIGHT * 4u];
   /* The NAND stays open from one picture to the next. */
   char nand_file[512];
   char nand_folder[512];
   wii_nand nand;       /**< The thread's. */
   bool nand_open;
   uint32_t nand_list;  /**< The list it was opened for. */
   uint32_t list;
   bool started;
   uint8_t stack[ICON_LOADER_STACK] __attribute__((aligned(16)));
} icon_loader;

/**
 * @brief Start the thread. Without it the requests are refused.
 *
 * @param nand_file    Where the NAND is (wii_nand_open_store()).
 * @param nand_folder  Or, before it was moved into a file.
 */
bool
icon_loader_start(icon_loader *loader, const char *nand_file, const char *nand_folder);

/**
 * @brief Ask for an icon.
 *
 * @param loader  The loader.
 * @param path    PNG file; copied.
 * @param ticket  Returned with the result.
 *
 * @return false if another icon is being loaded or not yet finished with.
 */
bool
icon_loader_request(icon_loader *loader, const char *path, uint32_t ticket);

/**
 * @brief Ask for the picture of a channel in the NAND.
 *
 * Do not change the NAND while one is being read.
 *
 * @param title  Its title ID.
 * @param list   Changes when the NAND may have: it is then opened again.
 */
bool
icon_loader_request_channel(icon_loader *loader, uint64_t title, uint32_t list, uint32_t ticket);

/** @brief Whether nothing is being read. */
bool
icon_loader_idle(const icon_loader *loader);

/**
 * @brief See whether the icon asked for has arrived.
 *
 * @param loader       The loader.
 * @param[out] ticket  Of the request.
 * @param[out] pixels  RGBA, MENU_ICON_WIDTH x MENU_ICON_HEIGHT, or for a channel
 *                     MENU_PICTURE_WIDTH x MENU_PICTURE_HEIGHT; NULL if there is
 *                     no usable icon. Valid until icon_loader_done().
 *
 * @return false while there is nothing to take.
 */
bool
icon_loader_take(icon_loader *loader, uint32_t *ticket, const uint8_t **pixels);

/** @brief Finish with what icon_loader_take() gave. */
void
icon_loader_done(icon_loader *loader);

/** @brief End the thread, waiting for the icon it is reading. */
void
icon_loader_stop(icon_loader *loader);
