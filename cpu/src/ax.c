/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/ax.h"

#include <string.h>

/* Offsets in the full AXWii parameter block. ax.h documents them for tests
 * and tooling; the local names keep the mixer code readable. */
#define PB_NEXT        WII_AX_WII_PB_NEXT
#define PB_THIS        WII_AX_WII_PB_THIS
#define PB_SRC_TYPE    WII_AX_WII_PB_SRC_TYPE
#define PB_MIXER_CTRL  WII_AX_WII_PB_MIXER_CONTROL
#define PB_RUNNING     WII_AX_WII_PB_RUNNING
#define PB_IS_STREAM   WII_AX_WII_PB_IS_STREAM
#define PB_MIXER       WII_AX_WII_PB_MIXER
#define PB_DPOP        WII_AX_WII_PB_DPOP
#define PB_UPDATES     WII_AX_WII_PB_UPDATES
#define PB_VOLUME      WII_AX_WII_PB_VOLUME
#define PB_AUDIO       WII_AX_WII_PB_AUDIO
#define PB_ADPCM       WII_AX_WII_PB_ADPCM
#define PB_SRC         WII_AX_WII_PB_SRC
#define PB_ADPCM_LOOP  WII_AX_WII_PB_ADPCM_LOOP
#define PB_LPF         WII_AX_WII_PB_LPF
#define PB_FILTER      WII_AX_WII_PB_FILTER
#define PB_REMOTE      WII_AX_WII_PB_REMOTE
#define PB_REMOTE_MIX  WII_AX_WII_PB_REMOTE_MIXER
#define PB_REMOTE_DPOP WII_AX_WII_PB_REMOTE_DPOP
#define PB_REMOTE_SRC  WII_AX_WII_PB_REMOTE_SRC
#define PB_REMOTE_IIR  WII_AX_WII_PB_REMOTE_IIR
#define PB_WORDS       WII_AX_WII_PB_WORDS

/* PBMixerWii channel order. */
enum
{
   AX_MAIN_L = 0,
   AX_MAIN_R,
   AX_AUXA_L,
   AX_AUXA_R,
   AX_AUXB_L,
   AX_AUXB_R,
   AX_AUXC_L,
   AX_AUXC_R,
   AX_MAIN_S,
   AX_AUXA_S,
   AX_AUXB_S,
   AX_AUXC_S,
   AX_CHANNELS
};

/* PBDpopWii stores the left channels together, then the right channels, then
 * the surrounds, so depop values cannot be indexed like the mixer. */
static const uint8_t s_dpop_offset[AX_CHANNELS] = {
   PB_DPOP + 0,  /* main left */
   PB_DPOP + 4,  /* main right */
   PB_DPOP + 1,  /* aux A left */
   PB_DPOP + 5,  /* aux A right */
   PB_DPOP + 2,  /* aux B left */
   PB_DPOP + 6,  /* aux B right */
   PB_DPOP + 3,  /* aux C left */
   PB_DPOP + 7,  /* aux C right */
   PB_DPOP + 8,  /* main surround */
   PB_DPOP + 9,  /* aux A surround */
   PB_DPOP + 10, /* aux B surround */
   PB_DPOP + 11, /* aux C surround */
};

/* PBDpopWM has main0..3 followed by aux0..3. */
static const uint8_t s_remote_dpop_offset[8] = { 0, 4, 1, 5, 2, 6, 3, 7 };

/* Mix control bits, one per mixer channel, and one ramp bit for each. */
#define MIX_ON(ch)  (1u << (ch))
#define MIX_RAMP(ch) (1u << (16 + (ch)))

typedef struct ax_accel
{
   wii_memory *memory;
   uint16_t *pb;
   uint32_t start;
   uint32_t end;
   uint32_t current;
   uint16_t format;
   int16_t coefs[16];
   int16_t gain;
   int16_t yn1;
   int16_t yn2;
   uint16_t pred_scale;
   uint16_t loop_pred_scale;
   int16_t loop_yn1;
   int16_t loop_yn2;
   bool loop;
   bool stream;
   bool stopped;
   bool ended;
} ax_accel;

typedef struct ax_frame
{
   int32_t *mix[AX_CHANNELS];
   int32_t *wm[8];
} ax_frame;

static uint16_t
pb_u16(const uint16_t *pb, unsigned offset)
{
   return pb[offset];
}

static int16_t
pb_s16(const uint16_t *pb, unsigned offset)
{
   return (int16_t) pb[offset];
}

static int16_t
clamp_s16(int64_t value)
{
   if (value < -32768) {
      return -32768;
   }
   if (value > 32767) {
      return 32767;
   }
   return (int16_t) value;
}

/* RAM behind an address in a command list or a voice. The AX library sends
 * physical addresses, which wii_mem_ram() leaves to the slower lookup. */
static uint8_t *
ax_ram(const wii_memory *memory, uint32_t address, uint32_t size)
{
   return wii_mem_ram(memory, address < 0x20000000u ? address | 0x80000000u : address, size);
}

/* The four copies below go straight to RAM when the whole range is there. The
 * mixer moves thousands of words for each 3 ms frame, so looking up every one
 * costs more than the mixing. */
static bool
read_words(wii_memory *memory, uint32_t address, uint16_t *words, unsigned count)
{
   const uint8_t *ram = ax_ram(memory, address, count * 2u);
   if (ram) {
      for (unsigned i = 0; i < count; i++) {
         words[i] = (uint16_t) wii_mem_load_be(ram + i * 2u, 2);
      }
      return true;
   }
   for (unsigned i = 0; i < count; i++) {
      uint32_t value = 0;
      if (!wii_mem_read(memory, address + i * 2u, 2, &value)) {
         return false;
      }
      words[i] = (uint16_t) value;
   }
   return true;
}

static bool
write_words(wii_memory *memory, uint32_t address, const uint16_t *words, unsigned count)
{
   uint8_t *ram = ax_ram(memory, address, count * 2u);
   if (ram) {
      for (unsigned i = 0; i < count; i++) {
         wii_mem_store_be(ram + i * 2u, 2, words[i]);
      }
      return true;
   }
   for (unsigned i = 0; i < count; i++) {
      if (!wii_mem_write(memory, address + i * 2u, 2, words[i])) {
         return false;
      }
   }
   return true;
}

static bool
read_i32_block(wii_memory *memory, uint32_t address, int32_t *out, unsigned count)
{
   const uint8_t *ram = ax_ram(memory, address, count * 4u);
   if (ram) {
      for (unsigned i = 0; i < count; i++) {
         out[i] = (int32_t) wii_mem_load_be(ram + i * 4u, 4);
      }
      return true;
   }
   for (unsigned i = 0; i < count; i++) {
      uint32_t value = 0;
      if (!wii_mem_read(memory, address + i * 4u, 4, &value)) {
         return false;
      }
      out[i] = (int32_t) value;
   }
   return true;
}

static bool
write_i32_block(wii_memory *memory, uint32_t address, const int32_t *in, unsigned count)
{
   uint8_t *ram = ax_ram(memory, address, count * 4u);
   if (ram) {
      for (unsigned i = 0; i < count; i++) {
         wii_mem_store_be(ram + i * 4u, 4, (uint32_t) in[i]);
      }
      return true;
   }
   for (unsigned i = 0; i < count; i++) {
      if (!wii_mem_write(memory, address + i * 4u, 4, (uint32_t) in[i])) {
         return false;
      }
   }
   return true;
}

