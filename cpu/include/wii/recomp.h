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
 * A discovered block is a run of known guest instructions that ends with one
 * of:
 *
 * - a branch, `blr`, `bclr` or `bcctr`, which is included in the block;
 * - a system instruction that can change control flow, translation or timing
 *   (`sc`, `rfi`, traps, `mtmsr`, most `mtspr` forms, `icbi`, `dcbi`), which
 *   is included and ends the block (see @ref wii_recomp_ends_block);
 * - the block limit, ::WII_RECOMP_MAX_BLOCK;
 * - an unknown encoding, which is *not* included: the caller interprets it,
 *   and the interpreter raises the program exception;
 * - the end of guest memory.
 *
 * Floating-point, paired-single and the harmless system instructions
 * (`mflr`, `mtctr`, `mftb`, `sync`, cache hints, ...) stay inside the block.
 * The emitter decides which instructions it writes natively; the rest call
 * the interpreter's @ref wii_cpu_execute from inside the block, so a block
 * does not have to end at the first instruction without a native form.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "wii/cpu.h"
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
   /** Scalar floating point, paired single, or a floating-point access. */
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
   /** The last instruction is a system instruction that ends the block. */
   WII_RECOMP_END_SYSTEM,
   /** The next instruction is not in guest memory. */
   WII_RECOMP_END_UNREADABLE,
   /** The starting address is not 4-byte aligned. */
   WII_RECOMP_END_UNALIGNED,
   /** The next instruction is an idle loop's (`b .`, a poll or a nap); it was not included,
    *  so the interpreter runs it and can skip the idle time
    *  (wii_cpu_set_idle()). */
   WII_RECOMP_END_IDLE,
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
 * @brief Whether a system instruction must be the last one in a block.
 *
 * True for instructions that can transfer control (`sc`, `rfi`, traps),
 * change address translation or machine state (`mtmsr`, `mtsr`, `mtspr` to
 * anything but XER, LR, CTR or a GQR), or invalidate code (`icbi`, `dcbi`).
 * Reads of state (`mflr`, `mfctr`, `mfmsr`, `mftb`, ...), cache hints and
 * ordering instructions (`dcbt`, `dcbf`, `sync`, `isync`, ...) return false
 * and may sit in the middle of a block.
 *
 * @param instruction Guest instruction word classified as
 *                    ::WII_RECOMP_KIND_SYSTEM.
 *
 * @return true if a block must end after @p instruction.
 */
bool
wii_recomp_ends_block(uint32_t instruction);

/**
 * @brief A compact key that identifies an instruction's operation.
 *
 * Two words with the same key are the same instruction with different
 * operands: the primary opcode, the extended opcode where the primary opcode
 * has one, and the record bit. Used to count instructions by operation.
 *
 * @param instruction Guest instruction word in host order.
 *
 * @return The operation key.
 */
uint32_t
wii_recomp_op_key(uint32_t instruction);

/**
 * @brief Mnemonic of a guest instruction, for reports.
 *
 * Record forms end in a dot. Instructions this function does not name come
 * back as `"?"`; @ref wii_recomp_op_key still tells them apart.
 *
 * @param instruction Guest instruction word in host order.
 *
 * @return A static string; never NULL.
 */
const char *
wii_recomp_name(uint32_t instruction);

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
 * @brief wii_recomp_discover() through the CPU's instruction cache.
 *
 * A loader may overwrite or erase code that is still running from the
 * cache. Lines the cache holds are read there, and the block's own lines are
 * cached, as running it on a Wii would.
 */
bool
wii_recomp_discover_cached(wii_cpu *cpu, uint32_t pc, wii_recomp_block *block);

/**
 * @brief Hash of @p count instructions as the CPU would fetch them now, to
 *        tell whether a block is out of date. Unreadable ones count as zero.
 */
uint32_t
wii_recomp_code_hash(const wii_cpu *cpu, uint32_t pc, unsigned count);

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
