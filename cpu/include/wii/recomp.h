/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file recomp.h
 * @brief Guest basic-block discovery for the same-ISA recompiler.
 *
 * @defgroup wii_recomp Recompiler front end
 * @{
 *
 * Milestone M2 turns guest PowerPC basic blocks into Espresso machine code.
 * This module is the portable half of that work: it finds the instructions of
 * a block in guest memory and says what kind of work each one needs. It does
 * not emit code, and it has no host-specific state, so every rule below is
 * covered by host tests. The interpreter in @ref wii_cpu remains the reference
 * implementation for every block.
 *
 * A discovered block is a run of translatable integer instructions that ends
 * with one of:
 *
 * - a branch, `blr`, `bclr` or `bcctr`, which is included in the block;
 * - the block limit, ::WII_RECOMP_MAX_BLOCK;
 * - an instruction in a class the integer translator does not handle
 *   (floating point, paired single, supervisor system instructions, or an
 *   unknown encoding), which is *not* included: the caller interprets it;
 * - the end of guest memory.
 *
 * Excluding the last untranslatable instruction is deliberate. It lets the
 * caller run exactly one interpreter step and resume translation on the far
 * side, instead of giving up on the whole block.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "wii/memory.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Maximum number of instructions in one discovered block. */
#define WII_RECOMP_MAX_BLOCK 64u

/** @brief What a translator has to do with one guest instruction. */
typedef enum wii_recomp_kind
{
   /** No known guest instruction; never translated. */
   WII_RECOMP_KIND_UNKNOWN = 0,
   /** Integer arithmetic, logical, shift, rotate, multiply or divide. */
   WII_RECOMP_KIND_INT,
   /** Compare or condition-register access; needs the guest CR. */
   WII_RECOMP_KIND_COMPARE,
   /** Integer load, store, string move or cache-block operation. */
   WII_RECOMP_KIND_MEMORY,
   /** Direct or indirect control transfer. */
   WII_RECOMP_KIND_BRANCH,
   /** Supervisor state: SPRs, MSR, `sc`, `rfi`, traps, cache maintenance, sync. */
   WII_RECOMP_KIND_SYSTEM,
   /** Scalar floating point or paired single; not part of the integer slice. */
   WII_RECOMP_KIND_FLOAT,
} wii_recomp_kind;

/** @brief How and why a discovered block ended. */
typedef enum wii_recomp_end
{
   /** No analysis performed yet. */
   WII_RECOMP_END_NONE = 0,
   /** The block reached ::WII_RECOMP_MAX_BLOCK. */
   WII_RECOMP_END_LIMIT,
   /** The last instruction is an unconditional direct branch (`b`, `bl`). */
   WII_RECOMP_END_BRANCH,
   /** The last instruction is a conditional branch (`bc`). */
   WII_RECOMP_END_CONDITIONAL,
   /** The last instruction is `blr`. */
   WII_RECOMP_END_RETURN,
   /** The last instruction is `bclr` (not `blr`), `bcctr`, or a linked form. */
   WII_RECOMP_END_INDIRECT,
   /** The next instruction is not translatable; it was not included. */
   WII_RECOMP_END_EXTERNAL,
   /** The next instruction is not in guest memory. */
   WII_RECOMP_END_UNREADABLE,
   /** The starting address is not 4-byte aligned. */
   WII_RECOMP_END_UNALIGNED,
} wii_recomp_end;

/** @brief One discovered basic block. */
typedef struct wii_recomp_block
{
   /** Guest address of the first instruction. */
   uint32_t start_pc;
   /** Guest address just past the last included instruction. */
   uint32_t next_pc;
   /** Number of instructions in ::words and ::kinds; may be zero. */
   unsigned count;
   /** The guest instruction words, in execution order. */
   uint32_t words[WII_RECOMP_MAX_BLOCK];
   /** One ::wii_recomp_kind per instruction, in the same order. */
   uint8_t kinds[WII_RECOMP_MAX_BLOCK];
   /** Why the block ended; see ::wii_recomp_end. */
   wii_recomp_end end;
   /** True when @ref target holds a branch target computed from the encoding. */
   bool target_known;
   /** Target of the final direct branch, when @ref target_known is true. */
   uint32_t target;
} wii_recomp_block;

/**
 * @brief Classify one guest instruction word.
 *
 * The classification describes the guest-visible work, not a particular
 * emitter. A translator decides which kinds it supports and how to map them
 * onto host registers; anything it does not support goes back to
 * @ref wii_cpu_step.
 *
 * @param instruction Guest instruction word in host order.
 *
 * @return The instruction kind; ::WII_RECOMP_KIND_UNKNOWN for encodings this
 *         front end does not recognise.
 */
wii_recomp_kind
wii_recomp_classify(uint32_t instruction);

/**
 * @brief Compute the static target of a direct branch.
 *
 * Only `b`, `bl`, `bc` and `bcl` have a target that can be read from the
 * instruction. `bclr`, `bcctr` and the linked forms of those read LR or CTR,
 * so this function returns false for them.
 *
 * @param instruction Guest instruction word in host order.
 * @param pc          Address of the instruction, used for relative targets.
 * @param[out] target Receives the guest target address on success.
 *
 * @return true for a direct branch with a computed target, false otherwise.
 */
bool
wii_recomp_branch_target(uint32_t instruction, uint32_t pc, uint32_t *target);

/**
 * @brief Discover the translatable block starting at a guest address.
 *
 * The block is filled from @p pc until it ends as described in the file
 * comment. A failed discovery still leaves a well-formed block: `count` is
 * zero and ::end says why, so the caller can fall back to the interpreter.
 *
 * @param memory  Guest address space.
 * @param pc      Guest address of the first instruction; must be 4-byte
 *                aligned.
 * @param[out] block Receives the discovered block.
 *
 * @return true if at least one instruction was included, false otherwise.
 */
bool
wii_recomp_discover(wii_memory *memory, uint32_t pc, wii_recomp_block *block);

/**
 * @brief Human-readable name for a block end reason.
 *
 * @param end Block end reason.
 *
 * @return A static string; never NULL.
 */
const char *
wii_recomp_end_name(wii_recomp_end end);

#ifdef __cplusplus
}
#endif

/** @} */