/* Read and write the guest's parameter block into the full in-host layout.
 * The ucode versions differ in two places: the per-millisecond update
 * records and the size of the high-pass/biquad union. */
static bool
pb_read(wii_memory *memory, uint32_t address, const wii_ax *ax, uint16_t *pb)
{
   if (ax->variant != WII_AX_VARIANT_WII) {
      return false;
   }

   const unsigned filter = ax->wii_small_filter ? 4u : 10u;
   unsigned guest = 0;

   memset(pb, 0, PB_WORDS * sizeof(pb[0]));
   if (!read_words(memory, address + guest * 2u, &pb[PB_NEXT], PB_NEXT + 53u)) {
      return false;
   }
   guest += 53u;
   if (ax->wii_updates) {
      if (!read_words(memory, address + guest * 2u, &pb[PB_UPDATES], 5)) {
         return false;
      }
      guest += 5u;
   }
   if (!read_words(memory, address + guest * 2u, &pb[PB_VOLUME], 44)) {
      return false;
   }
   guest += 44u;
   if (!read_words(memory, address + guest * 2u, &pb[PB_FILTER], filter)) {
      return false;
   }
   guest += filter;
   return read_words(memory, address + guest * 2u, &pb[PB_REMOTE], 35);
}

static bool
pb_write(wii_memory *memory, uint32_t address, const wii_ax *ax, const uint16_t *pb)
{
   if (ax->variant != WII_AX_VARIANT_WII) {
      return false;
   }

   const unsigned filter = ax->wii_small_filter ? 4u : 10u;
   unsigned guest = 0;

   if (!write_words(memory, address + guest * 2u, &pb[PB_NEXT], 53)) {
      return false;
   }
   guest += 53u;
   if (ax->wii_updates) {
      if (!write_words(memory, address + guest * 2u, &pb[PB_UPDATES], 5)) {
         return false;
      }
      guest += 5u;
   }
   if (!write_words(memory, address + guest * 2u, &pb[PB_VOLUME], 44)) {
      return false;
   }
   guest += 44u;
   if (!write_words(memory, address + guest * 2u, &pb[PB_FILTER], filter)) {
      return false;
   }
   guest += filter;
   return write_words(memory, address + guest * 2u, &pb[PB_REMOTE], 35);
}

/* Whether a voice does nothing this frame: it is stopped and no update record
 * can start it. Its block would be written back as it was read, so the caller
 * goes on to `next`. The AX library sends its whole pool of voices in every
 * list, and most are stopped. False also when the block is not all in RAM. */
static bool
pb_is_idle(wii_memory *memory, uint32_t address, const wii_ax *ax, uint32_t *next)
{
   if (ax->variant != WII_AX_VARIANT_WII) {
      return false;
   }

   const unsigned words = PB_WORDS - (ax->wii_updates ? 0u : 5u) -
                          (ax->wii_small_filter ? 6u : 0u);
   const uint8_t *pb = ax_ram(memory, address, words * 2u);
   if (!pb || wii_mem_load_be(pb + PB_RUNNING * 2u, 2) == 1) {
      return false;
   }
   if (ax->wii_updates) {
      for (unsigned millisecond = 0; millisecond < 3; millisecond++) {
         if (wii_mem_load_be(pb + (PB_UPDATES + millisecond) * 2u, 2) != 0) {
            return false;
         }
      }
   }
   /* The address is only 16-bit aligned. */
   *next = (wii_mem_load_be(pb + PB_NEXT * 2u, 2) << 16) |
           wii_mem_load_be(pb + (PB_NEXT + 1u) * 2u, 2);
   return true;
}

static void
volume_ramp(uint16_t *out, uint16_t from, uint16_t to, unsigned count)
{
   /* AX interpolates the volume for each sample; a float accumulator matches
    * the ucode's own arithmetic closely enough and keeps the code short. */
   float current = from;
   for (unsigned i = 0; i < count; i++) {
      current += ((float) to - (float) from) / (float) count;
      out[i] = (uint16_t) current;
   }
}

static uint32_t
convert_mixer_control(uint32_t control)
{
   uint32_t mix = 0;

   if (control & 0x00000001u) {
      mix |= MIX_ON(AX_MAIN_L);
   }
   if (control & 0x00000002u) {
      mix |= MIX_ON(AX_MAIN_R);
   }
   if (control & 0x00000004u) {
      mix |= MIX_ON(AX_MAIN_L) | MIX_ON(AX_MAIN_R) |
             MIX_RAMP(AX_MAIN_L) | MIX_RAMP(AX_MAIN_R);
   }
   if (control & 0x00000008u) {
      mix |= MIX_ON(AX_MAIN_S);
   }
   if (control & 0x00000010u) {
      mix |= MIX_ON(AX_MAIN_S) | MIX_RAMP(AX_MAIN_S);
   }

   if (control & 0x00010000u) {
      mix |= MIX_ON(AX_AUXA_L);
   }
   if (control & 0x00020000u) {
      mix |= MIX_ON(AX_AUXA_R);
   }
   if (control & 0x00040000u) {
      mix |= MIX_ON(AX_AUXA_L) | MIX_ON(AX_AUXA_R) |
             MIX_RAMP(AX_AUXA_L) | MIX_RAMP(AX_AUXA_R);
   }
   if (control & 0x00080000u) {
      mix |= MIX_ON(AX_AUXA_S);
   }
   if (control & 0x00100000u) {
      mix |= MIX_ON(AX_AUXA_S) | MIX_RAMP(AX_AUXA_S);
   }

   if (control & 0x00200000u) {
      mix |= MIX_ON(AX_AUXB_L);
   }
   if (control & 0x00400000u) {
      mix |= MIX_ON(AX_AUXB_R);
   }
   if (control & 0x00800000u) {
      mix |= MIX_ON(AX_AUXB_L) | MIX_ON(AX_AUXB_R) |
             MIX_RAMP(AX_AUXB_L) | MIX_RAMP(AX_AUXB_R);
   }
   if (control & 0x01000000u) {
      mix |= MIX_ON(AX_AUXB_S);
   }
   if (control & 0x02000000u) {
      mix |= MIX_ON(AX_AUXB_S) | MIX_RAMP(AX_AUXB_S);
   }

   if (control & 0x04000000u) {
      mix |= MIX_ON(AX_AUXC_L);
   }
   if (control & 0x08000000u) {
      mix |= MIX_ON(AX_AUXC_R);
   }
   if (control & 0x10000000u) {
      mix |= MIX_ON(AX_AUXC_L) | MIX_ON(AX_AUXC_R) |
             MIX_RAMP(AX_AUXC_L) | MIX_RAMP(AX_AUXC_R);
   }
   if (control & 0x20000000u) {
      mix |= MIX_ON(AX_AUXC_S);
   }
   if (control & 0x40000000u) {
      mix |= MIX_ON(AX_AUXC_S) | MIX_RAMP(AX_AUXC_S);
   }

   return mix;
}

