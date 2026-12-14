/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file memory.h
 * @brief Host memory for the guest's RAM banks on a Wii U.
 *
 * Reserves guest MEM1 (24 MiB) and MEM2 (64 MiB) for a VM host. The banks are
 * mapped at fixed virtual addresses with OSAllocVirtAddr + OSMapMemory when
 * the system allows it, and fall back to flat heap buffers otherwise. The
 * interpreter never dereferences guest addresses directly, so both layouts
 * behave the same; mapping is the groundwork for faster address translation
 * (ADR 0001).
 *
 * The buffers are handed to wii_memory_init(), which does not own them: the
 * caller keeps the vm_memory alive while the guest runs and releases it with
 * vm_memory_destroy().
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/** @brief Virtual address MEM1 is mapped at when mapping succeeds. */
#define VM_MEM1_VA 0xA0000000u
/** @brief Virtual address MEM2 is mapped at when mapping succeeds. */
#define VM_MEM2_VA 0xA2000000u

/**
 * @brief Host storage backing the guest RAM banks.
 *
 * @note In mapped mode `mem1`/`mem2` are the fixed virtual addresses and
 *       `backing1`/`backing2` the page-aligned allocations behind them. In
 *       flat mode `mem1`/`mem2` are the allocations and the backing pointers
 *       are NULL.
 */
typedef struct vm_memory
{
   uint8_t *mem1;  /**< WII_MEM1_SIZE bytes of guest MEM1, zeroed. */
   uint8_t *mem2;  /**< WII_MEM2_SIZE bytes of guest MEM2, zeroed. */
   void *backing1; /**< Allocation behind the MEM1 mapping (mapped mode only). */
   void *backing2; /**< Allocation behind the MEM2 mapping (mapped mode only). */
   bool mapped;    /**< true if the banks live at VM_MEM1_VA / VM_MEM2_VA. */
} vm_memory;

/**
 * @brief Allocate and zero both guest RAM banks.
 *
 * Tries to map MEM1 at VM_MEM1_VA and MEM2 at VM_MEM2_VA; if either mapping is
 * refused, undoes it and falls back to flat buffers.
 *
 * @param[out] memory Receives the banks. Cleared first.
 *
 * @return true on success (check `memory->mapped` for the layout), false if
 *         even the flat buffers could not be allocated. On failure nothing is
 *         left allocated, and vm_memory_destroy() is still safe to call.
 */
bool
vm_memory_init(vm_memory *memory);

/**
 * @brief Release the banks from vm_memory_init() and clear the struct.
 *
 * @param memory Banks to release. Safe on a cleared or failed vm_memory.
 */
void
vm_memory_destroy(vm_memory *memory);
