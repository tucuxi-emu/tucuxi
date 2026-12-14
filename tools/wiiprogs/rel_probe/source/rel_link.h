/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file rel_link.h
 * @brief Minimal REL module linker for the guest fixture.
 *
 * Links one module image that refers only to itself. Relocations against
 * other modules are rejected; that keeps the fixture focused on the format,
 * the relocations and the guest memory map, not on a symbol registry.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

/** A linked module. */
typedef struct rel_module
{
   uint32_t base;          /**< Load address of the image. */
   uint32_t size;          /**< Image bytes. */
   uint32_t section_count; /**< Section table entries, including the dummy. */
   uint32_t relocations;   /**< Relocation records applied. */
   uint32_t prolog;        /**< Absolute _prolog address, 0 when none. */
   uint32_t epilog;        /**< Absolute _epilog address, 0 when none. */
} rel_module;

/** Result codes; zero is success. */
enum rel_link_status {
   REL_LINK_OK = 0,
   REL_LINK_BAD_HEADER = 1,
   REL_LINK_BAD_SECTION = 2,
   REL_LINK_NO_BSS = 3,
   REL_LINK_BAD_IMPORT = 4,
   REL_LINK_BAD_RELOCATION = 5,
   REL_LINK_BRANCH_RANGE = 6,
};

/**
 * Link a REL image that was copied to @p image.
 *
 * @param module   Receives the linked module's details.
 * @param image    REL image, writable, at least 32-byte aligned.
 * @param size     Image bytes.
 * @param bss      Memory for the module's .bss, or NULL when bssSize is 0.
 * @param bss_size Bytes available at @p bss.
 *
 * @return #REL_LINK_OK, or the first check that failed.
 */
uint32_t
rel_link(rel_module *module, void *image, uint32_t size, void *bss, uint32_t bss_size);