static void
mix_add(int32_t *out,
        const int16_t *input,
        unsigned count,
        uint16_t *volume,
        int16_t delta,
        bool ramp,
        int16_t *dpop)
{
   if (!ramp) {
      delta = 0;
   }
   uint16_t level = *volume;
   int32_t mixed = *dpop;
   for (unsigned i = 0; i < count; i++) {
      /* A signed times an unsigned 16-bit value fits in 32 bits. */
      mixed = (input[i] * (int32_t) level) >> 15;
      mixed = mixed < -32768 ? -32768 : mixed > 32767 ? 32767 : mixed;
      out[i] += mixed;
      level = (uint16_t) (level + delta);
   }
   *volume = level;
   *dpop = (int16_t) mixed;
}

static void
low_pass_filter(int16_t *samples, unsigned count, uint16_t *filter)
{
   int16_t yn1 = (int16_t) filter[1];
   const int32_t a0 = filter[2];
   const int32_t b0 = (int16_t) filter[3];

   for (unsigned i = 0; i < count; i++) {
      yn1 = clamp_s16((a0 * (int32_t) samples[i] + b0 * (int32_t) yn1) >> 15);
      samples[i] = yn1;
   }
   filter[1] = (uint16_t) yn1;
}

static void
biquad_filter(int16_t *samples, unsigned count, uint16_t *filter)
{
   int16_t xn1 = (int16_t) filter[1];
   int16_t xn2 = (int16_t) filter[2];
   int16_t yn1 = (int16_t) filter[3];
   int16_t yn2 = (int16_t) filter[4];
   const int32_t b0 = (int16_t) filter[5];
   const int32_t b1 = (int16_t) filter[6];
   const int32_t b2 = (int16_t) filter[7];
   const int32_t a1 = (int16_t) filter[8];
   const int32_t a2 = (int16_t) filter[9];

   for (unsigned i = 0; i < count; i++) {
      const int16_t xn0 = samples[i];
      int64_t value = b0 * (int32_t) xn0 + b1 * (int32_t) xn1 + b2 * (int32_t) xn2 +
                      a1 * (int32_t) yn1 + a2 * (int32_t) yn2;
      value <<= 2;
      if (value & 0x10000) {
         value += 0x8000;
      } else {
         value += 0x7fff;
      }
      value >>= 16;
      const int16_t yn0 = clamp_s16(value);
      xn2 = xn1;
      yn2 = yn1;
      xn1 = xn0;
      yn1 = yn0;
      samples[i] = yn0;
   }

   filter[1] = (uint16_t) xn1;
   filter[2] = (uint16_t) xn2;
   filter[3] = (uint16_t) yn1;
   filter[4] = (uint16_t) yn2;
}

/* A sample's bytes, or 0 where there is no memory. */
static uint32_t
accel_load(const ax_accel *accel, uint32_t address, unsigned size)
{
   const uint8_t *ram = ax_ram(accel->memory, address, size);
   if (ram) {
      return wii_mem_load_be(ram, size);
   }
   uint32_t value = 0;
   return wii_mem_read(accel->memory, address, size, &value) ? value : 0;
}

/* Decode one sample from the parameter block's audio stream. */
static int16_t
accel_read(ax_accel *accel)
{
   if (accel->stopped) {
      return 0;
   }

   const unsigned decode = (accel->format >> 2) & 3u;
   unsigned step = 2;
   int coef1 = 0;
   int coef2 = 0;
   if (decode == 0) {
      const unsigned index = (accel->pred_scale >> 4) & 7u;
      coef1 = accel->coefs[index * 2u];
      coef2 = accel->coefs[index * 2u + 1u];
   }

   int16_t value = 0;
   if (decode == 0) {
      /* 4-bit ADPCM, two samples per byte. */
      const uint32_t byte = accel_load(accel, accel->current >> 1, 1);
      unsigned raw = (accel->current & 1u) ? (byte & 0x0fu) : (byte >> 4);
      const int scale = 1 << (accel->pred_scale & 0x0fu);
      if (raw >= 8u) {
         raw -= 16u;
      }
      const int32_t value32 = scale * (int32_t) (int) raw +
                              ((0x400 + coef1 * accel->yn1 + coef2 * accel->yn2) >> 11);
      value = clamp_s16(value32);
      accel->yn2 = accel->yn1;
      accel->yn1 = value;
      accel->current += 1u;

      /* A block header sits at each 16-nibble boundary; the first block's
       * prediction state comes from the parameter block. */
      if ((accel->end & 0xfu) == 0u && accel->current == accel->end) {
         accel->current = accel->start + 1u;
      } else if ((accel->end & 0xfu) == 1u && accel->current == accel->end - 1u) {
         accel->current = accel->start;
      } else if ((accel->current & 15u) == 0u) {
         accel->pred_scale = (uint16_t) accel_load(accel, (accel->current & ~15u) >> 1, 2);
         accel->current += 2u;
         step += 2u;
      }
   } else if (decode == 2) {
      /* 8- or 16-bit PCM. The format's gain scale selects the shift. */
      const unsigned gain_scale = (accel->format >> 4) & 3u;
      const unsigned shift = gain_scale == 1u ? 0u : gain_scale == 2u ? 16u : 11u;
      const uint32_t raw = (accel->format & 3u) == 1u
                              ? accel_load(accel, accel->current, 1)
                              : accel_load(accel, accel->current * 2u, 2);
      const int32_t value32 = ((int32_t) accel->gain * (int32_t) (int16_t) raw >> shift) +
                              ((coef1 * accel->yn1) >> shift) +
                              ((coef2 * accel->yn2) >> shift);
      value = (int16_t) value32;
      accel->yn2 = accel->yn1;
      accel->yn1 = value;
      accel->current += 1u;
   } else {
      value = 0;
   }

   if (accel->current == accel->end + step - 1u) {
      accel->current = accel->start;
      accel->stopped = true;
      if (accel->loop) {
         accel->pred_scale = accel->loop_pred_scale;
         if (!accel->stream) {
            accel->yn1 = accel->loop_yn1;
            accel->yn2 = accel->loop_yn2;
         }
         accel->stopped = false;
      } else {
         accel->ended = true;
      }
   }

   return value;
}

/* Linear interpolation, used for every AXWii source. Polyphase coefficients
 * live in the DSP's DROM and are not required here: the ucode falls back to
 * linear interpolation when the host has no coefficient table either. */
static void
resample(ax_accel *accel,
         int16_t *output,
         unsigned count,
         int16_t *last_samples,
         uint32_t *fraction,
         uint32_t ratio,
         unsigned source_type)
{
   if (source_type == 2) {
      /* Nearest: read one sample per output sample. */
      for (unsigned i = 0; i < count; i++) {
         output[i] = accel_read(accel);
      }
      if (count >= 4) {
         memcpy(last_samples, output + count - 4, 4 * sizeof(int16_t));
      }
      return;
   }

   int16_t history[4] = { last_samples[0], last_samples[1], last_samples[2], last_samples[3] };
   uint32_t index = 0;
   uint32_t position = *fraction;

   for (unsigned i = 0; i < count; i++) {
      position += ratio;
      while (position >= 0x10000u) {
         history[index++ & 3u] = accel_read(accel);
         position -= 0x10000u;
      }

      const uint16_t frac = (uint16_t) (position & 0xffffu);
      if (frac) {
         const int32_t s0 = history[index++ & 3u];
         const int32_t s1 = history[index++ & 3u];
         const uint16_t inv = (uint16_t) (0u - frac);
         output[i] = (int16_t) ((s0 * (int32_t) inv + s1 * (int32_t) frac) >> 16);
         index += 2u;
      } else {
         output[i] = history[index++ & 3u];
         index += 3u;
      }
   }

   last_samples[3] = history[--index & 3u];
   last_samples[2] = history[--index & 3u];
   last_samples[1] = history[--index & 3u];
   last_samples[0] = history[--index & 3u];
   *fraction = position & 0xffffu;
}

