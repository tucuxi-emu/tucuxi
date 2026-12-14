/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include "wii/irq.h"

WII_TEST(irq_mask_and_pending)
{
   wii_irq irq;
   wii_irq_init(&irq);

   WII_CHECK(!wii_irq_pending(&irq));
   wii_irq_raise(&irq, WII_IRQ_PI_ACR);
   WII_CHECK(!wii_irq_pending(&irq));

   irq.mask = WII_IRQ_PI_ACR;
   WII_CHECK(wii_irq_pending(&irq));

   wii_irq_clear(&irq, WII_IRQ_PI_ACR);
   WII_CHECK(!wii_irq_pending(&irq));
}

WII_TEST(irq_mmio_w1c_and_mask)
{
   wii_irq irq;
   wii_irq_init(&irq);

   uint32_t value = WII_IRQ_PI_ACR;
   WII_CHECK(wii_irq_mmio(&irq, WII_IRQ_MASK, 4, true, &value));
   WII_CHECK_U32(irq.mask, WII_IRQ_PI_ACR);

   value = WII_IRQ_PI_ACR;
   WII_CHECK(wii_irq_mmio(&irq, WII_IRQ_FLAG, 4, true, &value));
   WII_CHECK_U32(irq.flags, 0u);

   irq.flags = WII_IRQ_PI_ACR;
   value = 0;
   WII_CHECK(wii_irq_mmio(&irq, WII_IRQ_FLAG, 4, false, &value));
   WII_CHECK_U32(value, WII_IRQ_PI_ACR);
}
