/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file dsp.h
 * @brief Minimal DSP/ARAM register model.
 *
 * @defgroup wii_dsp DSP registers
 * @{
 *
 * libogc's `__dsp_bootstrap` polls `DSPCSR` at 0xCC00500A for `ARINT` and
 * checks the DSP status register for readiness. This model stores the 16-bit
 * register file and reports a ready DSP with ARINT set; it does not execute
 * DSP microcode or move ARAM data yet.
 */

#pragma once

#include "wii/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief DSP register base. */
#define WII_DSP_BASE 0xCC005000u
/** @brief Size of the DSP register window. */
#define WII_DSP_SIZE 0x100u
/** @brief DSP control/status register offset (16-bit index 5). */
#define WII_DSP_CSR_OFFSET 0x0Au
/** @brief DSP ARINT bit. */
#define WII_DSP_CSR_ARINT 0x0020u
/** @brief DSP reset-in-progress bit. */
#define WII_DSP_CSR_RESET 0x0001u

/** @brief DSP register state. */
typedef struct wii_dsp
{
   /** 16-bit register file, indexed by halfword offset. */
   uint16_t regs[WII_DSP_SIZE / 2];
   /** True once the guest has asserted HALT. */
   bool halt_seen;
} wii_dsp;

/** @brief Reset the register file. */
void
wii_dsp_init(wii_dsp *dsp);

/**
 * @brief MMIO hook for the DSP register window.
 *
 * Matches the `wii_mmio_fn` signature. Supports 16- and 32-bit accesses.
 */
bool
wii_dsp_mmio(void *ctx, uint32_t address, unsigned size, bool write, uint32_t *value);

#ifdef __cplusplus
}
#endif

/** @} */