/* Read the frame's samples, resampling from the voice's rate. */
static void
get_input_samples(wii_memory *memory, uint16_t *pb, int16_t *samples, unsigned count)
{
   ax_accel accel;
   memset(&accel, 0, sizeof(accel));

   accel.memory = memory;
   accel.pb = pb;
   accel.start = ((uint32_t) pb_u16(pb, PB_AUDIO + 2) << 16) | pb_u16(pb, PB_AUDIO + 3);
   accel.end = ((uint32_t) pb_u16(pb, PB_AUDIO + 4) << 16) | pb_u16(pb, PB_AUDIO + 5);
   accel.current = ((uint32_t) pb_u16(pb, PB_AUDIO + 6) << 16) | pb_u16(pb, PB_AUDIO + 7);
   accel.loop = pb_u16(pb, PB_AUDIO) != 0;
   accel.format = pb_u16(pb, PB_AUDIO + 1);
   for (unsigned i = 0; i < 16; i++) {
      accel.coefs[i] = pb_s16(pb, PB_ADPCM + i);
   }
   accel.gain = pb_s16(pb, PB_ADPCM + 16);
   accel.pred_scale = pb_u16(pb, PB_ADPCM + 17);
   accel.yn1 = pb_s16(pb, PB_ADPCM + 18);
   accel.yn2 = pb_s16(pb, PB_ADPCM + 19);
   accel.loop_pred_scale = pb_u16(pb, PB_ADPCM_LOOP);
   accel.loop_yn1 = pb_s16(pb, PB_ADPCM_LOOP + 1);
   accel.loop_yn2 = pb_s16(pb, PB_ADPCM_LOOP + 2);
   accel.stream = pb_u16(pb, PB_IS_STREAM) != 0;

   int16_t last[4] = {
      pb_s16(pb, PB_SRC + 3),
      pb_s16(pb, PB_SRC + 4),
      pb_s16(pb, PB_SRC + 5),
      pb_s16(pb, PB_SRC + 6),
   };
   uint32_t fraction = pb_u16(pb, PB_SRC + 2);
   const uint32_t ratio = ((uint32_t) pb_u16(pb, PB_SRC) << 16) | pb_u16(pb, PB_SRC + 1);

   resample(&accel, samples, count, last, &fraction, ratio, pb_u16(pb, PB_SRC_TYPE));

   pb[PB_AUDIO + 6] = (uint16_t) (accel.current >> 16);
   pb[PB_AUDIO + 7] = (uint16_t) accel.current;
   pb[PB_ADPCM + 17] = accel.pred_scale;
   pb[PB_ADPCM + 18] = (uint16_t) accel.yn1;
   pb[PB_ADPCM + 19] = (uint16_t) accel.yn2;
   pb[PB_SRC + 2] = (uint16_t) fraction;
   pb[PB_SRC + 3] = (uint16_t) last[0];
   pb[PB_SRC + 4] = (uint16_t) last[1];
   pb[PB_SRC + 5] = (uint16_t) last[2];
   pb[PB_SRC + 6] = (uint16_t) last[3];
   if (accel.ended) {
      pb[PB_RUNNING] = 0;
   }
}

/* Resample a host sample array; the Wiimote path reads from the frame we just
 * mixed instead of guest memory. */
static void
resample_array(const int16_t *input,
               unsigned input_count,
               int16_t *output,
               unsigned output_count,
               int16_t *last_samples,
               uint16_t *fraction)
{
   static const uint32_t ratio = 0x55555u; /* 96 / 18 */
   int16_t history[4] = { last_samples[0], last_samples[1], last_samples[2], last_samples[3] };
   uint32_t index = 0;
   uint32_t position = *fraction;
   unsigned read = 0;

   for (unsigned i = 0; i < output_count; i++) {
      position += ratio;
      while (position >= 0x10000u) {
         history[index++ & 3u] = read < input_count ? input[read] : 0;
         read++;
         position -= 0x10000u;
      }

      const uint16_t frac = (uint16_t) (position & 0xffffu);
      if (frac) {
         const int32_t s0 = history[index++ & 3u];
         const int32_t s1 = history[index++ & 3u];
         const uint16_t inv = (uint16_t) (0u - frac);
         output[i] = (int16_t) ((s0 * (int32_t) inv + s1 * (int32_t) frac) >> 16);
         index += 2u;
      } else {
         output[i] = history[index++ & 3u];
         index += 3u;
      }
   }

   last_samples[3] = history[--index & 3u];
   last_samples[2] = history[--index & 3u];
   last_samples[1] = history[--index & 3u];
   last_samples[0] = history[--index & 3u];
   *fraction = (uint16_t) (position & 0xffffu);
}

/* Process one frame of a voice and mix it into the selected buffers. */
static void
process_voice(wii_ax *ax,
              wii_memory *memory,
              uint16_t *pb,
              ax_frame *frame,
              unsigned count,
              unsigned wm_count,
              uint32_t mixer)
{
   if (pb_u16(pb, PB_RUNNING) != 1) {
      return;
   }

   int16_t samples[WII_AX_FRAME_SAMPLES];
   get_input_samples(memory, pb, samples, count);
   for (unsigned i = 0; i < count; i++) {
      const int32_t sample = samples[i];
      const uint32_t magnitude = (uint32_t) (sample < 0 ? -sample : sample);
      if (magnitude > ax->input_peak) {
         ax->input_peak = magnitude;
      }
      if (sample != 0) {
         ax->nonzero_inputs++;
      }
   }

   uint16_t volume = pb_u16(pb, PB_VOLUME);
   const int16_t delta = pb_s16(pb, PB_VOLUME + 1);
   for (unsigned i = 0; i < count; i++) {
      samples[i] = clamp_s16(((int32_t) samples[i] * (int32_t) volume) >> 15);
      volume = (uint16_t) (volume + delta);
   }
   pb[PB_VOLUME] = volume;

   if (pb_u16(pb, PB_LPF) != 0) {
      low_pass_filter(samples, count, &pb[PB_LPF]);
   }
   if (pb[PB_FILTER] != 0) {
      /* The short layout only has the high-pass header; a biquad is present
       * when the ucode is one of the newer ones. */
      if (pb_u16(pb, PB_FILTER) == 2) {
         biquad_filter(samples, count, &pb[PB_FILTER]);
      }
   }

   memset(&pb[PB_DPOP], 0, AX_CHANNELS * sizeof(uint16_t));
   memset(&pb[PB_REMOTE_DPOP], 0, 8 * sizeof(uint16_t));

   for (unsigned channel = 0; channel < AX_CHANNELS; channel++) {
      if (!(mixer & MIX_ON(channel))) {
         continue;
      }
      mix_add(frame->mix[channel], samples, count,
              &pb[PB_MIXER + channel * 2u],
              pb_s16(pb, PB_MIXER + channel * 2u + 1u),
              (mixer & MIX_RAMP(channel)) != 0,
              (int16_t *) &pb[s_dpop_offset[channel]]);
   }
   if (mixer != 0) {
      ax->mixed_voices++;
   }

   if (pb_u16(pb, PB_REMOTE) != 0) {
      if (pb_u16(pb, PB_REMOTE_IIR) != 0) {
         if (pb_u16(pb, PB_REMOTE_IIR) == 2) {
            biquad_filter(samples, count, &pb[PB_REMOTE_IIR]);
         } else {
            low_pass_filter(samples, count, &pb[PB_REMOTE_IIR]);
         }
      }

      int16_t wm_samples[WII_AX_WM_SAMPLES];
      int16_t last[4] = {
         pb_s16(pb, PB_REMOTE_SRC + 1),
         pb_s16(pb, PB_REMOTE_SRC + 2),
         pb_s16(pb, PB_REMOTE_SRC + 3),
         pb_s16(pb, PB_REMOTE_SRC + 4),
      };
      uint16_t fraction = pb_u16(pb, PB_REMOTE_SRC);
      resample_array(samples, count, wm_samples, wm_count, last, &fraction);
      pb[PB_REMOTE_SRC] = fraction;
      pb[PB_REMOTE_SRC + 1] = (uint16_t) last[0];
      pb[PB_REMOTE_SRC + 2] = (uint16_t) last[1];
      pb[PB_REMOTE_SRC + 3] = (uint16_t) last[2];
      pb[PB_REMOTE_SRC + 4] = (uint16_t) last[3];

      const uint16_t wm_control = pb_u16(pb, PB_REMOTE_MIX - 1u);
      for (unsigned channel = 0; channel < 8; channel++) {
         if (((wm_control >> (2u * channel)) & 3u) == 0) {
            continue;
         }
         mix_add(frame->wm[channel], wm_samples, wm_count,
                 &pb[PB_REMOTE_MIX + channel * 2u],
                 pb_s16(pb, PB_REMOTE_MIX + channel * 2u + 1u),
                 ((wm_control >> (2u * channel)) & 2u) != 0,
                 (int16_t *) &pb[PB_REMOTE_DPOP + s_remote_dpop_offset[channel]]);
      }
   }
}

