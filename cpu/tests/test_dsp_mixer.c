/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <string.h>

#include "wii/dsp.h"
#include "wii/dsp_mixer.h"

/* Expected values were worked out by hand from the disassembly of the two
 * programs in libogc (gcdsptool -d), not from the model. The snippets below
 * hold only the instructions that tell the programs apart. */

#define PROGRAM 0x00010000u
#define BLOCK   0x00020000u
#define OUTPUT  0x00030000u
#define DATA    0x00040000u
#define DATA2   0x00041000u

static uint8_t s_mem1[0x100000];
static uint8_t s_mem2[0x1000];

static const uint16_t asnd_current[] = {
   0x0380, 0x0111, 0x0380, 0x0666,         /* cmpi: first voice, send */
   0x0340, 0x0007, 0x02c0, 0x0200,         /* format mask, pause */
   0x195a, 0x195b, 0x029f, 0x0233,         /* stereo: left, right */
   0x03c0, 0x0100, 0x03c0, 0x0004          /* loop; DMA wait */
};
static const uint16_t asnd_2010[] = { /* as in Tetwiis (libogc 1.8.3) */
   0x0380, 0x0111, 0x0380, 0x0666,
   0x0340, 0x0003, 0x02c0, 0x0020,
   0x195b, 0x195a, 0x1f04, 0x9000,
   0x03c0, 0x0004, 0x03c0, 0x0004
};
static const uint16_t aesnd_current[] = {
   0x009e, 0xcdd1, 0x8200, 0x0295, 0x0050, 0x009e, 0xface, 0x8200
};

static void
setup(wii_memory *memory)
{
   memset(s_mem1, 0, sizeof(s_mem1));
   memset(s_mem2, 0, sizeof(s_mem2));
   WII_CHECK(wii_memory_init(memory, s_mem1, sizeof(s_mem1), s_mem2, sizeof(s_mem2)));
}

static void
put16(uint32_t address, uint32_t value)
{
   s_mem1[address] = (uint8_t) (value >> 8);
   s_mem1[address + 1u] = (uint8_t) value;
}

static void
put32(uint32_t address, uint32_t value)
{
   put16(address, value >> 16);
   put16(address + 2u, value);
}

static uint32_t
get32(uint32_t address)
{
   return ((uint32_t) s_mem1[address] << 24) | ((uint32_t) s_mem1[address + 1u] << 16) |
          ((uint32_t) s_mem1[address + 2u] << 8) | s_mem1[address + 3u];
}

/* Channel 0 (right) or 1 (left) of an output sample. */
static int
out(unsigned sample, unsigned channel)
{
   const uint32_t at = OUTPUT + sample * 4u + channel * 2u;
   return (int16_t) ((s_mem1[at] << 8) | s_mem1[at + 1u]);
}

static void
load(const uint16_t *program, unsigned words)
{
   for (unsigned i = 0; i < words; i++) {
      put16(PROGRAM + i * 2u, program[i]);
   }
}
#define START(mixer, memory, program)                                            \
   do {                                                                          \
      load(program, sizeof(program) / 2u);                                       \
      WII_CHECK(wii_dsp_mixer_identify(mixer, memory, PROGRAM, sizeof(program))); \
   } while (0)

/* An ASND voice at the output rate and full volume (256 is 1). */
static void
asnd_voice(uint32_t flags, uint32_t step, uint32_t start, uint32_t bytes)
{
   memset(&s_mem1[BLOCK], 0, 64);
   put32(BLOCK + 0u, OUTPUT);
   put32(BLOCK + 8u, (step << 16) | flags);
   put32(BLOCK + 12u, start);
   put32(BLOCK + 16u, start + bytes);
   put32(BLOCK + 20u, 48000u);
   put16(BLOCK + 32u, 256u);
   put16(BLOCK + 34u, 256u);
}

