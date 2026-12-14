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

#ifdef __cplusplus
}
#endif

/** @} */
