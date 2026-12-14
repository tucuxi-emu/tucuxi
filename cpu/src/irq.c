/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/irq.h"

#include <string.h>

void
wii_irq_init(wii_irq *irq)
{
   if (irq) {
      memset(irq, 0, sizeof(*irq));
   }
}

void
wii_irq_raise(wii_irq *irq, uint32_t bits)
{
   if (irq) {
      irq->flags |= bits;
      irq->raise_count++;
   }
}

void
wii_irq_clear(wii_irq *irq, uint32_t bits)
{
   if (irq) {
      irq->flags &= ~bits;
      irq->clear_count++;
   }
}

bool
wii_irq_pending(const wii_irq *irq)
{
   return irq && (irq->flags & irq->mask) != 0;
}

bool
wii_irq_mmio(void *ctx, uint32_t address, unsigned size, bool write, uint32_t *value)
{
   wii_irq *irq = ctx;

   if (!irq || !value || size != 4 ||
       (address != WII_IRQ_FLAG && address != WII_IRQ_MASK)) {
      return false;
   }

   if (write) {
      if (address == WII_IRQ_FLAG) {
         irq->flags &= ~*value;
      } else {
         irq->mask = *value;
      }
      return true;
   }

   *value = (address == WII_IRQ_FLAG) ? irq->flags : irq->mask;
   return true;
}
