/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file boot.h
 * @brief Low-memory Wii boot parameters.
 *
 * @defgroup wii_boot Boot parameters
 * @{
 */

#pragma once

#include "wii/memory.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Write the low-memory globals a Wii program reads before main.
 *
 * Fills the disc header words, memory sizes, arena bounds and clock values at
 * 0x80000000..0x800031FF. Phase 1 uses fixed Wii values; later phases will take
 * the ID and IOS version from the real title.
 *
 * Also places a Homebrew Channel return stub at 0x80001800 ('STUBHAXX' at
 * 0x80001804). libogc programs jump to it when they exit; it ends the run
 * with an exit `sc` (::WII_SC_EXIT_MARKER).
 *
 * @param memory  Guest address space.
 * @param game_id Four-character disc ID, or NULL for "TEST".
 *
 * @return true on success, false if the guest range is not writable.
 */
bool
wii_init_boot_info(wii_memory *memory, const char *game_id);

/**
 * @brief Report the IOS the guest runs under.
 *
 * IOS writes its version, `number << 16 | revision`, to 0x80003140 (running
 * IOS) and 0x80003188 (the IOS the title was launched for) when it starts.
 * The SDK compares the two and stops with ERROR #002 when the numbers
 * differ or the running revision is older.
 *
 * @return false if low memory cannot be written.
 */
bool
wii_boot_set_ios(wii_memory *memory, uint32_t number, uint16_t revision);

#ifdef __cplusplus
}
#endif

/** @} */
