/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/dsp_mixer.h"

#include <string.h>

#define PHYSICAL(address) ((address) & 0x3FFFFFFFu)

#define ASND_RATE 48000u
#define AESND_SAMPLES 96u

/* ASND's voice block (t_sound_data), byte offsets. */
enum {
   ASND_OUT = 0,
   ASND_DELAY = 4,
   ASND_STEP = 8,
   ASND_FLAGS = 10,
   ASND_START = 12,
   ASND_END = 16,
   ASND_FREQUENCY = 20,
   ASND_RIGHT = 24, /* what goes out first, whatever t_sound_data calls it */
   ASND_LEFT = 26,
   ASND_COUNTER = 28,
   ASND_VOLUME_LEFT = 32,
   ASND_VOLUME_RIGHT = 34,
   ASND_START2 = 36,
   ASND_END2 = 40,
   ASND_VOLUMES2 = 44,
   ASND_BACKUP = 48
};

/* AESND's (aesndpb_t). Buffer addresses count samples. */
enum {
   AESND_OUT = 0,
   AESND_START = 4,
   AESND_END = 8, /* the last sample's address */
   AESND_CURRENT = 12,
   AESND_FREQUENCY = 22, /* 16.16 */
   AESND_COUNTER = 26,
   AESND_LEFT = 28,
   AESND_RIGHT = 30,
   AESND_VOLUME_LEFT = 32,
   AESND_VOLUME_RIGHT = 34,
   AESND_DELAY = 36,
   AESND_STATE = 40,
   AESND_FLAGS = 42
};
#define AESND_STATE_RUNNING  0x4000u
#define AESND_STATE_FINISHED 0x0010u
#define AESND_FLAG_STEREO    0x0001u
#define AESND_FLAG_16BIT     0x0002u
#define AESND_FLAG_UNSIGNED  0x0004u
#define AESND_FLAG_PAUSE     0x0008u

static uint16_t
get16(const uint8_t *p)
{
   return (uint16_t) ((p[0] << 8) | p[1]);
}

static uint32_t
get32(const uint8_t *p)
{
   return ((uint32_t) get16(p) << 16) | get16(p + 2);
}

static void
put16(uint8_t *p, uint32_t value)
{
   p[0] = (uint8_t) (value >> 8);
   p[1] = (uint8_t) value;
}

static void
put32(uint8_t *p, uint32_t value)
{
   put16(p, value >> 16);
   put16(p + 2, value);
}

static int16_t
clamp16(int32_t value)
{
   return (int16_t) (value > 32767 ? 32767 : (value < -32768 ? -32768 : value));
}

static uint16_t
read16(wii_memory *memory, uint32_t address)
{
   uint32_t value = 0;
   return wii_mem_read(memory, PHYSICAL(address), 2, &value) ? (uint16_t) value : 0u;
}

static uint8_t
read8(wii_memory *memory, uint32_t address)
{
   uint32_t value = 0;
   return wii_mem_read(memory, PHYSICAL(address), 1, &value) ? (uint8_t) value : 0u;
}

/* ---- Identification ---- */

/* DSP instructions the programs are told apart by. */
#define OP_COMPARE_LOW 0x0380u /* cmpi ac1.m: the mail's low half */
#define OP_LOAD_AC0M   0x009Eu /* lri ac0.m */
#define OP_MASK_AC1M   0x0340u /* andi ac1.m */
#define OP_TEST_AC0M   0x02C0u /* andcf ac0.m */
#define OP_TEST_AC1M   0x03C0u /* andcf ac1.m */
#define OP_READ_AX1H   0x195Bu /* lrri ax1.h, @ar2: goes out first */
#define OP_READ_AX0H   0x195Au /* lrri ax0.h, @ar2 */

bool
wii_dsp_mixer_identify(wii_dsp_mixer *mixer, wii_memory *memory, uint32_t address,
                       uint32_t length)
{
   if (!mixer) {
      return false;
   }
   memset(mixer, 0, sizeof(*mixer));
   if (!memory || length < 4u || length > 0x2000u) {
      return false;
   }

   bool first = false;
   bool send = false;
   bool face = false;
   mixer->format_mask = 7u;
   mixer->pause_flag = 0x0200u;
   mixer->loop_flag = 0x0004u;

   uint16_t op = read16(memory, address);
   for (uint32_t at = 2; at + 1u < length; at += 2u) {
      const uint16_t next = read16(memory, address + at);
      if (op == OP_COMPARE_LOW && next == 0x0111u) {
         first = true;
      } else if (op == OP_COMPARE_LOW && next == 0x0666u) {
         send = true;
      } else if (op == OP_LOAD_AC0M && next == 0xFACEu) {
         face = true;
      } else if (op == OP_MASK_AC1M && (next == 3u || next == 7u)) {
         mixer->format_mask = next;
      } else if (op == OP_TEST_AC0M && (next == 0x0020u || next == 0x0200u)) {
         mixer->pause_flag = next;
      } else if (op == OP_TEST_AC1M && next == 0x0100u) {
         mixer->loop_flag = next; /* bit 2 is also tested to wait for a DMA */
      } else if (op == OP_READ_AX1H && next == OP_READ_AX0H) {
         mixer->swapped = true;
      }
      op = next;
   }

   if (first && send) {
      mixer->kind = WII_DSP_MIXER_ASND;
   } else if (face) {
      mixer->kind = WII_DSP_MIXER_AESND;
   }
   return mixer->kind != WII_DSP_MIXER_NONE;
}

