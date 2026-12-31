/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file session.h
 * @brief A folder of reports for each run (development build only).
 *
 * `sd:/wiiu/vm/sessions/<id>/` holds `session.txt` (wii/session.h) and the
 * run's reports. The record is written when the program starts, so a crash
 * leaves one that says `running`. `tools/sessions.py` collects them.
 *
 * The reports of the last run stay at the root of the card, as in a release:
 * vm_session_end() copies them there. In a release, and when the folder
 * cannot be made, reports are written there directly.
 *
 * Not thread safe: begin before the guest starts, end after it stopped. Only
 * vm_session_path() and vm_session_file() may be called in between, from any
 * thread.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "wii/sd.h"

/**
 * @brief Start a session. The SD card must be mounted until its end.
 *
 * @param program Path of the program; "" for the built-in one.
 * @param size    Its size.
 * @param crc32   Its CRC-32.
 * @param commit  The source this program was built from.
 */
void
vm_session_begin(const char *program, uint32_t size, uint32_t crc32, const char *commit);

/** @brief Where to write a report, e.g. "vm_test" for `vm_test.txt`. */
void
vm_session_path(const char *report, char *path, size_t size);

/**
 * @brief Where to write another file of the run: in the session's folder, or
 *        at the card's root without one.
 *
 * @param file Its name, with the extension.
 */
void
vm_session_file(const char *file, char *path, size_t size);

/**
 * @brief Complete the record, and copy the reports to the card's root.
 *
 * @param halt Why the program stopped.
 * @param sync What went back to the guest's SD card folder.
 */
void
vm_session_end(const char *halt, const wii_sd_sync_stats *sync);
