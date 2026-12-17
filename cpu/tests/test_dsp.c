/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include "wii/dsp.h"

WII_TEST(dsp_csr_reports_arint)
{
   wii_dsp dsp;
   wii_dsp_init(&dsp);

   uint32_t value = 0;
   WII_CHECK(wii_dsp_mmio(&dsp, WII_DSP_BASE + WII_DSP_CSR_OFFSET, 2, false, &value));
   WII_CHECK((value & WII_DSP_CSR_ARINT) != 0);
   WII_CHECK((value & WII_DSP_CSR_RESET) == 0);

   value = 0x08ACu | WII_DSP_CSR_RESET;
   WII_CHECK(wii_dsp_mmio(&dsp, WII_DSP_BASE + WII_DSP_CSR_OFFSET, 2, true, &value));
   value = 0;
   WII_CHECK(wii_dsp_mmio(&dsp, WII_DSP_BASE + WII_DSP_CSR_OFFSET, 2, false, &value));
   WII_CHECK((value & WII_DSP_CSR_RESET) == 0);
}

WII_TEST(dsp_status_and_word_access)
{
   wii_dsp dsp;
   wii_dsp_init(&dsp);

   uint32_t value = 0;
   WII_CHECK(wii_dsp_mmio(&dsp, WII_DSP_BASE + 4u, 2, false, &value));
   WII_CHECK((value & 0x8000u) == 0);

   value = 0x08ACu; /* assert HALT */
   WII_CHECK(wii_dsp_mmio(&dsp, WII_DSP_BASE + WII_DSP_CSR_OFFSET, 2, true, &value));
   value = 0x08A8u; /* clear HALT */
   WII_CHECK(wii_dsp_mmio(&dsp, WII_DSP_BASE + WII_DSP_CSR_OFFSET, 2, true, &value));
   WII_CHECK(wii_dsp_mmio(&dsp, WII_DSP_BASE + 4u, 2, false, &value));
   WII_CHECK((value & 0x8000u) != 0);

   value = 0x01000020u;
   WII_CHECK(wii_dsp_mmio(&dsp, WII_DSP_BASE + 0x20u, 4, true, &value));
   value = 0;
   WII_CHECK(wii_dsp_mmio(&dsp, WII_DSP_BASE + 0x20u, 4, false, &value));
   WII_CHECK_U32(value, 0x01000020u);
}

/* DSP high-level emulation. The mailbox protocol follows libogc's dsp.c
 * (__dsp_boottask: the ROM's 0x80F3xxxx upload mails) and Dolphin's DSP HLE
 * (the ROM and init-code greetings, the AX mails). DSPCSR bits: RES 0x001,
 * HALT 0x004, DSPINT 0x080 (write 1 to clear), DSPINTMSK 0x100, DSPINIT
 * 0x800. The PI DSP interrupt is cause bit 6. */
#include "wii/irq.h"

#define CSR       (WII_DSP_BASE + 0x0Au)
#define TO_DSP_H  (WII_DSP_BASE + 0x00u)
#define TO_DSP_L  (WII_DSP_BASE + 0x02u)
#define TO_CPU_H  (WII_DSP_BASE + 0x04u)
#define TO_CPU_L  (WII_DSP_BASE + 0x06u)
#define PI_DSP    (1u << 6)
#define CSR_DSPINT 0x0080u

static uint32_t
dsp_read16(wii_dsp *dsp, uint32_t address)
{
   uint32_t value = 0;
   WII_CHECK(wii_dsp_mmio(dsp, address, 2, false, &value));
   return value;
}

static void
dsp_write16(wii_dsp *dsp, uint32_t address, uint32_t value)
{
   WII_CHECK(wii_dsp_mmio(dsp, address, 2, true, &value));
}

/* DSPCheckMailFromDSP / DSPReadMailFromDSP: 0 when no mail waits. */
static uint32_t
mail_from_dsp(wii_dsp *dsp)
{
   const uint32_t high = dsp_read16(dsp, TO_CPU_H);
   if (!(high & 0x8000u)) {
      return 0;
   }
   return (high << 16) | dsp_read16(dsp, TO_CPU_L);
}

static void
mail_to_dsp(wii_dsp *dsp, uint32_t mail)
{
   dsp_write16(dsp, TO_DSP_H, mail >> 16);
   dsp_write16(dsp, TO_DSP_L, mail & 0xFFFFu);
   /* DSPCheckMailToDSP: the DSP has taken it. */
   WII_CHECK_U32(dsp_read16(dsp, TO_DSP_H) & 0x8000u, 0u);
}

/* What the SDK's __DSP_boot_task does after a reset. */
static void
boot_microcode(wii_dsp *dsp)
{
   dsp_write16(dsp, CSR, 0x08ADu); /* reset, halt */
   dsp_write16(dsp, CSR, 0x0914u); /* DSPINTMSK, halted */
   dsp_write16(dsp, CSR, 0x0910u); /* release HALT */
   WII_CHECK_U32(mail_from_dsp(dsp), 0x8071FEEDu);
   WII_CHECK_U32(mail_from_dsp(dsp), 0u);

   const uint32_t upload[] = { 0x80F3A001u, 0x00010000u, 0x80F3C002u, 0x00000000u,
                               0x80F3A002u, 0x00001F00u, 0x80F3B002u, 0x00000000u,
                               0x80F3D001u, 0x00000010u };
   for (unsigned i = 0; i < sizeof(upload) / sizeof(upload[0]); i++) {
      mail_to_dsp(dsp, upload[i]);
   }
}