/* ---- ASND ---- */

/* The voice's first buffer is used up: go on with the second. */
static void
asnd_next_buffer(wii_dsp_mixer *mixer)
{
   uint8_t *block = mixer->block;
   memcpy(&block[ASND_VOLUME_LEFT], &block[ASND_VOLUMES2], 4);
   memcpy(&block[ASND_END], &block[ASND_END2], 4);
   memcpy(&block[ASND_START], &block[ASND_START2], 4);
   memcpy(&block[ASND_BACKUP], &block[ASND_START2], 4);
   if (!(get16(&block[ASND_FLAGS]) & mixer->loop_flag)) {
      memset(&block[ASND_START2], 0, 8); /* and the end */
   }
}

/* Read the sample at `address`: its first and second channel. */
static void
asnd_fetch(const wii_dsp_mixer *mixer, wii_memory *memory, uint32_t address, int16_t out[2])
{
   const unsigned format = get16(&mixer->block[ASND_FLAGS]) & mixer->format_mask;
   const uint32_t even = address & ~1u;
   uint16_t a;
   uint16_t b;

   switch (format & 3u) {
   case 0: /* mono, 8 bits */
      a = b = (uint16_t) (read8(memory, address) << 8);
      break;
   case 1: /* mono, 16 bits */
      a = b = read16(memory, even);
      break;
   case 2: /* stereo, 8 bits */
      a = (uint16_t) (read8(memory, even) << 8);
      b = (uint16_t) (read8(memory, even + 1u) << 8);
      break;
   default: /* stereo, 16 bits */
      a = read16(memory, even);
      b = read16(memory, even + 2u);
      break;
   }
   if (format & 4u) {
      if (format & 1u) { /* little-endian */
         a = (uint16_t) ((a << 8) | (a >> 8));
         b = (uint16_t) ((b << 8) | (b >> 8));
      } else { /* unsigned */
         a ^= 0x8000u;
         b ^= 0x8000u;
      }
   }
   out[0] = (int16_t) a;
   out[1] = (int16_t) b;
}

static void
asnd_mix(wii_dsp_mixer *mixer, wii_memory *memory)
{
   uint8_t *block = mixer->block;

   if (get16(&block[ASND_FLAGS]) & mixer->pause_flag) {
      return;
   }
   if (get32(&block[ASND_START]) == 0) {
      asnd_next_buffer(mixer);
      if (get32(&block[ASND_START]) == 0) {
         return;
      }
   }

   int32_t right = (int16_t) get16(&block[ASND_RIGHT]);
   int32_t left = (int16_t) get16(&block[ASND_LEFT]);
   unsigned count = WII_DSP_MIXER_SAMPLES;
   const uint32_t delay = get32(&block[ASND_DELAY]);
   if (delay > 0) {
      /* A block in which a delay runs out stays silent to its end. */
      put32(&block[ASND_DELAY], delay > count ? delay - count : 0u);
      right = left = 0;
      count = 0;
   }

   const uint32_t step = get16(&block[ASND_STEP]);
   const uint32_t frequency = get32(&block[ASND_FREQUENCY]);
   uint32_t start = get32(&block[ASND_START]);
   uint64_t counter = get32(&block[ASND_COUNTER]);

   for (unsigned i = 0; i < count; i++) {
      int16_t *out = &mixer->mix[i * 2u];
      out[0] = clamp16(out[0] + right);
      out[1] = clamp16(out[1] + left);

      counter += frequency;
      if (counter <= ASND_RATE) {
         continue;
      }
      /* Above the output rate the program skips samples until less than one
       * is due; the buffer's end is only checked after that. */
      const uint32_t due = frequency > ASND_RATE ? (uint32_t) (counter / ASND_RATE) : 1u;
      counter -= (uint64_t) due * ASND_RATE;
      start += due * step;
      if (start >= get32(&block[ASND_END])) {
         asnd_next_buffer(mixer);
         start = get32(&block[ASND_START]);
      }
      int16_t sample[2] = { 0, 0 };
      if (start != 0) {
         asnd_fetch(mixer, memory, start, sample);
      }
      const int32_t volume_left = (int16_t) get16(&block[ASND_VOLUME_LEFT]);
      const int32_t volume_right = (int16_t) get16(&block[ASND_VOLUME_RIGHT]);
      left = (int16_t) ((sample[mixer->swapped ? 1 : 0] * volume_left) >> 8);
      right = (int16_t) ((sample[mixer->swapped ? 0 : 1] * volume_right) >> 8);
   }

   put32(&block[ASND_START], start);
   if (start == 0) {
      asnd_next_buffer(mixer);
   }
   put16(&block[ASND_RIGHT], (uint32_t) right);
   put16(&block[ASND_LEFT], (uint32_t) left);
   put32(&block[ASND_COUNTER], (uint32_t) counter);
}

