/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file recomp_mem.h
 * @brief Memory helpers called by recompiled blocks.
 *
 * @defgroup wii_recomp_mem Recompiler memory helpers
 * @{
 *
 * Generated code does not inline guest address translation yet. A load or
 * store first writes the guest PC to the context, then calls one of these
 * helpers with the context, address and access arguments. The helper uses
 * @ref wii_cpu_read_memory / @ref wii_cpu_write_memory, so a fault becomes a
 * precise guest DSI (or a halt in harness mode) and the generated block exits
 * without applying the update form.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "wii/cpu.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Load guest memory into a GPR.
 *
 * @param cpu         Guest CPU.
 * @param address     Guest address.
 * @param size        Access size in bytes (1, 2 or 4).
 * @param sign_extend True to sign-extend a 1- or 2-byte value.
 * @param reg         Destination GPR number.
 *
 * @return true on success, false after a guest fault.
 */
bool
wii_recomp_load(wii_cpu *cpu,
                uint32_t address,
                unsigned size,
                bool sign_extend,
                unsigned reg);

/**
 * @brief Store a value to guest memory.
 *
 * @param cpu     Guest CPU.
 * @param address Guest address.
 * @param size    Access size in bytes (1, 2 or 4).
 * @param value   Value to store.
 *
 * @return true on success, false after a guest fault.
 */
bool
wii_recomp_store(wii_cpu *cpu,
                 uint32_t address,
                 unsigned size,
                 uint32_t value);

/**
 * @brief Floating-point load or store for a recompiled block.
 *
 * Calls @ref wii_cpu_fp_memory, so the single/double conversions are the
 * interpreter's own. The block computes the address and applies the update
 * form after a successful call.
 *
 * @param cpu     Guest CPU.
 * @param address Guest address.
 * @param kind    0 lfs, 2 lfd, 4 stfs, 6 stfd.
 * @param fr      FPR number.
 *
 * @return true on success, false after a guest fault.
 */
bool
wii_recomp_fp(wii_cpu *cpu, uint32_t address, unsigned kind, unsigned fr);

/**
 * @brief Run one guest instruction with the interpreter from inside a block.
 *
 * Generated code calls this for every instruction it does not emit natively:
 * floating point, paired singles, record forms, string and multiple moves,
 * SPR access and the rest. It sets `cpu->pc` to @p pc and calls
 * @ref wii_cpu_execute, so the instruction has exactly the interpreter's
 * semantics. Timing is not advanced; the dispatcher does that per block.
 *
 * @param cpu         Guest CPU.
 * @param pc          Guest address of @p instruction.
 * @param instruction Guest instruction word.
 *
 * @return true if execution continues at `pc + 4`; false if the
 *         instruction branched, raised a guest exception or halted the CPU,
 *         in which case the block must return with `cpu->pc` as it is.
 */
bool
wii_recomp_execute(wii_cpu *cpu, uint32_t pc, uint32_t instruction);

#ifdef __cplusplus
}
#endif

/** @} */