static void
apply_updates(wii_memory *memory, uint16_t *pb, unsigned millisecond)
{
   uint32_t start = 0;
   for (unsigned i = 0; i < millisecond; i++) {
      start += pb_u16(pb, PB_UPDATES + i);
   }
   if (start >= 32u) {
      return;
   }
   const unsigned count = pb_u16(pb, PB_UPDATES + millisecond);
   if (count > 32u - start) {
      return;
   }
   const uint32_t address = ((uint32_t) pb_u16(pb, PB_UPDATES + 3) << 16) |
                            pb_u16(pb, PB_UPDATES + 4);
   for (unsigned i = 0; i < count; i++) {
      uint32_t offset = 0;
      uint32_t value = 0;
      if (!wii_mem_read(memory, address + (start + i) * 4u, 2, &offset) ||
          !wii_mem_read(memory, address + (start + i) * 4u + 2u, 2, &value)) {
         return;
      }
      if (offset < PB_WORDS) {
         pb[offset] = (uint16_t) value;
      }
   }
}

static void
process_pb_list(wii_ax *ax, wii_memory *memory, uint32_t address)
{
   ax_frame frame;
   frame.mix[AX_MAIN_L] = ax->main_left;
   frame.mix[AX_MAIN_R] = ax->main_right;
   frame.mix[AX_MAIN_S] = ax->main_surround;
   frame.mix[AX_AUXA_L] = ax->auxa_left;
   frame.mix[AX_AUXA_R] = ax->auxa_right;
   frame.mix[AX_AUXA_S] = ax->auxa_surround;
   frame.mix[AX_AUXB_L] = ax->auxb_left;
   frame.mix[AX_AUXB_R] = ax->auxb_right;
   frame.mix[AX_AUXB_S] = ax->auxb_surround;
   frame.mix[AX_AUXC_L] = ax->auxc_left;
   frame.mix[AX_AUXC_R] = ax->auxc_right;
   frame.mix[AX_AUXC_S] = ax->auxc_surround;
   frame.wm[0] = ax->wm_main[0];
   frame.wm[1] = ax->wm_aux[0];
   frame.wm[2] = ax->wm_main[1];
   frame.wm[3] = ax->wm_aux[1];
   frame.wm[4] = ax->wm_main[2];
   frame.wm[5] = ax->wm_aux[2];
   frame.wm[6] = ax->wm_main[3];
   frame.wm[7] = ax->wm_aux[3];

   for (unsigned guard = 0; address && guard < 256; guard++) {
      uint16_t pb[PB_WORDS];
      uint32_t next = 0;
      if (pb_is_idle(memory, address, ax, &next)) {
         ax->voices++;
         address = next;
         continue;
      }
      if (!pb_read(memory, address, ax, pb)) {
         return;
      }

      const uint32_t mixer = convert_mixer_control(
         ((uint32_t) pb_u16(pb, PB_MIXER_CTRL) << 16) | pb_u16(pb, PB_MIXER_CTRL + 1));

      if (pb_u16(pb, PB_RUNNING) == 1) {
         ax->running_voices++;
         if (ax->running_voices == 1) {
            ax->sample_address = ((uint32_t) pb_u16(pb, PB_AUDIO + 6) << 16) |
                                 pb_u16(pb, PB_AUDIO + 7);
            ax->sample_format_seen = pb_u16(pb, PB_AUDIO + 1);
         }
      }

      if (ax->wii_updates &&
          (pb_u16(pb, PB_UPDATES) || pb_u16(pb, PB_UPDATES + 1) ||
           pb_u16(pb, PB_UPDATES + 2))) {
         for (unsigned millisecond = 0; millisecond < 3; millisecond++) {
            ax_frame part = frame;
            for (unsigned channel = 0; channel < AX_CHANNELS; channel++) {
               part.mix[channel] += millisecond * 32u;
            }
            for (unsigned channel = 0; channel < 8; channel++) {
               part.wm[channel] += millisecond * 6u;
            }
            apply_updates(memory, pb, millisecond);
            process_voice(ax, memory, pb, &part, 32, 6, mixer);
         }
      } else {
         process_voice(ax, memory, pb, &frame, WII_AX_FRAME_SAMPLES, WII_AX_WM_SAMPLES, mixer);
      }

      if (!pb_write(memory, address, ax, pb)) {
         return;
      }
      ax->voices++;
      address = ((uint32_t) pb_u16(pb, PB_NEXT) << 16) | pb_u16(pb, PB_NEXT + 1);
   }
}

static void
setup_processing(wii_ax *ax, wii_memory *memory, uint32_t address)
{
   int32_t *buffers[20] = {
      ax->main_left, ax->main_right, ax->main_surround,
      ax->auxa_left, ax->auxa_right, ax->auxa_surround,
      ax->auxb_left, ax->auxb_right, ax->auxb_surround,
      ax->auxc_left, ax->auxc_right, ax->auxc_surround,
      ax->wm_main[0], ax->wm_aux[0],
      ax->wm_main[1], ax->wm_aux[1],
      ax->wm_main[2], ax->wm_aux[2],
      ax->wm_main[3], ax->wm_aux[3],
   };
   uint16_t init[60];

   if (!read_words(memory, address, init, 60)) {
      return;
   }

   for (unsigned buffer = 0; buffer < 20; buffer++) {
      const int32_t value = (int32_t) (((uint32_t) init[buffer * 3u] << 16) |
                                       init[buffer * 3u + 1u]);
      const int16_t delta = (int16_t) init[buffer * 3u + 2u];
      const unsigned count = buffer < 12 ? WII_AX_FRAME_SAMPLES : WII_AX_WM_SAMPLES;
      for (unsigned i = 0; i < count; i++) {
         buffers[buffer][i] = value == 0 ? 0 : value + (int32_t) i * delta;
      }
   }
}

