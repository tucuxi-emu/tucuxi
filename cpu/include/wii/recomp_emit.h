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
 * `void (*)(wii_cpu *cpu)`. Guest GPRs live in `cpu->gpr[]`, reached through a
 * context pointer in host `r31`. By default every guest operation is a
 * load/operate/store sequence; with ::WII_RECOMP_OPT_REGS a block keeps the
 * GPRs it uses in host r20-r29 (see the contract at the top of
 * recomp_emit.c).
 *
 * Native forms exist for the integer ALU set listed in ADR 0009 (with
 * record forms, `subfic` and `srawi`), compares, `mfcr`/`mtcrf`, LR/CTR/XER
 * moves, `b`, `bl`, `bc`, `bdnz`, `bdz`, `blr` and, with helpers, the common
 * integer loads and stores and the scalar FP loads and stores. With
 * ::wii_recomp_ops.ram_table an aligned access to RAM runs inside the block;
 * the rest (MMIO, unaligned, unmapped) calls a C helper, as every access does
 * without the table. Every other instruction in a block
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
#define WII_RECOMP_MAX_CODE_WORDS (WII_RECOMP_MAX_BLOCK * 64u + 64u)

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
   /** Host address of the table filled by @ref wii_recomp_ram_table_init.
    *  With it, aligned accesses to RAM are emitted inline and only the others
    *  call a helper; zero makes every access call one. */
   uint32_t ram_table;
   /** Nonzero emits scalar FP arithmetic natively: ::WII_RECOMP_NATIVE_FP
    *  plus the low four FPSCR bits (NI, RN) that C code runs with. The guest
    *  must have no FPSCR exception enabled. */
   uint32_t native_fp;
   /** ::WII_RECOMP_OPT_REGS and friends; zero emits the plain code. Blocks
    *  linked to each other must be emitted with the same value. */
   uint32_t optimise;
   /** Host address of a table of ::WII_RECOMP_JUMP_SLOTS ::wii_recomp_jump,
    *  8-byte aligned, for ::WII_RECOMP_OPT_JUMPS; zero returns to the
    *  dispatcher at every indirect branch. */
   uint32_t jump_table;
} wii_recomp_ops;

/** @brief Keep guest GPRs in host r20-r29 within a block. */
#define WII_RECOMP_OPT_REGS 0x1u
/** @brief Shorter CR updates, and branch on the host's CR0 after a compare. */
#define WII_RECOMP_OPT_CR 0x2u
/** @brief Cheaper block entry and exit. With ::WII_RECOMP_OPT_REGS the chain
 *  budget stays in host r19 from the dispatcher's entry to its return. */
#define WII_RECOMP_OPT_EXITS 0x4u
/** @brief Chain through indirect branches (`bclr`, `bcctr`) with
 *  ::wii_recomp_ops.jump_table. */
#define WII_RECOMP_OPT_JUMPS 0x8u
/** @brief Every optimisation in ::wii_recomp_ops.optimise. */
#define WII_RECOMP_OPT_ALL 0xFu

/** @brief log2 of ::WII_RECOMP_JUMP_SLOTS. */
#define WII_RECOMP_JUMP_BITS 12u
/** @brief Slots in the jump table. */
#define WII_RECOMP_JUMP_SLOTS (1u << WII_RECOMP_JUMP_BITS)
/** @brief ::wii_recomp_jump.pc of an empty slot: no branch goes there. */
#define WII_RECOMP_JUMP_EMPTY 1u

/**
 * @brief One slot of the jump table: where an indirect branch to a guest
 *        address continues.
 *
 * The table is direct-mapped by @ref wii_recomp_jump_slot. The dispatcher
 * writes a block's slot when it runs the block, and must clear the table
 * before it reuses the code the slots point at. Emitted code only reads it.
 */
typedef struct wii_recomp_jump
{
   uint32_t pc;    /**< Guest address, or ::WII_RECOMP_JUMP_EMPTY. */
   uint32_t chain; /**< Host address of that block's chain entry. */
} __attribute__((aligned(8))) wii_recomp_jump;

/** @brief Host registers that cache guest GPRs: r20 to r29. */
#define WII_RECOMP_CACHE_REGS 10u
/** @brief The first of them. */
#define WII_RECOMP_CACHE_FIRST 20u

/** @brief Which guest GPR each cache register holds, at one point in a block. */
typedef struct wii_recomp_cache
{
   int8_t guest[WII_RECOMP_CACHE_REGS]; /**< Guest GPR, or -1 when free. */
   uint16_t dirty; /**< Bit i: register i is newer than the context. */
} wii_recomp_cache;