static void
asnd_address(wii_dsp_mixer *mixer, wii_memory *memory)
{
   WII_CHECK(wii_dsp_mixer_mail(mixer, memory, 0x0123u) == WII_DSP_MIXER_SILENT);
   WII_CHECK(wii_dsp_mixer_mail(mixer, memory, 0x80000000u | BLOCK) == WII_DSP_MIXER_SILENT);
}

WII_TEST(dsp_mixer_recognises_programs_by_their_code)
{
   wii_memory memory;
   wii_dsp_mixer mixer;
   setup(&memory);

   START(&mixer, &memory, asnd_current);
   WII_CHECK(mixer.kind == WII_DSP_MIXER_ASND && !mixer.swapped);
   WII_CHECK_U32(mixer.format_mask, 7u);
   WII_CHECK_U32(mixer.pause_flag, 0x200u);
   WII_CHECK_U32(mixer.loop_flag, 0x100u);

   START(&mixer, &memory, asnd_2010);
   WII_CHECK(mixer.kind == WII_DSP_MIXER_ASND && mixer.swapped);
   WII_CHECK_U32(mixer.format_mask, 3u);
   WII_CHECK_U32(mixer.pause_flag, 0x20u);
   WII_CHECK_U32(mixer.loop_flag, 0x4u);

   START(&mixer, &memory, aesnd_current);
   WII_CHECK(mixer.kind == WII_DSP_MIXER_AESND);

   memset(&s_mem1[PROGRAM], 0, 64);
   WII_CHECK(!wii_dsp_mixer_identify(&mixer, &memory, PROGRAM, 64));
   WII_CHECK(wii_dsp_mixer_mail(&mixer, &memory, 0x0111u) == WII_DSP_MIXER_SILENT);
}

WII_TEST(dsp_mixer_asnd_plays_stereo_and_changes_buffers)
{
   wii_memory memory;
   wii_dsp_mixer mixer;
   setup(&memory);
   START(&mixer, &memory, asnd_current);
   asnd_address(&mixer, &memory);

   /* Four samples, then two more in the second buffer at half volume. */
   for (unsigned i = 0; i < 4; i++) {
      put16(DATA + i * 4u, 1000u + i);      /* left */
      put16(DATA + i * 4u + 2u, 2000u + i); /* right */
   }
   put32(DATA2, (3000u << 16) | 4000u);
   put32(DATA2 + 4u, (3002u << 16) | 4002u);
   asnd_voice(3u, 4u, DATA, 16u);
   put32(BLOCK + 36u, DATA2);
   put32(BLOCK + 40u, DATA2 + 8u);
   put16(BLOCK + 44u, 128u);
   put16(BLOCK + 46u, 128u);

   WII_CHECK(wii_dsp_mixer_mail(&mixer, &memory, 0x0111u) == WII_DSP_MIXER_DONE);
   WII_CHECK(wii_dsp_mixer_mail(&mixer, &memory, 0x0666u) == WII_DSP_MIXER_DONE);

   /* The voice's held sample (0) goes out while the counter reaches 48000
    * for the first time; it must exceed it to move on, and the first step
    * leaves the first sample behind. */
   WII_CHECK(out(0, 1) == 0 && out(1, 1) == 0);
   WII_CHECK(out(2, 1) == 1001 && out(2, 0) == 2001);
   WII_CHECK(out(4, 1) == 1003 && out(4, 0) == 2003);
   WII_CHECK(out(5, 1) == 1500 && out(5, 0) == 2000);
   WII_CHECK(out(6, 1) == 1501 && out(6, 0) == 2001);
   WII_CHECK(out(7, 1) == 0 && out(1023, 0) == 0);

   /* Both buffers are used up, which is what tells the CPU. */
   WII_CHECK_U32(get32(BLOCK + 12u), 0u);
   WII_CHECK_U32(get32(BLOCK + 36u), 0u);
   WII_CHECK_U32(mixer.peak, 2003u);
}

