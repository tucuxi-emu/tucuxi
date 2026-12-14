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
 * @param memory  Guest address space.
 * @param game_id Four-character disc ID, or NULL for "TEST".
 *
 * @return true on success, false if the guest range is not writable.
 */
bool
wii_init_boot_info(wii_memory *memory, const char *game_id);

#ifdef __cplusplus
}
#endif

/** @} */
