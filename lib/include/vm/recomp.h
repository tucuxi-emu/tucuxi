/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file recomp.h
 * @brief Block cache and dispatcher for the Wii U recompiler.
 *
 * @defgroup vm_recomp Recompiler dispatcher
 * @{
 *
 * `vm_recomp` compiles a guest block the first time the guest reaches it,
 * stores the code pointer in a small cache, and calls it. It is the first
 * running form of ADR 0008: the interpreter still owns the process, and the
 * dispatcher only replaces the instruction loop.
 *
 * Not in this slice: interrupt delivery, decrementer accounting finer than a
 * block, self-modifying-code invalidation, and direct block chaining. Timing
 * advances by the block's instruction count when the block returns.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "vm/codegen.h"
#include "wii/cpu.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Maximum number of cached blocks. */
#define VM_RECOMP_MAX_BLOCKS 4096u
/** @brief Direct-mapped hash buckets for block lookup. */
#define VM_RECOMP_HASH_SIZE 4096u

/** @brief One cached guest block. */
typedef struct vm_recomp_entry
{
   /** Guest start address. */
   uint32_t pc;
   /** Executable code in the codegen area. */
   void *code;
   /** Number of guest instructions in the block. */
   unsigned instructions;
} vm_recomp_entry;

/** @brief Block cache and dispatcher state. */
typedef struct vm_recomp
{
   /** Guest CPU; not owned. */
   wii_cpu *cpu;
   /** Codegen area; not owned, initialised by the caller. */
   vm_codegen *codegen;
   /** Cached blocks in discovery order. */
   vm_recomp_entry entries[VM_RECOMP_MAX_BLOCKS];
   /** Hash buckets pointing into ::entries. */
   vm_recomp_entry *buckets[VM_RECOMP_HASH_SIZE];
   /** Number of valid entries. */
   unsigned count;
   /** Blocks executed since initialisation. */
   uint64_t blocks_run;
   /** Guest instructions covered by those blocks. */
   uint64_t instructions;
} vm_recomp;

/**
 * @brief Initialise a dispatcher.
 *
 * @param recomp  Dispatcher to initialise.
 * @param cpu     Guest CPU; must outlive the dispatcher.
 * @param codegen Initialised codegen area; must outlive the dispatcher.
 *
 * @return true on success, false for a missing CPU or codegen area.
 */
bool
vm_recomp_init(vm_recomp *recomp, wii_cpu *cpu, vm_codegen *codegen);

/**
 * @brief Compile the block at `cpu->pc` if needed, then execute it.
 *
 * A compile or execution failure returns false and leaves the cache as it was.
 * A guest fault raised by a helper is not a dispatcher failure: the block
 * returns with the guest PC at the exception vector (or the CPU halted).
 *
 * @param recomp Initialised dispatcher.
 *
 * @return true if a block ran, false if it could not be compiled.
 */
bool
vm_recomp_step(vm_recomp *recomp);

#ifdef __cplusplus
}
#endif

/** @} */