WII_TEST(dsp_mixer_asnd_repeats_swaps_and_pauses)
{
   wii_memory memory;
   wii_dsp_mixer mixer;
   setup(&memory);
   START(&mixer, &memory, asnd_2010);
   asnd_address(&mixer, &memory);

   put32(DATA, (100u << 16) | 200u);
   put32(DATA + 4u, (101u << 16) | 201u);
   asnd_voice(3u | 0x4u, 4u, DATA, 8u);
   put32(BLOCK + 36u, DATA);
   put32(BLOCK + 40u, DATA + 8u);
   put32(BLOCK + 44u, (256u << 16) | 256u);
   wii_dsp_mixer_mail(&mixer, &memory, 0x0111u);
   wii_dsp_mixer_mail(&mixer, &memory, 0x0666u);
   WII_CHECK(out(2, 0) == 101 && out(2, 1) == 201); /* first word: right */
   WII_CHECK(out(3, 0) == 100 && out(4, 0) == 101);
   WII_CHECK(out(1023, 0) == 100);
   WII_CHECK_U32(get32(BLOCK + 36u), DATA); /* kept */

   /* Paused: nothing is mixed and nothing moves. */
   const uint32_t start = get32(BLOCK + 12u);
   put32(BLOCK + 8u, (4u << 16) | 3u | 0x24u);
   WII_CHECK(wii_dsp_mixer_mail(&mixer, &memory, 0x0111u) == WII_DSP_MIXER_DONE);
   wii_dsp_mixer_mail(&mixer, &memory, 0x0666u);
   WII_CHECK(out(2, 0) == 0 && out(1023, 0) == 0);
   WII_CHECK_U32(get32(BLOCK + 12u), start);
}

WII_TEST(dsp_mixer_asnd_formats_pitch_delay_and_clamping)
{
   wii_memory memory;
   wii_dsp_mixer mixer;
   setup(&memory);
   START(&mixer, &memory, asnd_current);
   asnd_address(&mixer, &memory);

   /* The second sample of each format, at half the output rate: held for two
    * output samples. */
   const struct { uint32_t format, step; uint8_t bytes[4]; int left, right; } cases[] = {
      { 0, 1, { 0, 0x81 }, -0x7F00, -0x7F00 },
      { 1, 2, { 0, 0, 0x12, 0x34 }, 0x1234, 0x1234 },
      { 2, 2, { 0, 0, 0x10, 0xF0 }, 0x1000, -0x1000 },
      { 4, 1, { 0, 0x81 }, 0x0100, 0x0100 },
      { 5, 2, { 0, 0, 0x34, 0x12 }, 0x1234, 0x1234 },
      { 6, 2, { 0, 0, 0x90, 0x70 }, 0x1000, -0x1000 },
   };
   for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
      memcpy(&s_mem1[DATA], cases[i].bytes, 4);
      asnd_voice(cases[i].format, cases[i].step, DATA, cases[i].step * 2u);
      put32(BLOCK + 20u, 24000u);
      wii_dsp_mixer_mail(&mixer, &memory, 0x0111u);
      wii_dsp_mixer_mail(&mixer, &memory, 0x0666u);
      WII_CHECK(out(2, 1) == 0);
      WII_CHECK(out(3, 1) == cases[i].left && out(3, 0) == cases[i].right);
      WII_CHECK(out(4, 1) == cases[i].left && out(5, 1) == 0);
   }

   /* Twice the rate skips every other sample. */
   for (unsigned i = 0; i < 16; i++) {
      put16(DATA + i * 2u, i);
   }
   asnd_voice(1u, 2u, DATA, 32u);
   put32(BLOCK + 20u, 96000u);
   wii_dsp_mixer_mail(&mixer, &memory, 0x0111u);
   wii_dsp_mixer_mail(&mixer, &memory, 0x0666u);
   WII_CHECK(out(1, 1) == 2 && out(2, 1) == 4 && out(3, 1) == 6);

   /* A second voice adds to the first, and the sum is clamped. */
   put16(DATA + 2u, 30000u);
   asnd_voice(1u, 2u, DATA, 4u);
   wii_dsp_mixer_mail(&mixer, &memory, 0x0111u);
   asnd_voice(1u, 2u, DATA, 4u);
   wii_dsp_mixer_mail(&mixer, &memory, 0x0222u);
   wii_dsp_mixer_mail(&mixer, &memory, 0x0666u);
   WII_CHECK(out(2, 0) == 32767 && out(2, 1) == 32767);

   /* A delay counts whole blocks; the one it ends in stays silent. */
   asnd_voice(1u, 2u, DATA, 4u);
   put32(BLOCK + 4u, 1500u);
   wii_dsp_mixer_mail(&mixer, &memory, 0x0111u);
   WII_CHECK_U32(get32(BLOCK + 4u), 476u);
   wii_dsp_mixer_mail(&mixer, &memory, 0x0111u);
   WII_CHECK_U32(get32(BLOCK + 4u), 0u);
   WII_CHECK_U32(get32(BLOCK + 12u), DATA);
   wii_dsp_mixer_mail(&mixer, &memory, 0x0666u);
   WII_CHECK(out(1023, 0) == 0);

   WII_CHECK(wii_dsp_mixer_mail(&mixer, &memory, 0x0999u) == WII_DSP_MIXER_ENDED);
}

