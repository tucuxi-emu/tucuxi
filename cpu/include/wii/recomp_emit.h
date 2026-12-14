/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file recomp_emit.h
 * @brief Emit Espresso code for integer basic blocks.
 *
 * @defgroup wii_recomp_emit Recompiler emitter
 * @{
 *
 * This is stage (c) of ADR 0008: translate a discovered block of integer
 * instructions into a host function with the signature
 * `void (*)(wii_cpu *cpu)`. Guest GPRs stay in `cpu->gpr[]` for this stage, so
 * every guest operation is a short load/operate/store sequence against a
 * context pointer in host `r31`. That is slower than pinning guest registers,
 * but it is easy to verify and it removes fetch, decode and dispatch.
 *
 * Supported instructions are the non-record integer ALU set, compares,
 * `mfcr`/`mtcrf`, `b`, `bl`, `bc`, `bdnz`, `bdz` and `blr`. Memory, other
 * conditional branches, system and floating-point instructions return false;
 * the caller must fall back to the interpreter for those blocks. The emitter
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
#define WII_RECOMP_MAX_CODE_WORDS (WII_RECOMP_MAX_BLOCK * 16u + 64u)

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
 * caller. It never calls another function, so the guest register state is
 * complete at every return.
 *
 * On failure the emitter restores ::wii_recomp_emitter.count, leaving the
 * buffer as it was. ::wii_recomp_emitter.overflow is set when the failure was
 * a full buffer; a false return with `overflow == false` means the block
 * contains an instruction or exit this emitter does not support.
 *
 * @param emitter Emitter and destination buffer.
 * @param block   Block discovered by @ref wii_recomp_discover.
 *
 * @return true if the whole block was emitted, false otherwise.
 */
bool
wii_recomp_emit_block(wii_recomp_emitter *emitter,
                      const wii_recomp_block *block);

#ifdef __cplusplus
}
#endif

/** @} */
