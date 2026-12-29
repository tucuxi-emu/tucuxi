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
 * running form of ADR 0009: the interpreter still owns the process, and the
 * dispatcher only replaces the instruction loop.
 *
 * Instructions without a native form run inside the block through
 * @ref wii_recomp_execute. A block the emitter cannot write at all (it
 * starts with an unknown encoding) is remembered as "interpret here", so the
 * dispatcher does not try to compile it again on every visit. A block that
 * fails part-way is emitted up to the failing instruction.
 *
 * Blocks chain: a direct exit jumps straight to the next block once that
 * block is compiled and linked, while `cpu->recomp_budget` lasts. The
 * dispatcher sets the budget (at most ::VM_RECOMP_CHAIN_BUDGET, and never
 * past the decrementer), so the device tick, interrupts and the
 * decrementer are handled between chains, and time advances by the
 * instructions the chain charged to the budget.
 *
 * Each block counts its own runs in generated code. @ref vm_recomp_summary
 * turns those counts into where guest instructions ran (native code, the
 * interpreter helper inside a block, or the dispatcher's own interpreter
 * step) and the operations that most often ran outside native code.
 *
 * When the guest invalidates its instruction cache over code that has blocks
 * (wii/code_map.h) and that code has changed, every block is dropped.
 *
 * Not in this slice: decrementer accounting finer than a block.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <coreinit/time.h>

#include "vm/codegen.h"
#include "wii/cpu.h"
#include "wii/recomp_emit.h"
#include "wii/recomp_mem.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Maximum number of cached blocks. */
#define VM_RECOMP_MAX_BLOCKS 16384u
/** @brief Open-addressed hash buckets for block lookup: twice
 *  ::VM_RECOMP_MAX_BLOCKS, so a full cache still finds a free bucket, or
 *  misses, after a short probe. */
#define VM_RECOMP_HASH_SIZE 32768u
/** @brief Distinct operations tracked for dispatcher-interpreted steps. */
#define VM_RECOMP_OP_SLOTS 128u
/** @brief Most guest instructions a chain runs before returning. Devices tick
 *  between chains, so a guest that polls one waits up to this long: with
 *  2048 some programs drew 2-7% fewer frames per instruction. */
#define VM_RECOMP_CHAIN_BUDGET 1024
/** @brief Exits waiting for their target block to be compiled. */
#define VM_RECOMP_MAX_PENDING 8192u

/** @brief One cached guest block. */
typedef struct vm_recomp_entry
{
   /** Guest start address. */
   uint32_t pc;
   /** Executable code in the codegen area; NULL means "interpret here". */
   void *code;
   /** Where chained blocks jump in (inside ::code, after the prologue). */
   void *chain;
   /** Number of guest instructions in the block. */
   uint16_t instructions;
   /** Of those, the instructions written as native code. */
   uint16_t native;
   /** Host instructions emitted, slow paths included. */
   uint16_t words;
   /** Times the block ran, counted by its own code; wraps at 2^32. For an
    *  entry without code, the interpreter steps taken there. */
   uint32_t runs;
   /** wii_recomp_code_hash() of the guest code it was made from. */
   uint32_t source;
} vm_recomp_entry;

/** @brief A chain slot waiting for the block at ::target to be compiled. */
typedef struct vm_recomp_pending
{
   /** Guest address of the missing block. */
   uint32_t target;
   /** The slot to link, inside an earlier block's code. */
   uint32_t *slot;
} vm_recomp_pending;

/** @brief Execution count for one operation (see @ref wii_recomp_op_key). */
typedef struct vm_recomp_op_count
{
   /** Operation key. */
   uint32_t key;
   /** One instruction word with this key, for its mnemonic. */
   uint32_t word;
   /** Instructions executed; zero marks an empty slot. */
   uint64_t count;
} vm_recomp_op_count;

/** @brief Dispatcher counts since initialisation. Native and helper
 *  instruction counts come from the blocks' run counters instead. */