static void
add_add1_to_lr(wii_ax *ax, wii_memory *memory, uint32_t address)
{
   int32_t values[WII_AX_FRAME_SAMPLES];
   if (!read_i32_block(memory, address, values, WII_AX_FRAME_SAMPLES)) {
      return;
   }
   for (unsigned i = 0; i < WII_AX_FRAME_SAMPLES; i++) {
      ax->main_left[i] += values[i];
      ax->main_right[i] += values[i];
   }
}

static void
sub_add1_to_lr(wii_ax *ax, wii_memory *memory, uint32_t address)
{
   int32_t values[WII_AX_FRAME_SAMPLES];
   if (!read_i32_block(memory, address, values, WII_AX_FRAME_SAMPLES)) {
      return;
   }
   for (unsigned i = 0; i < WII_AX_FRAME_SAMPLES; i++) {
      ax->main_left[i] -= values[i];
      ax->main_right[i] += values[i];
   }
}

static void
add_sub2_to_lr(wii_ax *ax, wii_memory *memory, uint32_t address)
{
   int32_t values[WII_AX_FRAME_SAMPLES * 2];
   if (!read_i32_block(memory, address, values, WII_AX_FRAME_SAMPLES * 2u)) {
      return;
   }
   for (unsigned i = 0; i < WII_AX_FRAME_SAMPLES; i++) {
      ax->main_left[i] += values[i];
      ax->main_right[i] -= values[WII_AX_FRAME_SAMPLES + i];
   }
}

static void
mix_aux_samples(wii_ax *ax,
                wii_memory *memory,
                unsigned auxiliary,
                uint32_t write_address,
                uint32_t read_address,
                uint16_t volume)
{
   int32_t *auxiliary_buffers[3];
   if (auxiliary == 0) {
      auxiliary_buffers[0] = ax->auxa_left;
      auxiliary_buffers[1] = ax->auxa_right;
      auxiliary_buffers[2] = ax->auxa_surround;
   } else if (auxiliary == 1) {
      auxiliary_buffers[0] = ax->auxb_left;
      auxiliary_buffers[1] = ax->auxb_right;
      auxiliary_buffers[2] = ax->auxb_surround;
   } else {
      auxiliary_buffers[0] = ax->auxc_left;
      auxiliary_buffers[1] = ax->auxc_right;
      auxiliary_buffers[2] = ax->auxc_surround;
   }

   uint16_t ramp[WII_AX_FRAME_SAMPLES];
   volume_ramp(ramp, ax->last_aux_volume[auxiliary], volume, WII_AX_FRAME_SAMPLES);
   ax->last_aux_volume[auxiliary] = volume;

   if (write_address) {
      for (unsigned i = 0; i < 3; i++) {
         write_i32_block(memory, write_address + i * WII_AX_FRAME_SAMPLES * 4u,
                         auxiliary_buffers[i], WII_AX_FRAME_SAMPLES);
      }
   }

   if (read_address) {
      int32_t values[WII_AX_FRAME_SAMPLES];
      int32_t *main_buffers[3] = {
         ax->main_left, ax->main_right, ax->main_surround,
      };
      for (unsigned buffer = 0; buffer < 3; buffer++) {
         if (!read_i32_block(memory, read_address + buffer * WII_AX_FRAME_SAMPLES * 4u,
                             values, WII_AX_FRAME_SAMPLES)) {
            return;
         }
         for (unsigned i = 0; i < WII_AX_FRAME_SAMPLES; i++) {
            int64_t sample = values[i];
            sample *= ramp[i];
            main_buffers[buffer][i] += (int32_t) (sample >> 15);
         }
      }
   }
}

static void
upload_aux_mix_lrsc(wii_ax *ax,
                    wii_memory *memory,
                    unsigned auxiliary,
                    const uint32_t *addresses,
                    uint16_t volume)
{
   int32_t *left = auxiliary ? ax->auxb_left : ax->auxa_left;
   int32_t *right = auxiliary ? ax->auxb_right : ax->auxa_right;
   int32_t *surround = auxiliary ? ax->auxb_surround : ax->auxa_surround;
   int32_t *extra = auxiliary ? ax->auxc_surround : ax->auxc_right;

   write_i32_block(memory, addresses[0], left, WII_AX_FRAME_SAMPLES);
   write_i32_block(memory, addresses[0] + WII_AX_FRAME_SAMPLES * 4u, right,
                   WII_AX_FRAME_SAMPLES);
   write_i32_block(memory, addresses[0] + 2u * WII_AX_FRAME_SAMPLES * 4u, surround,
                   WII_AX_FRAME_SAMPLES);
   write_i32_block(memory, addresses[1], extra, WII_AX_FRAME_SAMPLES);

   uint16_t ramp[WII_AX_FRAME_SAMPLES];
   volume_ramp(ramp, ax->last_aux_volume[auxiliary], volume, WII_AX_FRAME_SAMPLES);
   ax->last_aux_volume[auxiliary] = volume;

   int32_t *destinations[4] = {
      ax->main_left, ax->main_right, ax->main_surround, ax->auxc_left,
   };
   int32_t values[WII_AX_FRAME_SAMPLES];
   for (unsigned destination = 0; destination < 4; destination++) {
      if (!read_i32_block(memory, addresses[2 + destination], values,
                          WII_AX_FRAME_SAMPLES)) {
         return;
      }
      for (unsigned i = 0; i < WII_AX_FRAME_SAMPLES; i++) {
         int64_t sample = values[i];
         sample *= ramp[i];
         destinations[destination][i] += (int32_t) (sample >> 15);
      }
   }
}

static void
run_compressor(wii_ax *ax,
               wii_memory *memory,
               uint16_t threshold,
               uint16_t release_frames,
               uint32_t table_address)
{
   bool triggered = false;
   for (unsigned i = 0; i < WII_AX_FRAME_SAMPLES; i++) {
      if (ax->main_left[i] > (int32_t) threshold ||
          ax->main_left[i] < -(int32_t) threshold ||
          ax->main_right[i] > (int32_t) threshold ||
          ax->main_right[i] < -(int32_t) threshold) {
         triggered = true;
         break;
      }
   }

   bool apply = triggered;
   uint32_t offset = 0;
   const uint32_t frame_bytes = WII_AX_FRAME_SAMPLES * sizeof(uint16_t);
   if (triggered) {
      offset = ax->compressor_position * frame_bytes;
      ax->compressor_position = release_frames;
   } else if (ax->compressor_position) {
      ax->compressor_position--;
      offset = (11u + ax->compressor_position) * frame_bytes;
      apply = true;
   }
   if (!apply) {
      return;
   }

   uint16_t ramp[WII_AX_FRAME_SAMPLES];
   if (!read_words(memory, table_address + offset, ramp, WII_AX_FRAME_SAMPLES)) {
      return;
   }
   for (unsigned i = 0; i < WII_AX_FRAME_SAMPLES; i++) {
      ax->main_left[i] = (int32_t) (((int64_t) ax->main_left[i] * ramp[i]) >> 15);
      ax->main_right[i] = (int32_t) (((int64_t) ax->main_right[i] * ramp[i]) >> 15);
   }
}