/* An AESND voice at the output rate, volume 1. Addresses count samples. */
static void
aesnd_voice(uint32_t flags, uint32_t start, uint32_t last)
{
   memset(&s_mem1[BLOCK], 0, 64);
   put32(BLOCK + 0u, OUTPUT);
   put32(BLOCK + 4u, start);
   put32(BLOCK + 8u, last);
   put32(BLOCK + 12u, start);
   put32(BLOCK + 22u, 0x00010000u);
   put16(BLOCK + 32u, 256u);
   put16(BLOCK + 34u, 256u);
   put32(BLOCK + 40u, 0x40000000u | flags);
}

WII_TEST(dsp_mixer_aesnd_plays_a_ring)
{
   wii_memory memory;
   wii_dsp_mixer mixer;
   setup(&memory);
   START(&mixer, &memory, aesnd_current);
   WII_CHECK(wii_dsp_mixer_mail(&mixer, &memory, 0xFACE0080u) == WII_DSP_MIXER_SILENT);
   WII_CHECK(wii_dsp_mixer_mail(&mixer, &memory, BLOCK) == WII_DSP_MIXER_SILENT);

   for (unsigned i = 0; i < 4; i++) {
      put16(DATA + i * 2u, 100u + i);
   }
   /* 16-bit stereo: the ring holds two samples, and wraps after its last. */
   aesnd_voice(3u, DATA / 2u, DATA / 2u + 3u);
   WII_CHECK(wii_dsp_mixer_mail(&mixer, &memory, 0xFACE0010u) == WII_DSP_MIXER_DONE);
   WII_CHECK(wii_dsp_mixer_mail(&mixer, &memory, 0xFACE0100u) == WII_DSP_MIXER_DONE);
   WII_CHECK(out(0, 0) == 0);
   WII_CHECK(out(1, 1) == 100 && out(1, 0) == 101);
   WII_CHECK(out(2, 1) == 102 && out(2, 0) == 103);
   WII_CHECK(out(3, 1) == 100 && out(95, 1) == 100 && out(96, 1) == 0);
   WII_CHECK_U32(get32(BLOCK + 12u), DATA / 2u); /* 96 samples: round again */
   WII_CHECK_U32(get32(BLOCK + 40u), 0x40100003u); /* finished with it */

   /* 8-bit unsigned mono at half the rate, after a delay of three. */
   s_mem1[DATA] = 0x90;
   s_mem1[DATA + 1u] = 0x70;
   aesnd_voice(4u, DATA, DATA + 1u);
   put32(BLOCK + 22u, 0x00008000u);
   put32(BLOCK + 36u, 3u);
   wii_dsp_mixer_mail(&mixer, &memory, 0xFACE0010u);
   wii_dsp_mixer_mail(&mixer, &memory, 0xFACE0100u);
   WII_CHECK(out(3, 1) == 0 && out(4, 1) == 0x1000 && out(5, 0) == 0x1000);
   WII_CHECK(out(6, 1) == -0x1000);
   WII_CHECK_U32(get32(BLOCK + 36u), 0u);

   /* Not running: no sound, but still an answer. */
   aesnd_voice(3u, DATA / 2u, DATA / 2u + 3u);
   put32(BLOCK + 40u, 3u);
   WII_CHECK(wii_dsp_mixer_mail(&mixer, &memory, 0xFACE0010u) == WII_DSP_MIXER_DONE);
   wii_dsp_mixer_mail(&mixer, &memory, 0xFACE0100u);
   WII_CHECK(out(1, 1) == 0);
   WII_CHECK_U32(get32(BLOCK + 40u), 0x00100003u);
}