typedef struct vm_recomp_stats
{
   /** Calls from the dispatcher into generated code (each runs a chain). */
   uint64_t dispatches;
   /** Chain slots linked to their target block. */
   uint32_t links;
   /** Exits left unlinked because ::VM_RECOMP_MAX_PENDING was reached. */
   uint32_t links_dropped;
   /** Instructions run by the dispatcher's own interpreter step. */
   uint64_t interpreted;
   /** Of those: no block could be emitted at the PC. */
   uint64_t interp_no_block;
   /** Of those: an interrupt or decrementer exception was delivered. */
   uint64_t interp_event;
   /** Of those: the block cache or the code area was full. */
   uint64_t interp_full;
   /** Times the full cache was emptied to compile again. */
   uint32_t flushes;
   /** Of those: the guest replaced code that had blocks. */
   uint32_t code_changes;
   /** Native, helper and block-run counts of the blocks a flush dropped. */
   uint64_t flushed_native;
   uint64_t flushed_helper;
   uint64_t flushed_block_runs;
   /** Blocks compiled. */
   uint32_t compiled;
   /** Blocks emitted only up to an instruction the emitter could not write. */
   uint32_t truncated;
   /** Start addresses remembered as "interpret here". */
   uint32_t uncompilable;
   /** Time spent compiling, cache flushes included. */
   OSTime compile_time;
   /** Bytes of code emitted. */
   uint32_t code_bytes;
   /** Operations run by the dispatcher's interpreter step. */
   vm_recomp_op_count interp_ops[VM_RECOMP_OP_SLOTS];
   /** Steps whose operation did not fit in ::interp_ops. */
   uint64_t interp_ops_dropped;
} vm_recomp_stats;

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
   /** Set when the cache or the code area fills; the next compile empties
    *  the cache (every block, link and pending exit) and starts again. */
   bool full;
   /** Exits waiting for their target block. */
   vm_recomp_pending pending[VM_RECOMP_MAX_PENDING];
   /** Number of entries in ::pending. */
   unsigned pending_count;
   /** Guest instructions run through the dispatcher since initialisation. */
   uint64_t instructions;
   /** Where those instructions ran. */
   vm_recomp_stats stats;
   /** Emission buffer, kept here rather than on the guest thread's stack. */
   uint32_t scratch[WII_RECOMP_MAX_CODE_WORDS];
   /** Helper addresses and the RAM table for the emitter. */
   wii_recomp_ops ops;
   /** The guest enabled FPSCR exceptions once: no native FP arithmetic. */
   bool fp_traps;
   /** Where guest RAM is, for the accesses blocks make themselves. */
   uint32_t ram_table[WII_RECOMP_RAM_ENTRIES];
   /** Blocks that indirect branches find without the dispatcher; emptied
    *  with the cache. */
   wii_recomp_jump jumps[WII_RECOMP_JUMP_SLOTS];
   /** Guest lines the blocks came from; the CPU points at it. */
   wii_code_map code_map;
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
 * @brief List the blocks that hold the most work.
 *
 * Each block's work is its run count times the host instructions emitted for
 * it. That counts slow paths that did not run, so it is an upper bound. Blocks
 * dropped by a flush are missing.
 *
 * @param recomp Dispatcher.
 * @param top    Blocks to list, at most 64.
 * @param out    Buffer, always terminated.
 * @param size   Its size; at least 1.
 *
 * @return Characters written.
 */
size_t
vm_recomp_hot_blocks(const vm_recomp *recomp, unsigned top, char *out, size_t size);

/**
 * @brief Compile the block at `cpu->pc` if needed, then execute it.
 *
 * When no block can run at the PC (an unknown instruction, a pending
 * interrupt, a full cache), one interpreter step runs instead. A guest fault
 * raised by a helper is not a dispatcher failure: the block returns with the
 * guest PC at the exception vector (or the CPU halted).
 *
 * @param recomp Initialised dispatcher.
 *
 * @return true if a block or an interpreter step ran; false if the
 *         dispatcher cannot run (missing state, or the CPU already halted).
 */
bool
vm_recomp_step(vm_recomp *recomp);

/**
 * @brief Report where guest instructions ran, for the log and result file.
 *
 * Writes three lines, each ending in a newline:
 *
 * - `recomp native=... helper=... interpreted=... native_pct=...` with the
 *   instruction split, the reasons for interpreter steps and the cache use;
 * - `recomp_helper ...`: the operations most often run by the interpreter
 *   helper inside blocks, as `mnemonic=count`;
 * - `recomp_interp ...`: the same for the dispatcher's interpreter steps.
 *
 * Native and helper counts are block runs times the instructions in each
 * block, so a block that left early through a fault still counts in full.
 * The `recomp` line also gives `dispatches` (calls into generated code) and
 * `chain`, the average blocks run per dispatch.
 *
 * @param recomp Dispatcher.
 * @param top    Operations to list per line (at most 16).
 * @param[out] out Receives the text, truncated to @p size.
 * @param size   Size of @p out.
 *
 * @return Characters written, not counting the terminator.
 */
size_t
vm_recomp_summary(const vm_recomp *recomp, unsigned top, char *out, size_t size);

#ifdef __cplusplus
}
#endif

/** @} */