static void
put_be16(uint8_t *out, int16_t value)
{
   out[0] = (uint8_t) ((uint16_t) value >> 8);
   out[1] = (uint8_t) value;
}

static void
output_samples(wii_ax *ax,
               wii_memory *memory,
               uint32_t lr_address,
               uint32_t surround_address,
               uint16_t volume,
               bool dpl2)
{
   uint16_t ramp[WII_AX_FRAME_SAMPLES];
   volume_ramp(ramp, ax->last_main_volume, volume, WII_AX_FRAME_SAMPLES);
   ax->last_main_volume = volume;

   write_i32_block(memory, surround_address, ax->main_surround, WII_AX_FRAME_SAMPLES);
   if (dpl2) {
      write_i32_block(memory, surround_address + WII_AX_FRAME_SAMPLES * 4u,
                      ax->auxc_left, WII_AX_FRAME_SAMPLES);
   }

   uint8_t buffer[WII_AX_FRAME_SAMPLES * 4u];
   for (unsigned i = 0; i < WII_AX_FRAME_SAMPLES; i++) {
      const int64_t left = ((int64_t) ax->main_left[i] * ramp[i]) >> 15;
      const int64_t right = ((int64_t) ax->main_right[i] * ramp[i]) >> 15;
      const uint32_t left_magnitude = (uint32_t) (left < 0 ? -left : left);
      const uint32_t right_magnitude = (uint32_t) (right < 0 ? -right : right);
      if (left_magnitude > ax->peak) {
         ax->peak = left_magnitude;
      }
      if (right_magnitude > ax->peak) {
         ax->peak = right_magnitude;
      }
      put_be16(&buffer[i * 4u], clamp_s16(right));
      put_be16(&buffer[i * 4u + 2u], clamp_s16(left));
   }
   wii_mem_write_bytes(memory, lr_address, buffer, sizeof(buffer));
   ax->outputs++;
}

static void
output_wm_samples(wii_ax *ax, wii_memory *memory, const uint32_t *addresses)
{
   int32_t *buffers[4] = { ax->wm_main[0], ax->wm_main[1], ax->wm_main[2], ax->wm_main[3] };
   for (unsigned buffer = 0; buffer < 4; buffer++) {
      uint8_t bytes[WII_AX_WM_SAMPLES * 2u];
      for (unsigned i = 0; i < WII_AX_WM_SAMPLES; i++) {
         put_be16(&bytes[i * 2u], clamp_s16(buffers[buffer][i]));
      }
      wii_mem_write_bytes(memory, addresses[buffer], bytes, sizeof(bytes));
   }
}

static uint32_t
next_address(const uint16_t *list, unsigned *cursor, unsigned words)
{
   if (*cursor + 2u > words) {
      /* Callers test cursor > words after reading an argument. */
      *cursor = words + 1u;
      return 0;
   }
   const uint32_t value = ((uint32_t) list[*cursor] << 16) | list[*cursor + 1u];
   *cursor += 2u;
   return value;
}

static void
read_addresses(const uint16_t *list, unsigned *cursor, unsigned words, uint32_t *out,
               unsigned count)
{
   for (unsigned i = 0; i < count; i++) {
      out[i] = next_address(list, cursor, words);
   }
}

void
wii_ax_init(wii_ax *ax)
{
   if (!ax) {
      return;
   }
   memset(ax, 0, sizeof(*ax));
   ax->variant = WII_AX_VARIANT_WII;
   ax->wii_new_filter = true;
   ax->last_main_volume = 0x8000;
   ax->last_aux_volume[0] = 0x8000;
   ax->last_aux_volume[1] = 0x8000;
   ax->last_aux_volume[2] = 0x8000;
}

void
wii_ax_reset(wii_ax *ax)
{
   if (!ax) {
      return;
   }
   ax->cmdlist_words = 0;
   ax->pb_address = 0;
   memset(ax->main_left, 0, sizeof(ax->main_left));
   memset(ax->main_right, 0, sizeof(ax->main_right));
   memset(ax->main_surround, 0, sizeof(ax->main_surround));
   memset(ax->auxa_left, 0, sizeof(ax->auxa_left));
   memset(ax->auxa_right, 0, sizeof(ax->auxa_right));
   memset(ax->auxa_surround, 0, sizeof(ax->auxa_surround));
   memset(ax->auxb_left, 0, sizeof(ax->auxb_left));
   memset(ax->auxb_right, 0, sizeof(ax->auxb_right));
   memset(ax->auxb_surround, 0, sizeof(ax->auxb_surround));
   memset(ax->auxc_left, 0, sizeof(ax->auxc_left));
   memset(ax->auxc_right, 0, sizeof(ax->auxc_right));
   memset(ax->auxc_surround, 0, sizeof(ax->auxc_surround));
   memset(ax->wm_main, 0, sizeof(ax->wm_main));
   memset(ax->wm_aux, 0, sizeof(ax->wm_aux));
   ax->last_main_volume = 0x8000;
   ax->last_aux_volume[0] = 0x8000;
   ax->last_aux_volume[1] = 0x8000;
   ax->last_aux_volume[2] = 0x8000;
   ax->compressor_position = 0;
}

void
wii_ax_set_crc(wii_ax *ax, uint32_t crc, bool wii)
{
   if (!ax) {
      return;
   }

   ax->crc = crc;
   ax->wii_updates = false;
   ax->wii_small_filter = false;
   ax->wii_new_filter = false;

   if (!wii) {
      ax->variant = WII_AX_VARIANT_GC;
      return;
   }

   ax->variant = WII_AX_VARIANT_WII;
   switch (crc) {
   case 0xfa450138u: /* Wii Sports (PAL) */
   case 0x7699af32u: /* Wii Startup Menu */
      ax->wii_updates = true;
      ax->wii_small_filter = true;
      ax->wii_new_filter = false;
      break;
   case 0xd9c4bf34u: /* Wii System Menu 1.0 */
   case 0xadbc06bdu: /* Elebits */
      ax->wii_small_filter = true;
      ax->wii_new_filter = false;
      break;
   case 0x347112bau: /* Raving Rabbids */
   case 0x4cc52064u: /* Bleach: Versus Crusade */
      ax->wii_new_filter = true;
      break;
   default:
      /* Unknown Wii ucode: Dolphin forces AXWii with its newest layout. */
      break;
   }
}

