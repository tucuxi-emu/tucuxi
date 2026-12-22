/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The tick gate (wii_ios_tick_if_due): a skipped tick must be one that would
 * have changed nothing. */
#include "test.h"

#include <stdlib.h>
#include <string.h>

#include "wii/ios.h"

#define VI_DCR_REG   (WII_VI_BASE + 0x02u)
#define VI_DI0_REG   (WII_VI_BASE + 0x30u)
#define DSP_AI_LEN   (WII_DSP_BASE + 0x36u)
#define DSP_CSR_REG  (WII_DSP_BASE + 0x0Au)
#define IPC_PPCMSG   (WII_IPC_BASE + 0u)
#define IPC_PPCCTRL  (WII_IPC_BASE + 4u)
#define REQUEST      0x90001000u

typedef struct gate_machine
{
   uint8_t *mem1;
   uint8_t *mem2;
   wii_memory memory;
   wii_ios ios;
   wii_irq irq;
   wii_vi vi;
   wii_dsp dsp;
   uint64_t tb;
} gate_machine;

static void
machine_init(gate_machine *m)
{
   memset(m, 0, sizeof(*m));
   m->mem1 = calloc(1, 0x100000);
   m->mem2 = calloc(1, 0x100000);
   WII_CHECK(m->mem1 && m->mem2);
   WII_CHECK(wii_memory_init(&m->memory, m->mem1, 0x100000, m->mem2, 0x100000));
   WII_CHECK(wii_ios_init(&m->ios, &m->memory));
   wii_irq_init(&m->irq);
   wii_ios_attach_irq(&m->ios, &m->irq);
   wii_vi_init(&m->vi, &m->irq, &m->tb);
   wii_ios_attach_vi(&m->ios, &m->vi);
   wii_dsp_init(&m->dsp);
   wii_dsp_attach(&m->dsp, &m->irq, &m->tb);
   wii_ios_attach_dsp(&m->ios, &m->dsp);
   wii_ios_attach_timebase(&m->ios, &m->tb);
}

static void
machine_free(gate_machine *m)
{
   free(m->mem1);
   free(m->mem2);
}

/* IOS_Open of a path that does not exist: one reply, after the latency. */
static void
send_open(gate_machine *m)
{
   static const char path[] = "/dev/none";
   for (unsigned i = 0; i < sizeof(path); i++) {
      WII_CHECK(wii_mem_write(&m->memory, 0x90002000u + i, 1, (uint8_t) path[i]));
   }
   WII_CHECK(wii_mem_write(&m->memory, REQUEST, 4, 1u));
   WII_CHECK(wii_mem_write(&m->memory, REQUEST + 12u, 4, 0x10002000u));
   WII_CHECK(wii_mem_write(&m->memory, REQUEST + 16u, 4, 0u));
   WII_CHECK(wii_mem_write(&m->memory, IPC_PPCMSG, 4, 0x10001000u));
   WII_CHECK(wii_mem_write(&m->memory, IPC_PPCCTRL, 4, 1u));
}

WII_TEST(tick_gate_waits_for_the_reply_deadline)
{
   gate_machine m;
   machine_init(&m);
   send_open(&m);
   wii_ios_tick_if_due(&m.ios, false);
   const uint64_t runs = m.ios.tick_runs;
   WII_CHECK_U32(m.ios.reply_count, 1u);

   m.tb = WII_IOS_REPLY_LATENCY - 1u;
   wii_ios_tick_if_due(&m.ios, false);
   WII_CHECK(m.ios.tick_runs == runs);
   m.tb = WII_IOS_REPLY_LATENCY;
   wii_ios_tick_if_due(&m.ios, false);
   WII_CHECK(m.ios.tick_runs == runs + 1u);
   WII_CHECK_U32(m.ios.reply_count, 0u);
   WII_CHECK((m.irq.flags & WII_IRQ_PI_ACR) != 0);
   machine_free(&m);
}

WII_TEST(tick_gate_runs_after_register_accesses_but_not_gx_pipe_writes)
{
   gate_machine m;
   uint32_t value = 0;
   machine_init(&m);
   wii_ios_tick_if_due(&m.ios, false);
   WII_CHECK(!wii_ios_tick_due(&m.ios, false));

   m.memory.permissive_mmio = true;
   (void) wii_mem_write(&m.memory, 0xCC008000u, 4, 0x61000000u);
   (void) wii_mem_write(&m.memory, 0xCC008000u, 1, 0x61u);
   WII_CHECK(!wii_ios_tick_due(&m.ios, false));

   WII_CHECK(wii_mem_read(&m.memory, IPC_PPCCTRL, 4, &value));
   WII_CHECK(wii_ios_tick_due(&m.ios, false));
   wii_ios_tick_if_due(&m.ios, false);
   WII_CHECK(!wii_ios_tick_due(&m.ios, false));

   WII_CHECK(wii_mem_write(&m.memory, WII_IRQ_MASK, 4, 0u));
   WII_CHECK(wii_ios_tick_due(&m.ios, false));
   machine_free(&m);
}

