/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Serial interface with no devices. Register offsets and bit positions are
 * written from the hardware layout (YAGCD, Dolphin's SI description), not
 * from si.c. */
#include "test.h"

#include <stdlib.h>

#include "wii/ios.h"
#include "wii/irq.h"
#include "wii/si.h"

#define SI_C0OUTBUF  0xCD006400u
#define SI_C1INBUFH  0xCD006410u
#define SI_POLL      0xCD006430u
#define SI_COMCSR    0xCD006434u
#define SI_SR        0xCD006438u
#define SI_BUFFER    0xCD006480u

#define TSTART     0x00000001u
#define TCINTMSK   0x40000000u
#define TCINT      0x80000000u
#define COMERR     0x20000000u
#define NOREP1     0x00080000u /* SISR bit 19 */
#define PI_SI      0x00000008u /* PI cause bit 3 */

static uint32_t
si_read(wii_si *si, uint32_t address)
{
   uint32_t value = 0xDEADBEEFu;
   WII_CHECK(wii_si_mmio(si, address, 4, false, &value));
   return value;
}

static void
si_write(wii_si *si, uint32_t address, uint32_t value)
{
   WII_CHECK(wii_si_mmio(si, address, 4, true, &value));
}

/* What PADReset does for each port: the type command (0x00) in the I/O
 * buffer, then a 1-byte out, 3-byte in transfer on the channel with the
 * transfer-complete interrupt enabled. */
WII_TEST(si_transfer_to_an_empty_port_completes_with_no_response)
{
   wii_irq irq;
   wii_si si;
   wii_irq_init(&irq);
   irq.mask = PI_SI;
   wii_si_init(&si, &irq);

   si_write(&si, SI_BUFFER, 0x00000000u);
   const uint32_t command = TCINTMSK | (1u << 16) | (3u << 8) | (1u << 1) | TSTART;
   si_write(&si, SI_COMCSR, command);

   const uint32_t csr = si_read(&si, SI_COMCSR);
   WII_CHECK((csr & TSTART) == 0u);
   WII_CHECK((csr & TCINT) != 0u);
   WII_CHECK((csr & COMERR) != 0u);
   WII_CHECK_U32((csr >> 1) & 3u, 1u);
   WII_CHECK_U32(si_read(&si, SI_SR), NOREP1);
   WII_CHECK(wii_irq_pending(&irq));
   WII_CHECK_U32(si.transfers, 1u);

   /* The handler clears TCINT by writing it back, and the error by writing
    * its status bit. */
   si_write(&si, SI_COMCSR, csr);
   WII_CHECK((si_read(&si, SI_COMCSR) & TCINT) == 0u);
   WII_CHECK(!wii_irq_pending(&irq));
   si_write(&si, SI_SR, NOREP1);
   WII_CHECK_U32(si_read(&si, SI_SR), 0u);

   /* The next transfer starts with COMERR clear and sets it again. */
   si_write(&si, SI_COMCSR, (si_read(&si, SI_COMCSR) & ~TCINT) | TSTART);
   WII_CHECK((si_read(&si, SI_COMCSR) & COMERR) != 0u);
}

WII_TEST(si_transfer_without_the_interrupt_enable_only_latches_tcint)
{
   wii_irq irq;
   wii_si si;
   wii_irq_init(&irq);
   irq.mask = PI_SI;
   wii_si_init(&si, &irq);

   si_write(&si, SI_COMCSR, TSTART);
   WII_CHECK((si_read(&si, SI_COMCSR) & TCINT) != 0u);
   WII_CHECK(!wii_irq_pending(&irq));

   /* Enabling it with TCINT latched raises the interrupt. */
   si_write(&si, SI_COMCSR, TCINTMSK);
   WII_CHECK(wii_irq_pending(&irq));
}

WII_TEST(si_registers_and_buffer_hold_their_values)
{
   wii_si si;
   wii_si_init(&si, NULL);

   si_write(&si, SI_C0OUTBUF, 0x00400300u);
   WII_CHECK_U32(si_read(&si, SI_C0OUTBUF), 0x00400300u);
   si_write(&si, SI_POLL, 0x00F70200u);
   WII_CHECK_U32(si_read(&si, SI_POLL), 0x00F70200u);
   /* An empty port's poll fails. */
   WII_CHECK((si_read(&si, SI_C1INBUFH) & 0x80000000u) != 0u);

   uint32_t value = 0x12u;
   WII_CHECK(wii_si_mmio(&si, SI_BUFFER + 1u, 1, true, &value));
   value = 0x3456u;
   WII_CHECK(wii_si_mmio(&si, SI_BUFFER + 2u, 2, true, &value));
   WII_CHECK_U32(si_read(&si, SI_BUFFER), 0x00123456u);
   value = 0;
   WII_CHECK(!wii_si_mmio(&si, SI_BUFFER + 0x7Eu, 4, false, &value));
   WII_CHECK(!wii_si_mmio(&si, SI_COMCSR, 2, false, &value));
}

/* IOS routes the SI window to the attached model. */
WII_TEST(si_is_reached_through_the_guest_memory_map)
{
   uint8_t *mem1 = calloc(1, 0x100000);
   uint8_t *mem2 = calloc(1, 0x100000);
   wii_memory memory;
   wii_ios ios;
   wii_irq irq;
   wii_si si;
   WII_CHECK(mem1 != NULL && mem2 != NULL);
   WII_CHECK(wii_memory_init(&memory, mem1, 0x100000, mem2, 0x100000));
   WII_CHECK(wii_ios_init(&ios, &memory));
   wii_irq_init(&irq);
   wii_si_init(&si, &irq);
   wii_ios_attach_irq(&ios, &irq);
   wii_ios_attach_si(&ios, &si);

   WII_CHECK(wii_mem_write(&memory, SI_COMCSR, 4, TSTART));
   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&memory, SI_SR, 4, &value));
   WII_CHECK_U32(value, 0x08000000u); /* NOREP0 */

   free(mem1);
   free(mem2);
}
