/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file boot.h
 * @brief Low-memory Wii boot parameters.
 *
 * @defgroup wii_boot Boot parameters
 * @{
 */

#pragma once

#include "wii/dol.h"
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

/**
 * @brief Set the arena bounds in low memory.
 *
 * Writes both copies: 0x80000030/0x80000034 (the boot information the SDK
 * reads) and 0x8000310C/0x80003110 (the libogc view).
 *
 * @return false if low memory cannot be written.
 */
bool
wii_boot_set_arena(wii_memory *memory, uint32_t low, uint32_t high);

/**
 * @brief Move the arena low bound past a directly loaded image.
 *
 * A disc boot gets the arena from the apploader, which knows where the image
 * ends. A direct DOL/ELF load must do the same: libogc2 takes its newlib heap
 * from the arena low bound, so leaving the fixture value `0x80004000` there
 * hands out memory inside the image and zeroes its own `.text` (`OSInit`'s
 * arena clear, observed with Skyward Sword at `0x803A2CA0` and with the 240p
 * Test Suite at `0x800040EC`).
 *
 * @param memory Guest address space.
 * @param info   Image the arena must not overlap.
 *
 * @return false if the image information or low memory is unusable.
 */
bool
wii_boot_set_arena_above_image(wii_memory *memory, const wii_image_info *info);

#ifdef __cplusplus
}
#endif

/** @} */