/* ---- AESND ---- */

/* The DSP's accelerator: move on by `count` samples, from the buffer's last
 * one back to its first. */
static uint32_t
aesnd_advance(uint32_t current, uint32_t start, uint32_t end, uint32_t count)
{
   if (current < start || current > end) {
      return current + count;
   }
   return start + (uint32_t) (((uint64_t) (current - start) + count) %
                              ((uint64_t) (end - start) + 1u));
}

static int16_t
aesnd_fetch(wii_memory *memory, uint32_t current, uint16_t flags)
{
   uint16_t value = (flags & AESND_FLAG_16BIT) ? read16(memory, current << 1)
                                               : (uint16_t) (read8(memory, current) << 8);
   if (flags & AESND_FLAG_UNSIGNED) {
      value ^= 0x8000u;
   }
   return (int16_t) value;
}

static void
aesnd_mix(wii_dsp_mixer *mixer, wii_memory *memory)
{
   uint8_t *block = mixer->block;
   const uint16_t flags = get16(&block[AESND_FLAGS]);
   const uint16_t state = get16(&block[AESND_STATE]);
   const uint32_t start = get32(&block[AESND_START]);

   put16(&block[AESND_STATE], state | AESND_STATE_FINISHED);
   if ((flags & AESND_FLAG_PAUSE) || !(state & AESND_STATE_RUNNING) || start == 0) {
      return;
   }

   unsigned first = 0;
   const uint32_t delay = get32(&block[AESND_DELAY]);
   if (delay > AESND_SAMPLES) {
      put32(&block[AESND_DELAY], delay - AESND_SAMPLES);
      first = AESND_SAMPLES;
   } else if (delay > 0) {
      put32(&block[AESND_DELAY], 0);
      first = delay - 1u;
   }

   const uint32_t end = get32(&block[AESND_END]);
   const uint32_t frequency = get32(&block[AESND_FREQUENCY]);
   const int32_t volume_left = (int16_t) get16(&block[AESND_VOLUME_LEFT]);
   const int32_t volume_right = (int16_t) get16(&block[AESND_VOLUME_RIGHT]);
   const uint32_t channels = (flags & AESND_FLAG_STEREO) ? 2u : 1u;
   uint32_t current = get32(&block[AESND_CURRENT]);
   uint32_t counter = get16(&block[AESND_COUNTER]);
   int32_t left = (int16_t) get16(&block[AESND_LEFT]);
   int32_t right = (int16_t) get16(&block[AESND_RIGHT]);

   for (unsigned i = first; i < AESND_SAMPLES; i++) {
      int16_t *out = &mixer->mix[i * 2u];
      out[0] = clamp16(out[0] + right);
      out[1] = clamp16(out[1] + left);

      counter += frequency;
      const uint32_t due = counter >> 16;
      counter &= 0xFFFFu;
      if (due == 0) {
         continue;
      }
      current = aesnd_advance(current, start, end, (due - 1u) * channels);
      const int32_t a = aesnd_fetch(memory, current, flags);
      current = aesnd_advance(current, start, end, 1u);
      int32_t b = a;
      if (channels == 2u) {
         b = aesnd_fetch(memory, current, flags);
         current = aesnd_advance(current, start, end, 1u);
      }
      left = clamp16((a * volume_left) >> 8);
      right = clamp16((b * volume_right) >> 8);
   }

   put32(&block[AESND_CURRENT], current);
   put16(&block[AESND_COUNTER], counter);
   put16(&block[AESND_LEFT], (uint32_t) left);
   put16(&block[AESND_RIGHT], (uint32_t) right);
}

