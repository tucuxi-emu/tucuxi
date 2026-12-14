/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file irq.h
 * @brief PPC interrupt controller subset.
 *
 * @defgroup wii_irq Interrupts
 * @{
 *
 * Models the PPC IRQ flag and mask registers at 0xCC003000/0xCC003004. Bits
 * follow the PI cause layout; the IPC/ACR line is bit 14. Flags are
 * write-one-to-clear.
 */

#pragma once

#include "wii/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief PPC IRQ flag register. */
#define WII_IRQ_FLAG 0xCC003000u
/** @brief PPC IRQ mask register. */
#define WII_IRQ_MASK 0xCC003004u
/** @brief PI cause bit for the IPC/ACR interrupt. */
#define WII_IRQ_PI_ACR (1u << 14)

/** @brief Interrupt controller state. */
typedef struct wii_irq
{
   /** Raw pending flags. */
   uint32_t flags;
   /** Enabled bits. */
   uint32_t mask;
   /** Number of raise calls (diagnostic). */
   uint32_t raise_count;
   /** Number of clear calls (diagnostic). */
   uint32_t clear_count;
} wii_irq;

/** @brief Reset flags and mask to zero. */
void
wii_irq_init(wii_irq *irq);

/** @brief Mark one or more cause bits pending. */
void
wii_irq_raise(wii_irq *irq, uint32_t bits);

/** @brief Clear one or more pending bits without touching the mask. */
void
wii_irq_clear(wii_irq *irq, uint32_t bits);

/** @brief True when any pending bit is enabled. */
bool
wii_irq_pending(const wii_irq *irq);

/**
 * @brief MMIO hook for the flag and mask registers.
 *
 * Matches the `wii_mmio_fn` signature. Reads return flags/mask; writes to the
 * flag register clear the written bits (W1C); writes to the mask replace it.
 */
bool
wii_irq_mmio(void *ctx, uint32_t address, unsigned size, bool write, uint32_t *value);

#ifdef __cplusplus
}
#endif

/** @} */
