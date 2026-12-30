/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <stdlib.h>
#include <string.h>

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
boot_microcode_image(wii_dsp *dsp, uint32_t address, uint32_t length)
{
   dsp_write16(dsp, CSR, 0x08ADu); /* reset, halt */
   dsp_write16(dsp, CSR, 0x0914u); /* DSPINTMSK, halted */
   dsp_write16(dsp, CSR, 0x0910u); /* release HALT */
   WII_CHECK_U32(mail_from_dsp(dsp), 0x8071FEEDu);
   WII_CHECK_U32(mail_from_dsp(dsp), 0u);

   const uint32_t upload[] = { 0x80F3A001u, address, 0x80F3C002u, 0x00000000u,
                               0x80F3A002u, length, 0x80F3B002u, 0x00000000u,
                               0x80F3D001u, 0x00000010u };
   for (unsigned i = 0; i < sizeof(upload) / sizeof(upload[0]); i++) {
      mail_to_dsp(dsp, upload[i]);
   }
}

static void
boot_microcode(wii_dsp *dsp)
{
   boot_microcode_image(dsp, 0x00010000u, 0x00001F00u);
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

/* AXWii command lists. The guest layout used by a new AXWii ucode is the full
 * parameter block without the per-millisecond update records, so fields from
 * word 58 on move down by five 16-bit words. */
typedef struct dsp_memory
{
   uint8_t *mem1;
   uint8_t *mem2;
   wii_memory memory;
} dsp_memory;

static bool
dsp_memory_setup(dsp_memory *setup)
{
   setup->mem1 = calloc(1, 0x100000);
   setup->mem2 = calloc(1, 0x100000);
   if (!setup->mem1 || !setup->mem2) {
      free(setup->mem1);
      free(setup->mem2);
      return false;
   }
   return wii_memory_init(&setup->memory, setup->mem1, 0x100000,
                          setup->mem2, 0x100000);
}

static void
dsp_memory_teardown(dsp_memory *setup)
{
   free(setup->mem1);
   free(setup->mem2);
}

static void
guest_write16(wii_memory *memory, uint32_t address, uint16_t value)
{
   WII_CHECK(wii_mem_write(memory, address, 2, value));
}

static uint16_t
guest_read16(wii_memory *memory, uint32_t address)
{
   uint32_t value = 0;
   WII_CHECK(wii_mem_read(memory, address, 2, &value));
   return (uint16_t) value;
}

static void
pb_set(uint16_t *guest_pb, unsigned full_offset, uint16_t value)
{
   /* New AXWii: no update records, so everything after word 53 moves down. */
   guest_pb[full_offset < 53u ? full_offset : full_offset - 5u] = value;
}

/* Build a one-voice frame and its command list. The audio address is in the
 * units the sample format uses: 16-bit words for PCM16, nibbles for ADPCM. */
static void
build_voice_frame(wii_memory *memory,
                  uint16_t *command_list,
                  unsigned *command_words,
                  uint16_t *guest_pb,
                  uint16_t format,
                  uint32_t audio_address,
                  uint32_t end_address,
                  uint16_t last_sample)
{
   const uint32_t setup_address = 0x90011000u;
   const uint32_t pb_address = 0x90012000u;
   const uint32_t surround_address = 0x90014000u;
   const uint32_t lr_address = 0x90015000u;

   for (unsigned i = 0; i < 60; i++) {
      guest_write16(memory, setup_address + i * 2u, 0);
   }

   memset(guest_pb, 0, WII_AX_WII_PB_WORDS * sizeof(guest_pb[0]));
   pb_set(guest_pb, WII_AX_WII_PB_SRC_TYPE, 1); /* linear resampling */
   pb_set(guest_pb, WII_AX_WII_PB_MIXER_CONTROL, 0);
   pb_set(guest_pb, WII_AX_WII_PB_MIXER_CONTROL + 1u, 0x0003u); /* main L/R */
   pb_set(guest_pb, WII_AX_WII_PB_RUNNING, 1);
   pb_set(guest_pb, WII_AX_WII_PB_IS_STREAM, 0);
   pb_set(guest_pb, WII_AX_WII_PB_MIXER + 0u, 0x8000u); /* main left volume */
   pb_set(guest_pb, WII_AX_WII_PB_MIXER + 2u, 0x8000u); /* main right volume */
   pb_set(guest_pb, WII_AX_WII_PB_VOLUME, 0x8000u);
   pb_set(guest_pb, WII_AX_WII_PB_AUDIO, 0);              /* one-shot */
   pb_set(guest_pb, WII_AX_WII_PB_AUDIO + 1u, format);
   pb_set(guest_pb, WII_AX_WII_PB_AUDIO + 2u, (uint16_t) (audio_address >> 16));
   pb_set(guest_pb, WII_AX_WII_PB_AUDIO + 3u, (uint16_t) audio_address);
   pb_set(guest_pb, WII_AX_WII_PB_AUDIO + 4u, (uint16_t) (end_address >> 16));
   pb_set(guest_pb, WII_AX_WII_PB_AUDIO + 5u, (uint16_t) end_address);
   pb_set(guest_pb, WII_AX_WII_PB_AUDIO + 6u, (uint16_t) (audio_address >> 16));
   pb_set(guest_pb, WII_AX_WII_PB_AUDIO + 7u, (uint16_t) audio_address);
   pb_set(guest_pb, WII_AX_WII_PB_ADPCM + 16u, 0x0800u);  /* gain 1.0 for PCM */
   pb_set(guest_pb, WII_AX_WII_PB_SRC, 1);                /* ratio 1.0 */
   pb_set(guest_pb, WII_AX_WII_PB_SRC + 1u, 0);
   pb_set(guest_pb, WII_AX_WII_PB_SRC + 3u, last_sample); /* continuity */
   pb_set(guest_pb, WII_AX_WII_PB_SRC + 4u, last_sample);
   pb_set(guest_pb, WII_AX_WII_PB_SRC + 5u, last_sample);
   pb_set(guest_pb, WII_AX_WII_PB_SRC + 6u, last_sample);

   for (unsigned i = 0; i < 142; i++) {
      guest_write16(memory, pb_address + i * 2u, guest_pb[i]);
   }

   command_list[0] = 0x0000u; /* SETUP */
   command_list[1] = (uint16_t) (setup_address >> 16);
   command_list[2] = (uint16_t) setup_address;
   command_list[3] = 0x0004u; /* PROCESS */
   command_list[4] = (uint16_t) (pb_address >> 16);
   command_list[5] = (uint16_t) pb_address;
   command_list[6] = 0x000bu; /* OUTPUT */
   command_list[7] = 0x8000u;
   command_list[8] = (uint16_t) (surround_address >> 16);
   command_list[9] = (uint16_t) surround_address;
   command_list[10] = (uint16_t) (lr_address >> 16);
   command_list[11] = (uint16_t) lr_address;
   command_list[12] = 0x000eu; /* END */
   *command_words = 13;

   for (unsigned i = 0; i < *command_words; i++) {
      guest_write16(memory, 0x90010000u + i * 2u, command_list[i]);
   }
}

WII_TEST(dsp_axwii_runs_a_pcm16_voice)
{
   dsp_memory setup;
   WII_CHECK(dsp_memory_setup(&setup));

   uint64_t tb = 0;
   wii_irq irq;
   wii_dsp dsp;
   wii_irq_init(&irq);
   irq.mask = PI_DSP;
   wii_dsp_init(&dsp);
   wii_dsp_attach_memory(&dsp, &setup.memory);
   wii_dsp_attach(&dsp, &irq, &tb);

   boot_microcode(&dsp);
   WII_CHECK_U32(mail_from_dsp(&dsp), 0xDCD10000u);
   dsp_write16(&dsp, CSR, 0x0910u | CSR_DSPINT);

   uint16_t command_list[16];
   uint16_t guest_pb[WII_AX_WII_PB_WORDS];
   unsigned command_words = 0;
   const uint32_t sample_word = 0x90013000u >> 1;
   for (unsigned i = 0; i < 96; i++) {
      guest_write16(&setup.memory, 0x90013000u + i * 2u, 0x1000);
   }
   build_voice_frame(&setup.memory, command_list, &command_words, guest_pb,
                     0x000au, sample_word, sample_word + 95u, 0x1000u);

   mail_to_dsp(&dsp, 0xBABE0000u | command_words);
   mail_to_dsp(&dsp, 0x90010000u);

   /* OUTPUT sends DSP_SYNC with an interrupt. */
   WII_CHECK(wii_irq_pending(&irq));
   WII_CHECK_U32(mail_from_dsp(&dsp), 0xDCD10004u);
   dsp_write16(&dsp, CSR, 0x0910u | CSR_DSPINT);

   /* Unity volume all the way through: the constant input reaches the
    * interleaved output unchanged (right, then left). */
   WII_CHECK_U32(guest_read16(&setup.memory, 0x90015000u + 40u), 0x1000u);
   WII_CHECK_U32(guest_read16(&setup.memory, 0x90015000u + 42u), 0x1000u);

   /* The one-shot voice reached its end and stopped. */
   WII_CHECK_U32(guest_read16(&setup.memory, 0x90012000u + 8u * 2u), 0u);

   /* The work-end yield follows after the ucode's delay. */
   tb += WII_DSP_YIELD_DELAY;
   wii_dsp_tick(&dsp);
   WII_CHECK(wii_irq_pending(&irq));
   WII_CHECK_U32(mail_from_dsp(&dsp), 0xDCD10002u);

   dsp_memory_teardown(&setup);
}

/* The AX library sends its whole pool of voices in every list, and most are
 * stopped. They are passed over, and the voices after them still play. The
 * addresses are physical, as the library sends them. */
WII_TEST(dsp_axwii_passes_over_stopped_voices)
{
   dsp_memory setup;
   WII_CHECK(dsp_memory_setup(&setup));

   uint16_t command_list[16];
   uint16_t guest_pb[WII_AX_WII_PB_WORDS];
   unsigned command_words = 0;
   const uint32_t sample_word = 0x10013000u >> 1;
   for (unsigned i = 0; i < 96; i++) {
      guest_write16(&setup.memory, 0x90013000u + i * 2u, 0x1000);
   }
   build_voice_frame(&setup.memory, command_list, &command_words, guest_pb,
                     0x000au, sample_word, sample_word + 95u, 0x1000u);

   /* Two stopped voices go before the one build_voice_frame() made. */
   for (unsigned voice = 0; voice < 2; voice++) {
      const uint32_t address = 0x90016000u + voice * 0x200u;
      const uint32_t next = voice == 0 ? 0x10016200u : 0x10012000u;
      for (unsigned i = 0; i < 142; i++) {
         guest_write16(&setup.memory, address + i * 2u, (uint16_t) (0xA500u + i));
      }
      guest_write16(&setup.memory, address, (uint16_t) (next >> 16));
      guest_write16(&setup.memory, address + 2u, (uint16_t) next);
      guest_write16(&setup.memory, address + WII_AX_WII_PB_RUNNING * 2u, 0);
   }
   guest_write16(&setup.memory, 0x90010000u + 4u * 2u, 0x1001u);
   guest_write16(&setup.memory, 0x90010000u + 5u * 2u, 0x6000u);

   wii_ax ax;
   wii_ax_init(&ax);
   WII_CHECK(wii_ax_run(&ax, &setup.memory, 0x10010000u, command_words));
   WII_CHECK_U32(ax.voices, 3u);
   WII_CHECK_U32(ax.running_voices, 1u);
   WII_CHECK_U32(guest_read16(&setup.memory, 0x90015000u + 40u), 0x1000u);

   /* A stopped voice's block is left as the guest wrote it. */
   for (unsigned i = 2; i < 142; i++) {
      WII_CHECK_U32(guest_read16(&setup.memory, 0x90016000u + i * 2u),
                    i == WII_AX_WII_PB_RUNNING ? 0u : 0xA500u + i);
   }

   dsp_memory_teardown(&setup);
}

/* Loud samples stop at the ends of the 16-bit range in each voice, at the
 * largest volume there is. */
WII_TEST(dsp_axwii_mix_saturates)
{
   static const struct
   {
      uint16_t input, output;
   } cases[] = { { 0x7FFFu, 0x7FFFu }, { 0x8000u, 0x8000u } };

   for (size_t c = 0; c < WII_ARRAY_SIZE(cases); c++) {
      dsp_memory setup;
      WII_CHECK(dsp_memory_setup(&setup));
      uint16_t command_list[16];
      uint16_t guest_pb[WII_AX_WII_PB_WORDS];
      unsigned command_words = 0;
      const uint32_t sample_word = 0x90013000u >> 1;
      for (unsigned i = 0; i < 96; i++) {
         guest_write16(&setup.memory, 0x90013000u + i * 2u, cases[c].input);
      }
      build_voice_frame(&setup.memory, command_list, &command_words, guest_pb,
                        0x000au, sample_word, sample_word + 95u, cases[c].input);
      guest_write16(&setup.memory, 0x90012000u + WII_AX_WII_PB_MIXER * 2u, 0xFFFFu);

      wii_ax ax;
      wii_ax_init(&ax);
      WII_CHECK(wii_ax_run(&ax, &setup.memory, 0x90010000u, command_words));
      /* Right, then left. */
      WII_CHECK_U32(guest_read16(&setup.memory, 0x90015000u + 42u), cases[c].output);
      WII_CHECK_U32((uint32_t) ax.main_left[20],
                    cases[c].input == 0x7FFFu ? 32767u : (uint32_t) -32768);
      dsp_memory_teardown(&setup);
   }
}

WII_TEST(dsp_axwii_decodes_adpcm)
{
   dsp_memory setup;
   WII_CHECK(dsp_memory_setup(&setup));

   uint64_t tb = 0;
   wii_irq irq;
   wii_dsp dsp;
   wii_irq_init(&irq);
   irq.mask = PI_DSP;
   wii_dsp_init(&dsp);
   wii_dsp_attach_memory(&dsp, &setup.memory);
   wii_dsp_attach(&dsp, &irq, &tb);

   boot_microcode(&dsp);
   WII_CHECK_U32(mail_from_dsp(&dsp), 0xDCD10000u);
   dsp_write16(&dsp, CSR, 0x0910u | CSR_DSPINT);

   /* One ADPCM block: sixteen nibbles of 1, then the header for the next
    * block. The voice ends after those sixteen samples. */
   for (unsigned i = 0; i < 8; i++) {
      guest_write16(&setup.memory, 0x00040000u + i * 2u, 0x1111u);
   }
   guest_write16(&setup.memory, 0x00040008u, 0x0001u);

   uint16_t command_list[16];
   uint16_t guest_pb[WII_AX_WII_PB_WORDS];
   unsigned command_words = 0;
   const uint32_t nibble_address = 0x00040000u * 2u;
   build_voice_frame(&setup.memory, command_list, &command_words, guest_pb,
                     0x0000u, nibble_address, nibble_address + 15u, 1u);
   /* The first block's prediction state comes from the parameter block. */
   pb_set(guest_pb, WII_AX_WII_PB_ADPCM + 17u, 1u);
   for (unsigned i = 0; i < 142; i++) {
      guest_write16(&setup.memory, 0x90012000u + i * 2u, guest_pb[i]);
   }

   mail_to_dsp(&dsp, 0xBABE0000u | command_words);
   mail_to_dsp(&dsp, 0x90010000u);
   WII_CHECK_U32(mail_from_dsp(&dsp), 0xDCD10004u);

   /* Nibble 1 with prediction scale 1 decodes to 2; unity volume keeps it. */
   WII_CHECK_U32(guest_read16(&setup.memory, 0x90015000u + 40u), 2u);
   WII_CHECK_U32(guest_read16(&setup.memory, 0x90015000u + 42u), 2u);

   dsp_memory_teardown(&setup);
}

static void
pb_set_old(uint16_t *guest_pb, unsigned full_offset, uint16_t value)
{
   /* Old AXWii keeps the update records and uses the short filter union. */
   if (full_offset >= 106u && full_offset < 112u) {
      return;
   }
   guest_pb[full_offset >= 112u ? full_offset - 6u : full_offset] = value;
}

WII_TEST(dsp_axwii_old_layout_runs_pb_addr_and_process)
{
   dsp_memory setup;
   WII_CHECK(dsp_memory_setup(&setup));

   uint64_t tb = 0;
   wii_irq irq;
   wii_dsp dsp;
   wii_irq_init(&irq);
   irq.mask = PI_DSP;
   wii_dsp_init(&dsp);
   wii_dsp_attach_memory(&dsp, &setup.memory);
   wii_dsp_attach(&dsp, &irq, &tb);

   boot_microcode(&dsp);
   WII_CHECK_U32(mail_from_dsp(&dsp), 0xDCD10000u);
   dsp_write16(&dsp, CSR, 0x0910u | CSR_DSPINT);

   /* Select the Wii Sports-era layout without forging a whole microcode. */
   wii_ax_set_crc(&dsp.ax, 0xfa450138u, true);
   WII_CHECK(dsp.ax.wii_updates);

   const uint32_t setup_address = 0x90011000u;
   const uint32_t pb_address = 0x90012000u;
   const uint32_t sample_address = 0x90013000u;
   const uint32_t surround_address = 0x90014000u;
   const uint32_t lr_address = 0x90015000u;
   for (unsigned i = 0; i < 60; i++) {
      guest_write16(&setup.memory, setup_address + i * 2u, 0);
   }
   for (unsigned i = 0; i < 96; i++) {
      guest_write16(&setup.memory, sample_address + i * 2u, 0x1000);
   }

   uint16_t guest_pb[WII_AX_WII_PB_WORDS];
   memset(guest_pb, 0, sizeof(guest_pb));
   pb_set_old(guest_pb, WII_AX_WII_PB_SRC_TYPE, 1);
   pb_set_old(guest_pb, WII_AX_WII_PB_MIXER_CONTROL + 1u, 0x0003u);
   pb_set_old(guest_pb, WII_AX_WII_PB_RUNNING, 1);
   pb_set_old(guest_pb, WII_AX_WII_PB_MIXER + 0u, 0x8000u);
   pb_set_old(guest_pb, WII_AX_WII_PB_MIXER + 2u, 0x8000u);
   pb_set_old(guest_pb, WII_AX_WII_PB_VOLUME, 0x8000u);
   pb_set_old(guest_pb, WII_AX_WII_PB_AUDIO + 1u, 0x000au);
   const uint32_t sample_word = sample_address >> 1;
   pb_set_old(guest_pb, WII_AX_WII_PB_AUDIO + 2u, (uint16_t) (sample_word >> 16));
   pb_set_old(guest_pb, WII_AX_WII_PB_AUDIO + 3u, (uint16_t) sample_word);
   pb_set_old(guest_pb, WII_AX_WII_PB_AUDIO + 4u, (uint16_t) ((sample_word + 95u) >> 16));
   pb_set_old(guest_pb, WII_AX_WII_PB_AUDIO + 5u, (uint16_t) (sample_word + 95u));
   pb_set_old(guest_pb, WII_AX_WII_PB_AUDIO + 6u, (uint16_t) (sample_word >> 16));
   pb_set_old(guest_pb, WII_AX_WII_PB_AUDIO + 7u, (uint16_t) sample_word);
   pb_set_old(guest_pb, WII_AX_WII_PB_ADPCM + 16u, 0x0800u);
   pb_set_old(guest_pb, WII_AX_WII_PB_SRC, 1);
   pb_set_old(guest_pb, WII_AX_WII_PB_SRC + 3u, 0x1000u);
   pb_set_old(guest_pb, WII_AX_WII_PB_SRC + 4u, 0x1000u);
   pb_set_old(guest_pb, WII_AX_WII_PB_SRC + 5u, 0x1000u);
   pb_set_old(guest_pb, WII_AX_WII_PB_SRC + 6u, 0x1000u);
   for (unsigned i = 0; i < 141; i++) {
      guest_write16(&setup.memory, pb_address + i * 2u, guest_pb[i]);
   }

   uint16_t list[13] = {
      0x0000u, (uint16_t) (setup_address >> 16), (uint16_t) setup_address,
      0x0004u, (uint16_t) (pb_address >> 16), (uint16_t) pb_address,
      0x0005u,
      0x000cu, (uint16_t) (surround_address >> 16), (uint16_t) surround_address,
      (uint16_t) (lr_address >> 16), (uint16_t) lr_address,
      0x000fu,
   };
   for (unsigned i = 0; i < 13; i++) {
      guest_write16(&setup.memory, 0x90010000u + i * 2u, list[i]);
   }

   mail_to_dsp(&dsp, 0xBABE000Du);
   mail_to_dsp(&dsp, 0x90010000u);
   WII_CHECK_U32(mail_from_dsp(&dsp), 0xDCD10004u);
   WII_CHECK_U32(guest_read16(&setup.memory, 0x90015000u + 40u), 0x1000u);

   /* The voice stopped at its end. A stopped voice stays silent, unless one of
    * its update records starts it: here in the second millisecond. */
   mail_to_dsp(&dsp, 0xBABE000Du);
   mail_to_dsp(&dsp, 0x90010000u);
   WII_CHECK_U32(guest_read16(&setup.memory, 0x90015000u + 40u), 0u);
   WII_CHECK_U32(guest_read16(&setup.memory, 0x90015000u + 60u * 4u), 0u);

   const uint32_t update_address = 0x90017000u;
   guest_write16(&setup.memory, update_address, WII_AX_WII_PB_RUNNING);
   guest_write16(&setup.memory, update_address + 2u, 1);
   guest_write16(&setup.memory, pb_address + (WII_AX_WII_PB_UPDATES + 1u) * 2u, 1);
   guest_write16(&setup.memory, pb_address + (WII_AX_WII_PB_UPDATES + 3u) * 2u,
                 (uint16_t) (update_address >> 16));
   guest_write16(&setup.memory, pb_address + (WII_AX_WII_PB_UPDATES + 4u) * 2u,
                 (uint16_t) update_address);
   mail_to_dsp(&dsp, 0xBABE000Du);
   mail_to_dsp(&dsp, 0x90010000u);
   WII_CHECK_U32(guest_read16(&setup.memory, 0x90015000u + 20u * 4u), 0u);
   WII_CHECK_U32(guest_read16(&setup.memory, 0x90015000u + 60u * 4u), 0x1000u);

   dsp_memory_teardown(&setup);
}

WII_TEST(dsp_ax_variant_follows_the_ucode_hash)
{
   wii_ax ax;
   wii_ax_init(&ax);

   wii_ax_set_crc(&ax, 0x4cc52064u, true);
   WII_CHECK(ax.variant == WII_AX_VARIANT_WII);
   WII_CHECK(!ax.wii_updates);
   WII_CHECK(!ax.wii_small_filter);
   WII_CHECK(ax.wii_new_filter);

   wii_ax_set_crc(&ax, 0xfa450138u, true);
   WII_CHECK(ax.variant == WII_AX_VARIANT_WII);
   WII_CHECK(ax.wii_updates);
   WII_CHECK(ax.wii_small_filter);
   WII_CHECK(!ax.wii_new_filter);

   wii_ax_set_crc(&ax, 0x4e8a8b21u, false);
   WII_CHECK(ax.variant == WII_AX_VARIANT_GC);
}

typedef struct sink_log
{
   unsigned blocks;
   uint32_t address, bytes, rate;
} sink_log;

static void
log_block(void *ctx, uint32_t address, uint32_t bytes, uint32_t rate)
{
   sink_log *log = ctx;
   log->blocks++;
   log->address = address;
   log->bytes = bytes;
   log->rate = rate;
}

WII_TEST(dsp_audio_dma_plays_at_the_rate_in_aicr)
{
   uint64_t tb = 0;
   uint32_t aicr = 0; /* 48 kHz */
   sink_log log = { 0 };
   wii_dsp dsp;
   wii_dsp_init(&dsp);
   wii_dsp_attach(&dsp, NULL, &tb);
   wii_dsp_attach_ai(&dsp, &aicr);
   wii_dsp_set_audio_sink(&dsp, log_block, &log);

   dsp_write16(&dsp, WII_DSP_BASE + 0x30u, 0x0003u);
   dsp_write16(&dsp, WII_DSP_BASE + 0x32u, 0x0020u);
   dsp_write16(&dsp, WII_DSP_BASE + 0x36u, 0x800Cu); /* 384 bytes: 96 samples, 2 ms */
   WII_CHECK(log.blocks == 1);
   WII_CHECK_U32(log.address, 0x00030020u);
   WII_CHECK_U32(log.bytes, 384u);
   WII_CHECK_U32(log.rate, 48000u);
   WII_CHECK(wii_dsp_next_event(&dsp) == 121500u);

   aicr = 0x40u; /* 32 kHz from the next block on */
   tb = 121500u;
   wii_dsp_tick(&dsp);
   WII_CHECK(log.blocks == 2);
   WII_CHECK_U32(log.rate, 32000u);
   WII_CHECK(wii_dsp_next_event(&dsp) == 121500u + 182250u);
}