/** @brief Flag in ::wii_recomp_ops.native_fp. */
#define WII_RECOMP_NATIVE_FP 0x10u
/** @brief Flag in ::wii_recomp_ops.native_fp: also emit paired singles and
 *  float quantized loads and stores natively. Needs ::WII_RECOMP_NATIVE_FP
 *  and a host with paired singles enabled. */
#define WII_RECOMP_NATIVE_PS 0x20u
/** @brief FPSCR[VE,OE,UE,ZE,XE]: with one set the guest wants traps. */
#define WII_RECOMP_FPSCR_ENABLES 0xF8u

/** @brief One guest memory access to emit. */
typedef struct wii_recomp_access
{
   uint32_t word;    /**< Guest instruction. */
   uint32_t pc;      /**< Its guest address. */
   uint32_t helper;  /**< Address of the helper that can do any access. */
   uint8_t kind;     /**< 0 integer load, 1 integer store, 2 scalar FP,
                      *   3 stfiwx, 4 quantized load or store whose helper is
                      *   @ref wii_recomp_execute. */
   uint8_t size;     /**< Bytes: 1, 2, 4, or 8 for lfd and stfd. */
   uint8_t fp_kind;  /**< For FP: 0 lfs, 2 lfd, 4 stfs, 6 stfd. */
   bool sign_extend;
   bool indexed;     /**< The address is RA+RB, not RA+displacement. */
   bool update;      /**< RA receives the address. */
   bool own_index;   /**< An indexed update form that loads its own index. */
} wii_recomp_access;

/** @brief The helper call of an inline access, emitted after the block. */
typedef struct wii_recomp_slow_path
{
   wii_recomp_access access;
   size_t branch; /**< Word index of the branch that leaves the fast path. */
   size_t resume; /**< Word index to continue at. */
   /** Further branches that leave the fast path the same way. */
   size_t guards[2];
   uint8_t guard_count; /**< Number of entries in ::guards. */
   bool fp_live;  /**< The host FPSCR holds the guest's at that point. */
   wii_recomp_cache at_branch; /**< Register cache when leaving. */
   wii_recomp_cache at_resume; /**< Register cache ::resume expects. */
} wii_recomp_slow_path;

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
   size_t exit_fixups[WII_RECOMP_MAX_BLOCK + 1u + 2u * WII_RECOMP_MAX_EXITS];
   /** Number of entries in ::exit_fixups. */
   unsigned exit_fixup_count;
   /** Inline accesses whose helper call is still to be emitted. */
   wii_recomp_slow_path slow[WII_RECOMP_MAX_BLOCK + 1u]; /* and MSR[FP] */
   /** Number of entries in ::slow. */
   unsigned slow_count;
   /** While emitting: the host FPSCR holds the guest's. */
   bool fp_live;
   /** While emitting: ::wii_recomp_ops.native_fp. */
   uint32_t native_fp;
   /** While emitting: ::wii_recomp_ops.optimise. */
   uint32_t optimise;
   /** The jump table of the block being emitted, from ::wii_recomp_ops. */
   uint32_t jump_table;
   /** While emitting: the register cache, and when each entry was used. */
   wii_recomp_cache cache;
   uint32_t cache_used[WII_RECOMP_CACHE_REGS];
   uint32_t cache_clock;
   /** While emitting: no new registers may be cached (code around calls). */
   bool cache_frozen;
   /** While emitting: the guest CR field whose LT, GT and EQ bits host CR0
    *  holds, or -1. */
   int cr0_field;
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
 * caller. Guest state is complete in the context at every helper call, at a
 * fault and at every return; with ::WII_RECOMP_OPT_REGS it may lag behind in
 * host registers between instructions.
 *
 * Block chaining: after the prologue (at ::wii_recomp_emitter.chain_entry)
 * the block increments ::wii_recomp_emitter.run_counter if set and
 * subtracts its instruction count from `cpu->recomp_budget`. Each direct
 * exit (branch, conditional branch, fall-through) then checks the budget:
 * while it is positive the exit's chain slot runs, which is a jump to the
 * next block's chain entry once linked (@ref wii_recomp_link_word) and the
 * return path until then. With ::WII_RECOMP_OPT_JUMPS an indirect branch
 * looks its target up in ::wii_recomp_ops.jump_table under the same
 * condition, and returns when it is not there. Blocks emitted with the same
 * ::wii_recomp_ops.optimise share one stack frame layout, so a chained block
 * returns to the dispatcher with the first block's frame.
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

/** @brief Empty a jump table of ::WII_RECOMP_JUMP_SLOTS slots. */
void
wii_recomp_jump_table_clear(wii_recomp_jump *table);

/** @brief The jump table slot for the guest address @p pc. */
unsigned
wii_recomp_jump_slot(uint32_t pc);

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
