/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/si.h"

#include <string.h>

#define REG_POLL   0x30u
#define REG_COMCSR 0x34u
#define REG_SR     0x38u
#define REG_EXILK  0x3Cu
#define BUFFER     0x80u

/* SICOMCSR bits the guest sets directly: the interrupt enables, channel,
 * callback and command enables, input/output lengths and the channel
 * enable/number fields. TSTART starts a transfer, TCINT is cleared by
 * writing 1, and RDSTINT and COMERR report state. */
#define COMCSR_WRITABLE                                                          \
   (WII_SI_COMCSR_TCINTMSK | WII_SI_COMCSR_RDSTINTMSK | (7u << 24) |           \
    (0x7Fu << 16) | (0x7Fu << 8) | (3u << 6) | (3u << 1))

static void
update_irq(wii_si *si)
{
   const bool pending =
      ((si->comcsr & WII_SI_COMCSR_TCINT) && (si->comcsr & WII_SI_COMCSR_TCINTMSK)) ||
      ((si->comcsr & WII_SI_COMCSR_RDSTINT) && (si->comcsr & WII_SI_COMCSR_RDSTINTMSK));

   if (!si->irq) {
      return;
   }
   if (pending) {
      wii_irq_raise(si->irq, WII_IRQ_PI_SI);
   } else {
      wii_irq_clear(si->irq, WII_IRQ_PI_SI);
   }
}

/* No device answers on any channel: the transfer ends at once with a
 * no-response error on its channel. */
static void
run_transfer(wii_si *si)
{
   const unsigned channel = WII_SI_COMCSR_CHANNEL(si->comcsr);

   si->transfers++;
   si->status |= WII_SI_SR_NOREP(channel);
   si->comcsr |= WII_SI_COMCSR_COMERR | WII_SI_COMCSR_TCINT;
}

static void
write_comcsr(wii_si *si, uint32_t value)
{
   uint32_t next = (si->comcsr & ~COMCSR_WRITABLE) | (value & COMCSR_WRITABLE);

   if (value & WII_SI_COMCSR_TCINT) {
      next &= ~WII_SI_COMCSR_TCINT;
   }
   si->comcsr = next;
   if (value & WII_SI_COMCSR_TSTART) {
      si->comcsr &= ~WII_SI_COMCSR_COMERR;
      run_transfer(si);
   }
   update_irq(si);
}

static bool
buffer_access(wii_si *si, uint32_t offset, unsigned size, bool write, uint32_t *value)
{
   const uint32_t index = offset - BUFFER;

   if (index + size > WII_SI_BUFFER_SIZE) {
      return false;
   }
   if (write) {
      for (unsigned i = 0; i < size; i++) {
         si->buffer[index + i] = (uint8_t) (*value >> (8u * (size - 1u - i)));
      }
   } else {
      uint32_t result = 0;
      for (unsigned i = 0; i < size; i++) {
         result = (result << 8) | si->buffer[index + i];
      }
      *value = result;
   }
   return true;
}

void
wii_si_init(wii_si *si, wii_irq *irq)
{
   if (!si) {
      return;
   }
   memset(si, 0, sizeof(*si));
   si->irq = irq;
}

bool
wii_si_mmio(void *ctx, uint32_t address, unsigned size, bool write, uint32_t *value)
{
   wii_si *si = ctx;

   if (!si || !value || address < WII_SI_BASE || address >= WII_SI_BASE + WII_SI_SIZE) {
      return false;
   }
   const uint32_t offset = address - WII_SI_BASE;

   if (offset >= BUFFER) {
      return buffer_access(si, offset, size, write, value);
   }
   if (size != 4 || (offset & 3u) != 0) {
      return false;
   }

   if (offset < REG_POLL) {
      const unsigned channel = offset / 0x0Cu;
      const unsigned word = (offset % 0x0Cu) / 4u;
      if (word == 0) {
         if (write) {
            si->out[channel] = *value;
         } else {
            *value = si->out[channel];
         }
      } else if (!write) {
         /* Input buffers: nothing answers, so a poll would fail. */
         *value = word == 1 ? WII_SI_INBUFH_ERRSTAT : 0u;
      }
      return true;
   }

   switch (offset) {
   case REG_POLL:
      if (write) {
         si->poll = *value;
      } else {
         *value = si->poll;
      }
      return true;
   case REG_COMCSR:
      if (write) {
         write_comcsr(si, *value);
      } else {
         *value = si->comcsr;
      }
      return true;
   case REG_SR:
      if (write) {
         /* Error bits clear by writing 1; WR (bit 31) copies the output
          * buffers out and is done at once. */
         for (unsigned channel = 0; channel < WII_SI_CHANNELS; channel++) {
            si->status &= ~(*value & WII_SI_SR_ERRORS(channel));
         }
      } else {
         *value = si->status;
      }
      return true;
   case REG_EXILK:
      if (write) {
         si->exilk = *value;
      } else {
         *value = si->exilk;
      }
      return true;
   default:
      return false;
   }
}
