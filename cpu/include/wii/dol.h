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

/**
 * @brief Pass a command line to a loaded libogc program.
 *
 * libogc's crt0 starts with a branch over the marker "_arg" and an empty
 * argv record. As the Homebrew Channel does, this writes the arguments,
 * each NUL-terminated, just past the image's BSS and points the record at
 * them; libogc's `__CheckARGV` then builds `argc`/`argv` and moves its heap
 * past them. Call it after loading and before the guest starts.
 *
 * @param memory Guest address space holding the image.
 * @param info   The image, from wii_load_dol() or wii_load_elf().
 * @param args   Arguments; `args[0]` is the program's own path.
 * @param count  Number of arguments (at least 1).
 *
 * @return false, writing nothing, when the image has no "_arg" marker
 *         (it does not take arguments) or the line does not fit in RAM.
 */
bool
wii_image_set_argv(wii_memory *memory, const wii_image_info *info, const char *const *args,
                   unsigned count);

#ifdef __cplusplus
}
#endif

/** @} */
