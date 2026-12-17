/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file si.h
 * @brief Serial interface (GameCube controller ports) with nothing connected.
 *
 * @defgroup wii_si Serial interface
 * @{
 *
 * The SI drives the four GameCube controller ports. The SDK queries every
 * port at boot (PADInit/PADReset send a type command to each channel and
 * wait for the transfer-complete interrupt), so a guest hangs if transfers
 * never finish. A vWii has no ports, and this model has no devices: every
 * transfer completes at once with "no response" on its channel, which the
 * SDK reads as an empty port.
 *
 * Registers at 0xCD006400 (YAGCD and Dolphin's SI description):
 * - +0x00/+0x0C/+0x18/+0x24: SICnOUTBUF; +4 and +8 after each: SICnINBUFH/L.
 * - +0x30 SIPOLL, +0x34 SICOMCSR, +0x38 SISR, +0x3C SIEXILK.
 * - +0x80..+0xFF: the 128-byte I/O buffer used by SICOMCSR transfers.
 */

#pragma once

#include "wii/irq.h"
#include "wii/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief SI register base (Hollywood mirror). */
#define WII_SI_BASE 0xCD006400u
/** @brief Size of the SI window: registers and the I/O buffer. */
#define WII_SI_SIZE 0x100u
/** @brief SI channels (controller ports). */
#define WII_SI_CHANNELS 4u
/** @brief Size of the transfer I/O buffer at +0x80. */
#define WII_SI_BUFFER_SIZE 0x80u

/** @brief PI cause bit of the SI interrupt. */
#define WII_IRQ_PI_SI (1u << 3)

/** @name SICOMCSR bits
 *  @{ */
#define WII_SI_COMCSR_TSTART     (1u << 0)  /**< Start a transfer; reads 1 while busy. */
#define WII_SI_COMCSR_CHANNEL(v) (((v) >> 1) & 3u) /**< Channel of a transfer. */
#define WII_SI_COMCSR_RDSTINTMSK (1u << 27) /**< Read-status interrupt enable. */
#define WII_SI_COMCSR_RDSTINT    (1u << 28) /**< A polled input buffer was read. */
#define WII_SI_COMCSR_COMERR     (1u << 29) /**< The last transfer failed. */
#define WII_SI_COMCSR_TCINTMSK   (1u << 30) /**< Transfer-complete interrupt enable. */
#define WII_SI_COMCSR_TCINT      (1u << 31) /**< Transfer complete; write 1 to clear. */
/** @} */

/** @brief SISR "no response" bit of channel @p n (bits 27, 19, 11, 3). */
#define WII_SI_SR_NOREP(n) (1u << (27u - 8u * (n)))
/** @brief SISR error bits of channel @p n: under-, overrun, collision, no response. */
#define WII_SI_SR_ERRORS(n) (0xFu << (24u - 8u * (n)))
/** @brief SICnINBUFH: the channel's last poll failed. */
#define WII_SI_INBUFH_ERRSTAT (1u << 31)

/** @brief Serial interface state. */
typedef struct wii_si
{
   /** SICnOUTBUF. */
   uint32_t out[WII_SI_CHANNELS];
   /** SIPOLL. */
   uint32_t poll;
   /** SICOMCSR. */
   uint32_t comcsr;
   /** SISR. */
   uint32_t status;
   /** SIEXILK. */
   uint32_t exilk;
   /** The transfer I/O buffer. */
   uint8_t buffer[WII_SI_BUFFER_SIZE];
   /** Interrupt controller; not owned, may be NULL. */
   wii_irq *irq;
   /** Transfers started (diagnostic). */
   uint32_t transfers;
} wii_si;

/** @brief Reset the registers and attach the interrupt controller. */
void
wii_si_init(wii_si *si, wii_irq *irq);

/**
 * @brief MMIO hook for the SI window.
 *
 * Matches the `wii_mmio_fn` signature. Registers take 32-bit accesses; the
 * I/O buffer also takes 8- and 16-bit ones.
 */
bool
wii_si_mmio(void *ctx, uint32_t address, unsigned size, bool write, uint32_t *value);

#ifdef __cplusplus
}
#endif

/** @} */
