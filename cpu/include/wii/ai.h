/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file ai.h
 * @brief Audio interface placeholder: registers and the sample counter.
 *
 * @defgroup wii_ai Audio interface
 * @{
 *
 * The SDK starts audio by setting AICR[PSTAT] and waits for the sample
 * counter to move. This model keeps the registers at 0xCD006C00 and runs the
 * counter from the timebase while playing, at 48 kHz with AICR[AISFR] set,
 * else 32 kHz. It produces no sound and raises no interrupt: the AIIT match
 * interrupt (AICR AIINT/AIINTMSK) is stored but never fires.
 *
 * Registers (YAGCD, WiiBrew "Hardware/Audio Interface"):
 * - +0x00 AICR: PSTAT 0x01, AISFR 0x02, AIINTMSK 0x04, AIINT 0x08,
 *   AIINTVLD 0x10, SCRESET 0x20 (write 1: zero the counter), RATE 0x40.
 * - +0x04 AIVR (volume), +0x08 AISCNT (sample counter), +0x0C AIIT.
 */

#pragma once

#include "wii/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief AI register base. */
#define WII_AI_BASE 0xCD006C00u
/** @brief Size of the AI register window. */
#define WII_AI_SIZE 0x10u

/** @brief Audio interface state. */
typedef struct wii_ai
{
   /** The CPU's timebase (60.75 MHz); not owned. */
   const uint64_t *tb;
   /** AICR, without SCRESET (it reads back 0). */
   uint32_t control;
   /** AIVR. */
   uint32_t volume;
   /** AIIT. */
   uint32_t interrupt_timing;
   /** Sample count when playback last started or the counter was reset. */
   uint32_t count_base;
   /** Timebase at that moment. */
   uint64_t start_tb;
} wii_ai;

/** @brief Reset the registers; @p tb is the CPU's timebase (`&cpu->tb`). */
void
wii_ai_init(wii_ai *ai, const uint64_t *tb);

/** @brief MMIO hook for the AI registers (32-bit accesses). */
bool
wii_ai_mmio(void *ctx, uint32_t address, unsigned size, bool write, uint32_t *value);

#ifdef __cplusplus
}
#endif

/** @} */
