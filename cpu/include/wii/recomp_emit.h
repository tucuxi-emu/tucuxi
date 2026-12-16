/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file recomp_emit.h
 * @brief Emit Espresso code for integer basic blocks.
 *
 * @defgroup wii_recomp_emit Recompiler emitter
 * @{
 *
 * This is stage (c) of ADR 0009: translate a discovered block of integer
 * instructions into a host function with the signature
 * `void (*)(wii_cpu *cpu)`. Guest GPRs stay in `cpu->gpr[]` for this stage, so
 * every guest operation is a short load/operate/store sequence against a
 * context pointer in host `r31`. That is slower than pinning guest registers,
 * but it is easy to verify and it removes fetch, decode and dispatch.
 *
 * Native forms exist for the integer ALU set listed in ADR 0009 (with
 * record forms, `subfic` and `srawi`), compares, `mfcr`/`mtcrf`, LR/CTR/XER
 * moves, `b`, `bl`, `bc`, `bdnz`, `bdz`, `blr` and, with helpers, the common
 * integer loads and stores and the scalar FP loads and stores. "Native"
 * memory access still calls a C helper for translation; only the decode and
 * dispatch are gone. Every other instruction in a block
 * (FP arithmetic, paired singles, CR logic, other SPR access,
 * indirect branches, ...) becomes a call to @ref wii_recomp_execute when
 * ::wii_recomp_ops.execute is set, so it runs with the interpreter's exact
 * semantics without ending the block. Without that helper the emitter
 * rejects such a block and reports where (::wii_recomp_emitter.failed_index)
 * so the caller can emit the prefix before it. The emitter
 * is portable C: the instruction words it writes are host-order PowerPC, and
 * the context offsets come from `offsetof(wii_cpu, ...)` for the ABI it is
 * compiled for.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "wii/cpu.h"
#include "wii/recomp.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Recommended code-buffer size for one emitted block. */
#define WII_RECOMP_MAX_CODE_WORDS (WII_RECOMP_MAX_BLOCK * 24u + 64u)

/** @brief Direct exits a block can have (a conditional branch has two). */
#define WII_RECOMP_MAX_EXITS 2u

/** @brief Instruction word of an unlinked chain slot (`b` to the next word). */
#define WII_RECOMP_UNLINKED 0x48000004u

/** @brief One direct exit whose chain slot can be linked to another block. */
typedef struct wii_recomp_exit
{
   /** Word index of the chain slot, from the start of the emission. */
   size_t index;
   /** Guest address the exit continues at. */
   uint32_t target;
} wii_recomp_exit;

/** @brief Absolute addresses of the helpers generated memory code calls. */
typedef struct wii_recomp_ops
{
   /** Address of @ref wii_recomp_load; zero if memory is not supported. */
   uint32_t load;
   /** Address of @ref wii_recomp_store; zero if memory is not supported. */
   uint32_t store;
   /** Address of @ref wii_recomp_execute; zero to emit native code only. */
   uint32_t execute;
   /** Address of @ref wii_recomp_fp; zero leaves FP loads and stores to
    *  ::execute. */
   uint32_t fp;
} wii_recomp_ops;

/** @brief Destination for emitted instruction words. */
typedef struct wii_recomp_emitter
{
   /** Caller-owned word buffer. */
   uint32_t *code;
   /** Capacity of ::code in words. */
   size_t capacity;
   /** Number of words written so far. */
   size_t count;
   /** Set when ::capacity was too small for an emission. */
   bool overflow;
   /** Input: absolute address of a 32-bit counter the block increments on
    *  every entry, or zero for none. Set after @ref wii_recomp_emitter_init. */
   uint32_t run_counter;
   /** Branches to patch to the epilogue: helper failures and block exits. */
   size_t exit_fixups[WII_RECOMP_MAX_BLOCK + 2u * WII_RECOMP_MAX_EXITS];
   /** Number of entries in ::exit_fixups. */
   unsigned exit_fixup_count;
   /** After a failed emission: index of the instruction that failed. */
   unsigned failed_index;
   /** After a successful emission: instructions written as native code. */
   unsigned native_count;
   /** After a successful emission: instructions run by the interpreter helper. */
   unsigned helper_count;
   /** After a successful emission: word index, from the start of the
    *  emission, where a chained block enters (after the prologue). */
   size_t chain_entry;
   /** After a successful emission: the direct exits, for linking. */
   wii_recomp_exit exits[WII_RECOMP_MAX_EXITS];
   /** Number of entries in ::exits. */
   unsigned exit_count;
} wii_recomp_emitter;

/**
 * @brief Initialise an emitter around a caller-owned buffer.
 *
 * @param emitter  Emitter to initialise.
 * @param code     Word buffer; must outlive the emitter use.
 * @param capacity Buffer capacity in 32-bit words.
 */
void
wii_recomp_emitter_init(wii_recomp_emitter *emitter,
                        uint32_t *code,
                        size_t capacity);

/**
 * @brief Emit one block as a callable function.
 *
 * The emitted function saves the host ABI state it uses, keeps the
 * `wii_cpu *` argument in `r31`, executes the guest instructions against
 * `cpu->gpr[]`, writes the guest PC for the block exit, and returns to its
 * caller. Guest state lives only in the context between instructions, so it
 * is complete at every helper call and at every return.
 *
 * Block chaining: after the prologue (at ::wii_recomp_emitter.chain_entry)
 * the block increments ::wii_recomp_emitter.run_counter if set and
 * subtracts its instruction count from `cpu->recomp_budget`. Each direct
 * exit (branch, conditional branch, fall-through) then checks the budget:
 * while it is positive the exit's chain slot runs, which is a jump to the
 * next block's chain entry once linked (@ref wii_recomp_link_word) and the
 * return path until then. All blocks share one stack frame layout, so a
 * chained block returns to the dispatcher with the first block's frame.
 *
 * On failure the emitter restores ::wii_recomp_emitter.count, leaving the
 * buffer as it was, and sets ::wii_recomp_emitter.failed_index to the
 * instruction it could not emit (the block's count when the block exit
 * failed). ::wii_recomp_emitter.overflow is set when the failure was a full
 * buffer; a false return with `overflow == false` means the block contains
 * an instruction or exit this emitter cannot write without
 * ::wii_recomp_ops.execute.
 *
 * @param emitter Emitter and destination buffer.
 * @param block   Block discovered by @ref wii_recomp_discover.
 * @param ops     Helper addresses; NULL for native code only. A memory
 *                instruction needs ::wii_recomp_ops.load or
 *                ::wii_recomp_ops.store; any instruction without a native
 *                form needs ::wii_recomp_ops.execute.
 *
 * @return true if the whole block was emitted, false otherwise.
 */
bool
wii_recomp_emit_block(wii_recomp_emitter *emitter,
                      const wii_recomp_block *block,
                      const wii_recomp_ops *ops);

/**
 * @brief Instruction word that links a chain slot to another block.
 *
 * A direct exit ends in a chain slot that holds ::WII_RECOMP_UNLINKED until
 * the target block exists. Writing this word there makes the exit jump
 * straight to the target's chain entry while the budget lasts.
 *
 * @param slot   Address of the chain slot.
 * @param target Address of the target block's chain entry
 *               (its code plus ::wii_recomp_emitter.chain_entry words).
 * @param[out] word Receives the `b` instruction.
 *
 * @return false if the target is out of branch range (32 MiB).
 */
bool
wii_recomp_link_word(uint32_t slot, uint32_t target, uint32_t *word);

/**
 * @brief Whether the emitter writes an instruction as native code.
 *
 * Assumes memory helpers are available. A false result means the
 * instruction runs through @ref wii_recomp_execute inside a block. Branches
 * are judged as the last instruction of a block. Used for reports.
 *
 * @param instruction Guest instruction word.
 *
 * @return true for a native form, false for an interpreter call.
 */
bool
wii_recomp_is_native(uint32_t instruction);

#ifdef __cplusplus
}
#endif

/** @} */