/* The whole path through the registers: upload, greeting, commands. */
static uint32_t
reg(wii_dsp *dsp, uint32_t offset, bool write, uint32_t value)
{
   WII_CHECK(wii_dsp_mmio(dsp, WII_DSP_BASE + offset, 2, write, &value));
   return value;
}

static void
send(wii_dsp *dsp, uint32_t mail)
{
   reg(dsp, 0u, true, mail >> 16);
   reg(dsp, 2u, true, mail & 0xFFFFu);
}

static uint32_t
receive(wii_dsp *dsp)
{
   const uint32_t high = reg(dsp, 4u, false, 0);
   return (high & 0x8000u) ? (high << 16) | reg(dsp, 6u, false, 0) : 0u;
}

WII_TEST(dsp_runs_a_homebrew_mixer)
{
   uint64_t tb = 1000;
   wii_memory memory;
   wii_irq irq;
   wii_dsp dsp;
   setup(&memory);
   load(asnd_current, sizeof(asnd_current) / 2u);
   wii_irq_init(&irq);
   irq.mask = WII_IRQ_PI_DSP;
   wii_dsp_init(&dsp);
   wii_dsp_attach_memory(&dsp, &memory);
   wii_dsp_attach(&dsp, &irq, &tb);

   reg(&dsp, WII_DSP_CSR_OFFSET, true, 0x08ADu);
   reg(&dsp, WII_DSP_CSR_OFFSET, true, 0x0914u);
   reg(&dsp, WII_DSP_CSR_OFFSET, true, 0x0910u);
   WII_CHECK_U32(receive(&dsp), 0x8071FEEDu);
   const uint32_t upload[] = { 0x80F3A001u, PROGRAM, 0x80F3C002u, 0, 0x80F3A002u,
                               sizeof(asnd_current), 0x80F3B002u, 0, 0x80F3D001u, 0x10u };
   for (unsigned i = 0; i < sizeof(upload) / sizeof(upload[0]); i++) {
      send(&dsp, upload[i]);
   }
   WII_CHECK_U32(receive(&dsp), 0xDCD10000u);
   WII_CHECK(wii_dsp_next_event(&dsp) == UINT64_MAX);

   send(&dsp, 0x0123u);
   send(&dsp, BLOCK);
   asnd_voice(1u, 2u, DATA, 4u);
   reg(&dsp, WII_DSP_CSR_OFFSET, true, 0x0910u | 0x80u);
   send(&dsp, 0x0111u);
   WII_CHECK_U32(receive(&dsp), 0u);
   WII_CHECK(wii_dsp_next_event(&dsp) == tb + WII_DSP_MIXER_DELAY);
   tb += WII_DSP_MIXER_DELAY;
   wii_dsp_tick(&dsp);
   WII_CHECK(wii_irq_pending(&irq));
   WII_CHECK_U32(receive(&dsp), 0xDCD10004u);

   send(&dsp, 0x0999u);
   WII_CHECK_U32(receive(&dsp), 0xDCD10003u);
   send(&dsp, 0xCDD10002u);
   WII_CHECK_U32(receive(&dsp), 0x8071FEEDu);
}
