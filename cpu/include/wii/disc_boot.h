/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file disc_boot.h
 * @brief Start the game on a disc, as the System Menu does.
 *
 * Each disc has its own small loader, the apploader. It says which parts of
 * the disc belong where in memory and, last, where the game starts. It runs
 * here in the interpreter, before the game's own CPU exists.
 *
 * @ingroup wii_disc
 */

#pragma once

#include "wii/disc.h"
#include "wii/memory.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Prepare memory for the game in @p partition and load it.
 *
 * Writes the boot information (boot.h) with what a disc game finds in it.
 * wii_boot_set_ios() comes after this.
 *
 * @param[out] entry  Where the game starts.
 */
wii_disc_result
wii_disc_boot(wii_memory *memory, const wii_disc *disc, const wii_disc_info *info,
              wii_disc_partition *partition, uint32_t *entry);

#ifdef __cplusplus
}
#endif
