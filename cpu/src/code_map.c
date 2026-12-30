/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/code_map.h"

#include <string.h>

#define PHYSICAL_LINE 0x1FFFFFE0u
#define MEM2_PHYSICAL 0x10000000u

/* The bit for a physical line address; false outside RAM. */
static bool
line_index(uint32_t physical, uint32_t *index)
{
   if (physical < WII_CODE_MAP_MEM1_LINES * 32u) {
      *index = physical / 32u;
      return true;
   }
   if (physical >= MEM2_PHYSICAL &&
       physical - MEM2_PHYSICAL < WII_CODE_MAP_MEM2_LINES * 32u) {
      *index = WII_CODE_MAP_MEM1_LINES + (physical - MEM2_PHYSICAL) / 32u;
      return true;
   }
   return false;
}

void
wii_code_map_clear(wii_code_map *map)
{
   memset(map, 0, sizeof(*map));
}

void
wii_code_map_add(wii_code_map *map, uint32_t pc, unsigned count)
{
   if (count == 0) {
      return;
   }
   const uint32_t last = (pc + (count - 1u) * 4u) & PHYSICAL_LINE;
   for (uint32_t line = pc & PHYSICAL_LINE; line <= last; line += 32u) {
      uint32_t index;
      if (line_index(line, &index)) {
         map->lines[index / 32u] |= 1u << (index % 32u);
      }
   }
}

void
wii_code_map_invalidate(wii_code_map *map, uint32_t address)
{
   const uint32_t line = address & PHYSICAL_LINE;
   uint32_t index;
   if (!line_index(line, &index) || !(map->lines[index / 32u] & (1u << (index % 32u)))) {
      return;
   }
   if (!map->stale) {
      map->stale = true;
      map->first = line;
      map->last = line;
   } else if (line < map->first) {
      map->first = line;
   } else if (line > map->last) {
      map->last = line;
   }
}

void
wii_code_map_invalidate_all(wii_code_map *map)
{
   map->stale = true;
   map->first = 0;
   map->last = PHYSICAL_LINE;
}

bool
wii_code_map_is_stale(const wii_code_map *map, uint32_t pc, unsigned count)
{
   return map->stale && count != 0 && (pc & PHYSICAL_LINE) <= map->last &&
          ((pc + (count - 1u) * 4u) & PHYSICAL_LINE) >= map->first;
}
