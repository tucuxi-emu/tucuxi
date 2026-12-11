#pragma once

#include "wii/memory.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct wii_image_info
{
   uint32_t entry;
   uint32_t text_min;
   uint32_t text_max;
   uint32_t data_min;
   uint32_t data_max;
   uint32_t bss_address;
   uint32_t bss_size;
} wii_image_info;

/*
 * Load a Wii DOL or ELF image into guest memory. Both return false and fill
 * `error` on malformed input or addresses outside the guest RAM map.
 */
bool
wii_load_dol(wii_memory *memory,
             const void *data,
             size_t size,
             wii_image_info *info,
             char *error,
             size_t error_size);

bool
wii_load_elf(wii_memory *memory,
             const void *data,
             size_t size,
             wii_image_info *info,
             char *error,
             size_t error_size);

#ifdef __cplusplus
}
#endif