bool
wii_ax_run(wii_ax *ax, wii_memory *memory, uint32_t address, unsigned words)
{
   if (!ax || !memory || ax->variant != WII_AX_VARIANT_WII ||
       words == 0 || words > sizeof(ax->cmdlist) / sizeof(ax->cmdlist[0])) {
      return false;
   }
   if (!read_words(memory, address, ax->cmdlist, words)) {
      return false;
   }
   ax->cmdlist_words = words;
   ax->lists++;

   bool output = false;
   unsigned cursor = 0;
   const bool old = ax->wii_updates;

   while (cursor < words) {
      const uint16_t command = ax->cmdlist[cursor++];

      if (!old) {
         switch (command) {
         case 0x00: { /* SETUP */
            const uint32_t init_address = next_address(ax->cmdlist, &cursor, words);
            if (cursor > words) {
               goto done;
            }
            setup_processing(ax, memory, init_address);
            break;
         }
         case 0x01: { /* ADD_ADD_1_TO_LR */
            const uint32_t value_address = next_address(ax->cmdlist, &cursor, words);
            if (cursor > words) {
               goto done;
            }
            add_add1_to_lr(ax, memory, value_address);
            break;
         }
         case 0x02: { /* SUB_ADD_1_TO_LR */
            const uint32_t value_address = next_address(ax->cmdlist, &cursor, words);
            if (cursor > words) {
               goto done;
            }
            sub_add1_to_lr(ax, memory, value_address);
            break;
         }
         case 0x03: { /* ADD_SUB_2_TO_LR */
            const uint32_t value_address = next_address(ax->cmdlist, &cursor, words);
            if (cursor > words) {
               goto done;
            }
            add_sub2_to_lr(ax, memory, value_address);
            break;
         }
         case 0x04: { /* PROCESS */
            const uint32_t pb_address = next_address(ax->cmdlist, &cursor, words);
            if (cursor > words) {
               goto done;
            }
            process_pb_list(ax, memory, pb_address);
            break;
         }
         case 0x05: /* MIX_AUXA */
         case 0x06: /* MIX_AUXB */
         case 0x07: { /* MIX_AUXC */
            if (cursor + 5u > words) {
               goto done;
            }
            const uint16_t volume = ax->cmdlist[cursor++];
            const uint32_t write_address = next_address(ax->cmdlist, &cursor, words);
            const uint32_t read_address = next_address(ax->cmdlist, &cursor, words);
            mix_aux_samples(ax, memory, command - 0x05u, write_address, read_address, volume);
            break;
         }
         case 0x08: /* UPL_AUXA_MIX_LRSC */
         case 0x09: { /* UPL_AUXB_MIX_LRSC */
            if (cursor + 13u > words) {
               goto done;
            }
            const uint16_t volume = ax->cmdlist[cursor++];
            uint32_t addresses[6];
            read_addresses(ax->cmdlist, &cursor, words, addresses, 6);
            upload_aux_mix_lrsc(ax, memory, command - 0x08u, addresses, volume);
            break;
         }
         case 0x0a: { /* COMPRESSOR */
            if (cursor + 4u > words) {
               goto done;
            }
            const uint16_t threshold = ax->cmdlist[cursor++];
            const uint16_t frames = ax->cmdlist[cursor++];
            const uint32_t table = next_address(ax->cmdlist, &cursor, words);
            run_compressor(ax, memory, threshold, frames, table);
            break;
         }
         case 0x0b: /* OUTPUT */
         case 0x0c: { /* OUTPUT_DPL2 */
            uint16_t volume = 0x8000;
            if (ax->crc != 0xd9c4bf34u) {
               if (cursor + 1u > words) {
                  goto done;
               }
               volume = ax->cmdlist[cursor++];
            }
            if (cursor + 4u > words) {
               goto done;
            }
            const uint32_t surround_address = next_address(ax->cmdlist, &cursor, words);
            const uint32_t lr_address = next_address(ax->cmdlist, &cursor, words);
            output_samples(ax, memory, lr_address, surround_address, volume,
                           command == 0x0c);
            output = true;
            break;
         }
         case 0x0d: { /* WM_OUTPUT */
            if (cursor + 8u > words) {
               goto done;
            }
            uint32_t addresses[4];
            read_addresses(ax->cmdlist, &cursor, words, addresses, 4);
            output_wm_samples(ax, memory, addresses);
            break;
         }
         case 0x0e: /* END */
            goto done;
         default:
            ax->unknown_commands++;
            goto done;
         }
      } else {
         switch (command) {
         case 0x00: { /* SETUP */
            const uint32_t init_address = next_address(ax->cmdlist, &cursor, words);
            if (cursor > words) {
               goto done;
            }
            setup_processing(ax, memory, init_address);
            break;
         }
         case 0x01: {
            const uint32_t value_address = next_address(ax->cmdlist, &cursor, words);
            if (cursor > words) {
               goto done;
            }
            add_add1_to_lr(ax, memory, value_address);
            break;
         }
         case 0x02: {
            const uint32_t value_address = next_address(ax->cmdlist, &cursor, words);
            if (cursor > words) {
               goto done;
            }
            sub_add1_to_lr(ax, memory, value_address);
            break;
         }
         case 0x03: {
            const uint32_t value_address = next_address(ax->cmdlist, &cursor, words);
            if (cursor > words) {
               goto done;
            }
            add_sub2_to_lr(ax, memory, value_address);
            break;
         }
         case 0x04: { /* PB_ADDR */
            ax->pb_address = next_address(ax->cmdlist, &cursor, words);
            if (cursor > words) {
               goto done;
            }
            break;
         }
         case 0x05: /* PROCESS */
            process_pb_list(ax, memory, ax->pb_address);
            break;
         case 0x06: /* MIX_AUXA */
         case 0x07: /* MIX_AUXB */
         case 0x08: { /* MIX_AUXC */
            if (cursor + 5u > words) {
               goto done;
            }
            const uint16_t volume = ax->cmdlist[cursor++];
            const uint32_t write_address = next_address(ax->cmdlist, &cursor, words);
            const uint32_t read_address = next_address(ax->cmdlist, &cursor, words);
            mix_aux_samples(ax, memory, command - 0x06u, write_address, read_address, volume);
            break;
         }
         case 0x09: /* UPL_AUXA_MIX_LRSC */
         case 0x0a: { /* UPL_AUXB_MIX_LRSC */
            if (cursor + 13u > words) {
               goto done;
            }
            const uint16_t volume = ax->cmdlist[cursor++];
            uint32_t addresses[6];
            read_addresses(ax->cmdlist, &cursor, words, addresses, 6);
            upload_aux_mix_lrsc(ax, memory, command - 0x09u, addresses, volume);
            break;
         }
         case 0x0b: { /* COMPRESSOR */
            if (cursor + 4u > words) {
               goto done;
            }
            const uint16_t threshold = ax->cmdlist[cursor++];
            const uint16_t frames = ax->cmdlist[cursor++];
            const uint32_t table = next_address(ax->cmdlist, &cursor, words);
            run_compressor(ax, memory, threshold, frames, table);
            break;
         }
         case 0x0c: /* OUTPUT */
         case 0x0d: { /* OUTPUT_DPL2 */
            if (cursor + 4u > words) {
               goto done;
            }
            const uint32_t surround_address = next_address(ax->cmdlist, &cursor, words);
            const uint32_t lr_address = next_address(ax->cmdlist, &cursor, words);
            output_samples(ax, memory, lr_address, surround_address, 0x8000,
                           command == 0x0d);
            output = true;
            break;
         }
         case 0x0e: { /* WM_OUTPUT */
            if (cursor + 8u > words) {
               goto done;
            }
            uint32_t addresses[4];
            read_addresses(ax->cmdlist, &cursor, words, addresses, 4);
            output_wm_samples(ax, memory, addresses);
            break;
         }
         case 0x0f: /* END */
            goto done;
         default:
            ax->unknown_commands++;
            goto done;
         }
      }
   }

done:
   return output;
}
