/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file code_map.h
 * @brief Which guest code has been recompiled, and what may be out of date.
 *
 * A program that puts new code in memory invalidates the instruction cache
 * there (`icbi`, or all of it through HID0). A recompiler marks the lines
 * its blocks came from; the CPU reports invalidated lines, and those that
 * are marked make a range the recompiler must compare with memory before it
 * runs another block. Lines without blocks cost one bit test, so loading a
 * large program stays cheap.
 *
 * Addresses are reduced to physical ones, as the cache's tags are.
 *
 * @ingroup wii_cpu
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief 32-byte lines in MEM1 (24 MiB) and MEM2 (64 MiB). */
#define WII_CODE_MAP_MEM1_LINES (0x01800000u / 32u)
#define WII_CODE_MAP_MEM2_LINES (0x04000000u / 32u)
/** @brief Instructions past a block's end that its shape can depend on. */
#define WII_CODE_MAP_LOOKAHEAD 3u

/** @brief Lines with recompiled code, and the invalidated range. */
typedef struct wii_code_map
{
   /** One bit per line, MEM1 then MEM2. */
   uint32_t lines[(WII_CODE_MAP_MEM1_LINES + WII_CODE_MAP_MEM2_LINES) / 32u];
   /** Marked lines were invalidated since wii_code_map_take(). */
   bool stale;
   /** Physical addresses of the first and last of them. */
   uint32_t first;
   uint32_t last;
} wii_code_map;

/** @brief Forget every block. */
void
wii_code_map_clear(wii_code_map *map);

/** @brief Mark the lines of @p count instructions at @p pc. */
void
wii_code_map_add(wii_code_map *map, uint32_t pc, unsigned count);

/** @brief The guest invalidated the line holding @p address. */
void
wii_code_map_invalidate(wii_code_map *map, uint32_t address);

/** @brief The guest invalidated the whole cache. */
void
wii_code_map_invalidate_all(wii_code_map *map);

/**
 * @brief Whether @p count instructions at @p pc touch the invalidated range.
 */
bool
wii_code_map_is_stale(const wii_code_map *map, uint32_t pc, unsigned count);

#ifdef __cplusplus
}
#endif