WII_TEST(dsp_rom_boots_a_microcode_that_greets_with_an_interrupt)
{
   uint64_t tb = 0;
   wii_irq irq;
   wii_dsp dsp;
   wii_irq_init(&irq);
   irq.mask = PI_DSP;
   wii_dsp_init(&dsp);
   wii_dsp_attach(&dsp, &irq, &tb);

   boot_microcode(&dsp);
   WII_CHECK(wii_irq_pending(&irq));
   WII_CHECK((dsp_read16(&dsp, CSR) & CSR_DSPINT) != 0u);
   WII_CHECK_U32(mail_from_dsp(&dsp), 0xDCD10000u); /* AX: DSP_INIT */

   /* Writing DSPINT clears it and the interrupt. */
   dsp_write16(&dsp, CSR, 0x0910u | CSR_DSPINT);
   WII_CHECK((dsp_read16(&dsp, CSR) & CSR_DSPINT) == 0u);
   WII_CHECK(!wii_irq_pending(&irq));
}

WII_TEST(dsp_ax_answers_resume_and_yields_after_a_command_list)
{
   uint64_t tb = 0;
   wii_irq irq;
   wii_dsp dsp;
   wii_irq_init(&irq);
   irq.mask = PI_DSP;
   wii_dsp_init(&dsp);
   wii_dsp_attach(&dsp, &irq, &tb);
   boot_microcode(&dsp);
   WII_CHECK_U32(mail_from_dsp(&dsp), 0xDCD10000u);
   dsp_write16(&dsp, CSR, 0x0910u | CSR_DSPINT);

   mail_to_dsp(&dsp, 0xCDD10000u); /* resume */
   WII_CHECK_U32(mail_from_dsp(&dsp), 0xDCD10001u);
   dsp_write16(&dsp, CSR, 0x0910u | CSR_DSPINT);

   /* A command list: the yield comes some time later, with an interrupt. */
   mail_to_dsp(&dsp, 0xBABE0040u);
   mail_to_dsp(&dsp, 0x80400000u);
   wii_dsp_tick(&dsp);
   WII_CHECK_U32(mail_from_dsp(&dsp), 0u);
   WII_CHECK(!wii_irq_pending(&irq));
   tb += 20000u;
   wii_dsp_tick(&dsp);
   WII_CHECK(wii_irq_pending(&irq));
   WII_CHECK_U32(mail_from_dsp(&dsp), 0xDCD10002u);

   /* The reset mail returns to the ROM, which greets again. */
   mail_to_dsp(&dsp, 0xCDD10002u);
   WII_CHECK_U32(mail_from_dsp(&dsp), 0x8071FEEDu);
}

/* __OSInitAudioSystem runs a small program with DSPINIT cleared. */
WII_TEST(dsp_init_code_greets_when_released)
{
   wii_dsp dsp;
   wii_dsp_init(&dsp);

   dsp_write16(&dsp, CSR, 0x08ACu); /* halted, DSPINIT set */
   dsp_write16(&dsp, CSR, 0x00ACu); /* DSPINIT cleared */
   WII_CHECK_U32(mail_from_dsp(&dsp), 0u);
   dsp_write16(&dsp, CSR, 0x00A8u); /* release HALT */
   WII_CHECK_U32(mail_from_dsp(&dsp), 0x80544348u);
}

/* Audio DMA (YAGCD: 0xCC005030/32 start address, 0xCC005036 length in
 * 32-byte blocks with enable in bit 15). Starting it raises AIDINT (DSPCSR
 * 0x08, mask 0x10), and it fires again as each block of 32 kHz stereo
 * 16-bit samples finishes: 12 blocks are 96 samples, 3 ms, 182250 ticks. */
WII_TEST(dsp_audio_dma_interrupts_once_per_block)
{
   uint64_t tb = 0;
   wii_irq irq;
   wii_dsp dsp;
   wii_irq_init(&irq);
   irq.mask = PI_DSP;
   wii_dsp_init(&dsp);
   wii_dsp_attach(&dsp, &irq, &tb);

   dsp_write16(&dsp, CSR, 0x0990u); /* DSPINTMSK, AIDINTMSK */
   dsp_write16(&dsp, WII_DSP_BASE + 0x30u, 0x8062u);
   dsp_write16(&dsp, WII_DSP_BASE + 0x32u, 0x58A0u);
   dsp_write16(&dsp, WII_DSP_BASE + 0x36u, 0x000Cu);
   WII_CHECK(!wii_irq_pending(&irq));
   dsp_write16(&dsp, WII_DSP_BASE + 0x36u, 0x800Cu);
   WII_CHECK(wii_irq_pending(&irq));
   WII_CHECK((dsp_read16(&dsp, CSR) & 0x08u) != 0u);

   dsp_write16(&dsp, CSR, 0x0990u | 0x08u); /* acknowledge AIDINT */
   WII_CHECK(!wii_irq_pending(&irq));
   tb += 182000u;
   wii_dsp_tick(&dsp);
   WII_CHECK(!wii_irq_pending(&irq));
   tb += 300u;
   wii_dsp_tick(&dsp);
   WII_CHECK(wii_irq_pending(&irq));

   /* Stopped, it stays quiet. */
   dsp_write16(&dsp, CSR, 0x0990u | 0x08u);
   dsp_write16(&dsp, WII_DSP_BASE + 0x36u, 0x000Cu);
   tb += 1000000u;
   wii_dsp_tick(&dsp);
   WII_CHECK(!wii_irq_pending(&irq));
}