WII_TEST(tick_gate_runs_when_the_handler_state_or_timebase_changes)
{
   gate_machine m;
   machine_init(&m);
   m.tb = 1000000u;
   wii_ios_tick_if_due(&m.ios, true);
   WII_CHECK(!wii_ios_tick_due(&m.ios, true));
   WII_CHECK(wii_ios_tick_due(&m.ios, false));

   /* Nothing is scheduled: the cap still runs it. */
   m.tb += WII_IOS_TICK_MAX_SPAN - 1u;
   WII_CHECK(!wii_ios_tick_due(&m.ios, true));
   m.tb += 1u;
   WII_CHECK(wii_ios_tick_due(&m.ios, true));

   /* A guest that sets its timebase back does not stall the devices. */
   m.tb = 10u;
   WII_CHECK(wii_ios_tick_due(&m.ios, true));
   machine_free(&m);
}

/* One step of the script both machines run; returns after their ticks. */
static void
guest_step(gate_machine *m, unsigned step)
{
   uint32_t value = 0;

   if (step == 1u) {
      WII_CHECK(wii_mem_write(&m->memory, VI_DI0_REG, 4, 0x10000000u | (100u << 16) | 1u));
      WII_CHECK(wii_mem_write(&m->memory, VI_DCR_REG, 2, 1u));
      WII_CHECK(wii_mem_write(&m->memory, DSP_CSR_REG, 2, 0x0010u));
      WII_CHECK(wii_mem_write(&m->memory, DSP_AI_LEN, 2, 0x8000u | 40u));
   }
   if (step % 911u == 5u && m->ios.reply_count == 0 && !m->ios.reply_unread) {
      send_open(m);
   }
   /* The reply handler: take it, then acknowledge (ACR). */
   if (step % 97u == 0u && m->ios.reply_unread) {
      WII_CHECK(wii_mem_read(&m->memory, IPC_PPCCTRL, 4, &value));
      WII_CHECK(wii_mem_write(&m->memory, IPC_PPCCTRL, 4, 0x34u));
      WII_CHECK(wii_mem_write(&m->memory, 0xCD000030u, 4, 0x40000000u));
   }
   if (step % 131u == 0u && (m->ios.ppcctrl & 0x02u) != 0) {
      WII_CHECK(wii_mem_write(&m->memory, IPC_PPCCTRL, 4, 0x32u));
   }
   /* The retrace and audio handlers. */
   if (step % 53u == 0u && (m->vi.regs[0x18] & 0x8000u) != 0) {
      WII_CHECK(wii_mem_write(&m->memory, VI_DI0_REG, 2, 0x1000u | 100u));
   }
   if (step % 61u == 0u) {
      WII_CHECK(wii_mem_write(&m->memory, DSP_CSR_REG, 2, 0x0018u));
   }
}

WII_TEST(tick_gate_matches_ticking_every_time)
{
   gate_machine plain;
   gate_machine gated;
   unsigned differences = 0;
   machine_init(&plain);
   machine_init(&gated);

   for (unsigned step = 1; step <= 100000u && differences == 0; step++) {
      /* A chain or so of timebase; in an interrupt handler now and then. */
      const bool irq_active = step % 700u < 90u;
      plain.tb += 251u;
      gated.tb += 251u;
      guest_step(&plain, step);
      guest_step(&gated, step);
      wii_ios_set_irq_active(&plain.ios, irq_active);
      wii_ios_tick(&plain.ios);
      wii_ios_tick_if_due(&gated.ios, irq_active);

      differences += plain.irq.flags != gated.irq.flags;
      differences += plain.irq.raise_count != gated.irq.raise_count;
      differences += plain.ios.ppcctrl != gated.ios.ppcctrl;
      differences += plain.ios.armmsg != gated.ios.armmsg;
      differences += plain.ios.reply_count != gated.ios.reply_count;
      differences += plain.ios.ack_pending != gated.ios.ack_pending;
      differences += plain.vi.interrupts != gated.vi.interrupts;
      differences += plain.dsp.audio_block_end != gated.dsp.audio_block_end;
      differences += memcmp(plain.dsp.regs, gated.dsp.regs, sizeof(plain.dsp.regs)) != 0;
   }
   WII_CHECK_U32(differences, 0u);
   /* The script did reach every source of work. */
   WII_CHECK(gated.ios.request_count > 50u);
   WII_CHECK(gated.vi.interrupts > 8u);
   WII_CHECK(gated.irq.raise_count > 200u);
   WII_CHECK(gated.ios.tick_runs * 5u < gated.ios.tick_checks);
   machine_free(&plain);
   machine_free(&gated);
}