/* ---- Mails ---- */

/* What a mail asks for, in either program's numbers. */
typedef enum command
{
   COMMAND_UNKNOWN,
   COMMAND_ADDRESS,
   COMMAND_FIRST,
   COMMAND_FIRST_OVER_OUTPUT,
   COMMAND_NEXT,
   COMMAND_SEND,
   COMMAND_END
} command;

static command
asnd_command(uint32_t mail)
{
   switch (mail & 0xFFFFu) { /* the program ignores the high half */
   case 0x0123u: return COMMAND_ADDRESS;
   case 0x0111u: return COMMAND_FIRST;
   case 0x0112u: return COMMAND_FIRST_OVER_OUTPUT;
   case 0x0222u: return COMMAND_NEXT;
   case 0x0666u: return COMMAND_SEND;
   case 0x0999u: return COMMAND_END;
   default: return COMMAND_UNKNOWN;
   }
}

static command
aesnd_command(uint32_t mail)
{
   switch (mail) {
   case 0xFACE0080u: return COMMAND_ADDRESS;
   case 0xFACE0010u: return COMMAND_FIRST;
   case 0xFACE0020u: return COMMAND_NEXT;
   case 0xFACE0100u: return COMMAND_SEND;
   case 0xFACEDEADu: return COMMAND_END;
   default: return COMMAND_UNKNOWN;
   }
}

/* Copy the mix between the program's memory and the output buffer. */
static void
transfer_mix(wii_dsp_mixer *mixer, wii_memory *memory, bool send)
{
   const uint32_t samples = (mixer->kind == WII_DSP_MIXER_ASND ? WII_DSP_MIXER_SAMPLES
                                                               : AESND_SAMPLES) * 2u;
   const uint32_t address = PHYSICAL(get32(mixer->block)); /* offset 0 in both */
   uint8_t bytes[sizeof(mixer->mix)];

   if (!send) {
      if (wii_mem_read_bytes(memory, address, bytes, samples * 2u)) {
         for (uint32_t i = 0; i < samples; i++) {
            mixer->mix[i] = (int16_t) get16(&bytes[i * 2u]);
         }
      }
      return;
   }
   for (uint32_t i = 0; i < samples; i++) {
      const int32_t value = mixer->mix[i];
      const uint32_t magnitude = (uint32_t) (value < 0 ? -value : value);
      if (magnitude > mixer->peak) {
         mixer->peak = magnitude;
      }
      put16(&bytes[i * 2u], (uint32_t) value);
   }
   wii_mem_write_bytes(memory, address, bytes, samples * 2u);
   mixer->outputs++;
}

wii_dsp_mixer_reply
wii_dsp_mixer_mail(wii_dsp_mixer *mixer, wii_memory *memory, uint32_t mail)
{
   if (!mixer || !memory || mixer->kind == WII_DSP_MIXER_NONE) {
      return WII_DSP_MIXER_SILENT;
   }
   if (mixer->address_next) {
      mixer->address_next = false;
      mixer->block_address = PHYSICAL(mail);
      return WII_DSP_MIXER_SILENT;
   }

   const bool asnd = mixer->kind == WII_DSP_MIXER_ASND;
   const command what = asnd ? asnd_command(mail) : aesnd_command(mail);
   switch (what) {
   case COMMAND_ADDRESS:
      mixer->address_next = true;
      return WII_DSP_MIXER_SILENT;
   case COMMAND_FIRST:
   case COMMAND_FIRST_OVER_OUTPUT:
   case COMMAND_NEXT:
      if (!wii_mem_read_bytes(memory, mixer->block_address, mixer->block,
                              sizeof(mixer->block))) {
         return WII_DSP_MIXER_DONE;
      }
      if (what == COMMAND_FIRST) {
         memset(mixer->mix, 0, sizeof(mixer->mix));
      } else if (what == COMMAND_FIRST_OVER_OUTPUT) {
         transfer_mix(mixer, memory, false);
      }
      if (asnd) {
         asnd_mix(mixer, memory);
      } else {
         aesnd_mix(mixer, memory);
      }
      wii_mem_write_bytes(memory, mixer->block_address, mixer->block, sizeof(mixer->block));
      mixer->voices++;
      return WII_DSP_MIXER_DONE;
   case COMMAND_SEND:
      transfer_mix(mixer, memory, true);
      return WII_DSP_MIXER_DONE;
   case COMMAND_END:
      return WII_DSP_MIXER_ENDED;
   default:
      mixer->unknown++;
      /* ASND answers what it does not know; AESND does not. */
      return asnd ? WII_DSP_MIXER_DONE : WII_DSP_MIXER_SILENT;
   }
}
