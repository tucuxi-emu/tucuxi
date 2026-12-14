/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file dol.h
 * @brief Wii DOL and ELF image loaders.
 *
 * @defgroup wii_loader Image loading
 * @{
 */

#pragma once

#include "wii/memory.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Summary of a loaded image. */
typedef struct wii_image_info
{
   /** Entry point in guest address space. */
   uint32_t entry;
   /** Lowest loaded text address. */
   uint32_t text_min;
   /** One past the highest loaded text address. */
   uint32_t text_max;
   /** Lowest loaded data address. */
   uint32_t data_min;
   /** One past the highest loaded data address. */
   uint32_t data_max;
   /** Guest address of the BSS area, or 0. */
   uint32_t bss_address;
   /** Size of the BSS area in bytes. */
   uint32_t bss_size;
} wii_image_info;

/**
 * @brief Load a Wii DOL image into guest memory.
 *
 * Validates every section against the guest RAM map before copying. BSS is
 * zeroed. On failure, memory may already contain earlier sections; callers
 * that need all-or-nothing loading should load into a fresh memory object.
 *
 * @param memory     Guest address space.
 * @param data       DOL file contents.
 * @param size       File size in bytes.
 * @param[out] info  Receives section and entry information.
 * @param[out] error Optional buffer for a human-readable failure reason.
 * @param error_size Size of @p error.
 *
 * @return true on success.
 */
bool
wii_load_dol(wii_memory *memory,
             const void *data,
             size_t size,
             wii_image_info *info,
             char *error,
             size_t error_size);

/**
 * @brief Load a 32-bit big-endian PowerPC ELF executable.
 *
 * Accepts ET_EXEC with PT_LOAD segments, copies file data and zeroes the
 * `p_memsz > p_filesz` tail. Rejects images outside guest RAM.
 *
 * @param memory     Guest address space.
 * @param data       ELF file contents.
 * @param size       File size in bytes.
 * @param[out] info  Receives section and entry information.
 * @param[out] error Optional buffer for a human-readable failure reason.
 * @param error_size Size of @p error.
 *
 * @return true on success.
 */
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

/** @} */
