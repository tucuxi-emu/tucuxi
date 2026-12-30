/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file wad_installer.h
 * @brief List the WADs on the SD card and install them, on a thread.
 *
 * It does one job at a time: list them, read one's picture, or install one.
 * The console's keys are read for each job and wiped after it. The thread only
 * exists while the page for adding channels has been opened.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <coreinit/messagequeue.h>
#include <coreinit/mutex.h>
#include <coreinit/thread.h>

#include "menu.h"
#include "wii/title.h"
#include "wii/wad.h"

/** @brief Most WADs listed. */
#define WAD_INSTALLER_MAX 64u
/** @brief Bytes of stack: the file code, and a key made ready. */
#define WAD_INSTALLER_STACK (128u * 1024u)

/** @brief One WAD on the card. */
typedef struct wad_file
{
   char file[256];           /**< Its name in the folder. */
   wii_wad_result result;    /**< Whether it can be installed, as far as known. */
   uint64_t title;
   uint16_t version;
   bool installed;           /**< The NAND has the title, in this version: */
   uint16_t installed_version;
   uint32_t bytes;           /**< Of its contents. */
   char code[WII_TITLE_CODE];
   char name[WII_TITLE_NAME]; /**< The channel's, or the file's. */
} wad_file;

/** @brief What the thread does, or has done. */
typedef enum wad_job
{
   WAD_JOB_NONE = 0,
   WAD_JOB_LIST,
   WAD_JOB_PICTURE,
   WAD_JOB_INSTALL
} wad_job;

/** @brief The thread. Give it static storage. */
typedef struct wad_installer
{
   OSThread thread;
   OSMessageQueue requests;
   OSMessage request_message;
   bool started;
   uint32_t state;      /**< These three are read and written atomically. */
   uint32_t stop;
   uint32_t percent;    /**< Of an install. */
   wad_job job;
   uint32_t index;      /**< Which WAD the job is about. */
   uint32_t ticket;     /**< The caller's name for a picture. */
   bool loaded;         /**< `pixels` holds the picture. */
   wii_wad_result result;
   uint32_t seconds;    /**< An install took. */
   bool keys;           /**< The keys could be read for the list. */
   bool more;           /**< There are more WADs than are listed. */
   uint32_t count;
   wad_file files[WAD_INSTALLER_MAX];
   uint8_t pixels[MENU_PICTURE_WIDTH * MENU_PICTURE_HEIGHT * 4u];
   char folder[512];
   char dump[512];
   char nand_file[512];
   OSMutex *nand_mutex; /**< Held while the NAND is open. */
   uint8_t stack[WAD_INSTALLER_STACK] __attribute__((aligned(16)));
} wad_installer;

/**
 * @brief Start the thread, if it does not run yet.
 *
 * @param folder     Where the WADs are.
 * @param dump       The user's own OTP dump, for when the console's keys
 *                   cannot be read.
 * @param nand_file  The NAND.
 * @param nand_mutex Everything that opens the NAND holds it meanwhile.
 */
bool
wad_installer_start(wad_installer *installer, const char *folder, const char *dump,
                    const char *nand_file, OSMutex *nand_mutex);

/** @brief Whether it can take a job. */
bool
wad_installer_idle(const wad_installer *installer);

/**
 * @brief Give it a job.
 *
 * The NAND's mutex is held as long as an install takes.
 *
 * @return false if it has one, or its result was not yet taken.
 */
bool
wad_installer_begin(wad_installer *installer, wad_job job, uint32_t index, uint32_t ticket);

/**
 * @brief The job that has ended, or ::WAD_JOB_NONE.
 *
 * Its result is in the struct until wad_installer_done().
 */
wad_job
wad_installer_finished(const wad_installer *installer);

/** @brief The result was used. */
void
wad_installer_done(wad_installer *installer);

/** @brief How far an install is, 0 to 100. */
uint32_t
wad_installer_percent(const wad_installer *installer);

/** @brief Stop an install; nothing of it stays. Its job still ends. */
void
wad_installer_cancel(wad_installer *installer);

/** @brief End the thread, wherever it is. Call before the card goes away. */
void
wad_installer_stop(wad_installer *installer);
