#pragma once

#include "wii/memory.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Write the low-memory globals a Wii program reads before main: disc ID,
 * magic words, memory sizes, arena bounds and the clock values the guest
 * should see. Phase 1 uses fixed Wii values; later the title's real header
 * will supply the ID and IOS version.
 */
bool
wii_init_boot_info(wii_memory *memory, const char *game_id);

#ifdef __cplusplus
}
#endif
