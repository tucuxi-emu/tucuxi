/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/vi.h"

#include <string.h>

/* Register indices (byte offset / 2). */
enum
{
   VI_VTR = 0x00,      /* EQU (bits 0-3), ACV (bits 4-13) */
   VI_DCR = 0x01,      /* ENB (0), RST (1), NIN (2), DLR/3D (3), FMT (8-9) */
   VI_HTR0 = 0x03,     /* HLW: half-line width (bits 0-9) */
   VI_VTO_PSB = 0x06,  /* odd field post-blanking */
   VI_VTO_PRB = 0x07,  /* odd field pre-blanking */
   VI_VTE_PSB = 0x08,
   VI_VTE_PRB = 0x09,
   VI_TFBL_HI = 0x0E,  /* POFF (12), XOF (8-11), FBB 23..16 (0-7) */
   VI_TFBL_LO = 0x0F,
   VI_BFBL_HI = 0x12,
   VI_BFBL_LO = 0x13,
   VI_DPV = 0x16,      /* current vertical position, 1-based */
   VI_DPH = 0x17,      /* current horizontal position, 1-based */
   VI_DI0 = 0x18,      /* DIn high: INT (15), ENB (12), VCT (0-9) */
   VI_PICCONF = 0x24,  /* WPL (8-14), STD (0-7) */
   VI_DTV = 0x37,      /* digital (component) cable status */
};

#define DCR_ENABLE 0x0001u
#define DCR_NIN    0x0004u
#define DCR_3D     0x0008u
#define DI_INT     0x8000u
#define DI_ENABLE  0x1000u
#define DI_VCT     0x03FFu

/* NTSC, interlaced: 525 lines, the fallback for unset timing. */
#define VI_DEFAULT_HALFLINES 1050u
#define VI_DEFAULT_HLW 429u

/* Hollywood GPIO: libogc bit-bangs the video encoder's I2C bus through
 * GPIOB_OUT (0xC0), GPIOB_DIR (0xC4) and reads GPIOB_IN (0xC8). */
#define VI_GPIO_BASE 0xCD8000C0u
#define VI_GPIO_SIZE 0x40u

static uint32_t
reg_bits(const wii_vi *vi, unsigned index, unsigned shift, unsigned width)
{
   return ((uint32_t) vi->regs[index] >> shift) & ((1u << width) - 1u);
}

/* Half-lines per frame from the vertical timing, as the hardware counts
 * them: 3 EQU + PRB + 2 ACV + PSB for each field. */
static uint32_t
timing_halflines(const wii_vi *vi)
{
   const uint32_t equ = reg_bits(vi, VI_VTR, 0, 4);
   const uint32_t acv = reg_bits(vi, VI_VTR, 4, 10);
   const uint32_t odd = 3u * equ + reg_bits(vi, VI_VTO_PRB, 0, 10) +
                        2u * acv + reg_bits(vi, VI_VTO_PSB, 0, 10);
   const uint32_t even = 3u * equ + reg_bits(vi, VI_VTE_PRB, 0, 10) +
                         2u * acv + reg_bits(vi, VI_VTE_PSB, 0, 10);
   const uint32_t total = odd + even;

   /* A real mode has 524-526 or 624-626 lines a frame. */
   if (acv == 0 || total < 1000u || total > 1300u) {
      return VI_DEFAULT_HALFLINES;
   }
   return total;
}

static uint32_t
half_line_width(const wii_vi *vi)
{
   const uint32_t hlw = reg_bits(vi, VI_HTR0, 0, 10);
   return hlw ? hlw : VI_DEFAULT_HLW;
}

static bool
enabled(const wii_vi *vi)
{
   return (vi->regs[VI_DCR] & DCR_ENABLE) != 0;
}

static uint64_t
now(const wii_vi *vi)
{
   return vi->tb ? *vi->tb : 0;
}

/* Recompute the frame length and restart the beam at the top. */
static void
retime(wii_vi *vi)
{
   const uint64_t t = now(vi);

   vi->halflines = timing_halflines(vi);
   vi->frame_ticks = 2u * (uint64_t) WII_VI_TB_HZ /
                     (vi->halflines >= 1180u ? 50u : 60u);
   vi->anchor = t;
   vi->cursor = t;
   vi->next_event = t;
}

/* Timebase of the first start of line @p vct at or after @p from, rounded
 * up so the beam position reads @p vct at that time. */
static uint64_t
next_line_time(const wii_vi *vi, uint32_t vct, uint64_t from)
{
   const uint64_t offset =
      ((uint64_t) (vct - 1u) * 2u * vi->frame_ticks + vi->halflines - 1u) /
      vi->halflines;
   uint64_t at = vi->anchor + offset;

   if (at < from) {
      at += ((from - at - 1u) / vi->frame_ticks + 1u) * vi->frame_ticks;
   }
   return at;
}

static void
update_irq(wii_vi *vi)
{
   bool pending = false;

   if (!vi->irq) {
      return;
   }
   for (unsigned i = 0; i < 4; i++) {
      const uint16_t di = vi->regs[VI_DI0 + i * 2u];
      if ((di & DI_INT) && (di & DI_ENABLE)) {
         pending = true;
      }
   }
   if (pending) {
      wii_irq_raise(vi->irq, WII_IRQ_PI_VI);
   } else {
      wii_irq_clear(vi->irq, WII_IRQ_PI_VI);
   }
}

void
wii_vi_init(wii_vi *vi, wii_irq *irq, const uint64_t *tb)
{
   if (!vi) {
      return;
   }
   memset(vi, 0, sizeof(*vi));
   vi->irq = irq;
   vi->tb = tb;
   retime(vi);
   vi->next_event = UINT64_MAX;
}

uint64_t
wii_vi_next_event(void *ctx)
{
   const wii_vi *vi = ctx;
   return vi ? vi->next_event : UINT64_MAX;
}

void
wii_vi_tick(wii_vi *vi)
{
   uint64_t t;
   bool raised = false;

   if (!vi || !vi->tb || *vi->tb < vi->next_event) {
      return;
   }
   t = *vi->tb;
   if (!enabled(vi)) {
      vi->next_event = UINT64_MAX;
      return;
   }

   /* More than a frame behind means the guest set the timebase forward (the
    * SDK loads it from the RTC). The VI has its own clock and never saw that
    * time pass: move the beam by whole frames, keeping its phase, instead of
    * replaying every field in between. */
   if (t > vi->cursor && t - vi->cursor > vi->frame_ticks) {
      const uint64_t skip = (t - vi->cursor) / vi->frame_ticks * vi->frame_ticks;
      vi->anchor += skip;
      vi->cursor += skip;
   }

   for (;;) {
      uint64_t earliest = UINT64_MAX;
      unsigned which = 4;
      const uint32_t lines = vi->halflines / 2u;

      for (unsigned i = 0; i < 4; i++) {
         const uint16_t di = vi->regs[VI_DI0 + i * 2u];
         const uint32_t vct = di & DI_VCT;
         uint64_t at;

         if (!(di & DI_ENABLE) || vct == 0 || vct > lines) {
            continue;
         }
         at = next_line_time(vi, vct, vi->cursor);
         if (at < earliest) {
            earliest = at;
            which = i;
         }
      }
      if (which == 4 || earliest > t) {
         vi->next_event = earliest;
         vi->cursor = t + 1u;
         break;
      }
      vi->regs[VI_DI0 + which * 2u] |= DI_INT;
      vi->interrupts++;
      vi->cursor = earliest + 1u;
      raised = true;
   }
   vi->frames = (uint32_t) ((t - vi->anchor) / vi->frame_ticks);
   if (raised) {
      update_irq(vi);
   }
}

/* The beam position for DPV/DPH, 1-based as the hardware reports it. */
static uint16_t
beam_register(const wii_vi *vi, bool vertical)
{
   const uint64_t t = now(vi);
   const uint64_t in_frame = enabled(vi) && t >= vi->anchor
      ? (t - vi->anchor) % vi->frame_ticks : 0;
   const uint64_t scaled = in_frame * vi->halflines;
   const uint64_t halfline = scaled / vi->frame_ticks;
   const uint64_t fraction = scaled % vi->frame_ticks;

   if (vertical) {
      return (uint16_t) (halfline / 2u + 1u);
   }
   return (uint16_t) (1u + (halfline & 1u) * half_line_width(vi) +
                      fraction * half_line_width(vi) / vi->frame_ticks);
}

static bool
read16(wii_vi *vi, unsigned index, uint32_t *value)
{
   switch (index) {
   case VI_DPV:
      *value = beam_register(vi, true);
      break;
   case VI_DPH:
      *value = beam_register(vi, false);
      break;
   case VI_DTV:
      *value = 0; /* composite cable */
      break;
   default:
      *value = vi->regs[index];
      break;
   }
   return true;
}

static void
write16(wii_vi *vi, unsigned index, uint16_t value)
{
   const bool was_enabled = enabled(vi);

   if (index == VI_DPV || index == VI_DPH) {
      return; /* read-only position */
   }
   vi->regs[index] = value;

   switch (index) {
   case VI_DCR:
      if (value & 0x0002u) { /* reset */
         vi->regs[VI_DCR] &= (uint16_t) ~DCR_ENABLE;
      }
      if (enabled(vi) && !was_enabled) {
         retime(vi);
      } else if (!enabled(vi)) {
         vi->next_event = UINT64_MAX;
      }
      break;
   case VI_VTR:
   case VI_VTO_PSB:
   case VI_VTO_PRB:
   case VI_VTE_PSB:
   case VI_VTE_PRB:
      if (enabled(vi)) {
         const uint32_t halflines = timing_halflines(vi);
         if (halflines != vi->halflines) {
            retime(vi);
         }
      }
      break;
   case VI_DI0:
   case VI_DI0 + 2:
   case VI_DI0 + 4:
   case VI_DI0 + 6:
      /* A newly enabled or moved interrupt line counts from now; a line
       * that already fired (the guest clearing its INT bit) must not fire
       * again, so the cursor only moves forward. */
      if (vi->cursor < now(vi)) {
         vi->cursor = now(vi);
      }
      vi->next_event = enabled(vi) ? now(vi) : UINT64_MAX;
      update_irq(vi);
      break;
   default:
      break;
   }
}

bool
wii_vi_mmio(void *ctx, uint32_t address, unsigned size, bool write,
            uint32_t *value)
{
   wii_vi *vi = ctx;
   unsigned index;

   if (!vi || !value || (size != 2 && size != 4)) {
      return false;
   }
   if (address >= VI_GPIO_BASE && address + size <= VI_GPIO_BASE + VI_GPIO_SIZE) {
      /* Storage. GPIOB_IN (0xC8) reads 0: libogc then treats the encoder as
       * acknowledging and skips its ACK checks. */
      const unsigned word = (address - VI_GPIO_BASE) / 4u;

      if (size != 4 || (address & 3u) != 0) {
         return false;
      }
      if (write) {
         vi->gpio[word] = *value;
      } else {
         *value = address == VI_GPIO_BASE + 8u ? 0u : vi->gpio[word];
      }
      return true;
   }
   if (address < WII_VI_BASE || address + size > WII_VI_BASE + WII_VI_SIZE ||
       (address & 1u) != 0) {
      return false;
   }
   index = (address - WII_VI_BASE) / 2u;

   if (write) {
      if (size == 4) {
         write16(vi, index, (uint16_t) (*value >> 16));
         write16(vi, index + 1u, (uint16_t) *value);
      } else {
         write16(vi, index, (uint16_t) *value);
      }
      return true;
   }
   if (size == 4) {
      uint32_t high = 0;
      uint32_t low = 0;
      (void) read16(vi, index, &high);
      (void) read16(vi, index + 1u, &low);
      *value = (high << 16) | low;
   } else {
      (void) read16(vi, index, value);
   }
   return true;
}

static uint32_t
field_base(const wii_vi *vi, unsigned high, unsigned low, bool page_offset)
{
   uint32_t base = ((uint32_t) (vi->regs[high] & 0xFFu) << 16) | vi->regs[low];

   if (page_offset) {
      base <<= 5;
   }
   /* Physical to the guest's cached view: MEM1 at 0x80000000, MEM2 at
    * 0x90000000. */
   return base | 0x80000000u;
}

bool
wii_vi_picture_get(const wii_vi *vi, wii_vi_picture *picture)
{
   uint32_t wpl;
   uint32_t std;
   uint32_t acv;
   bool page_offset;

   if (!vi || !picture || !enabled(vi) || (vi->regs[VI_DCR] & DCR_3D)) {
      return false;
   }
   wpl = reg_bits(vi, VI_PICCONF, 8, 7);
   std = reg_bits(vi, VI_PICCONF, 0, 8);
   acv = reg_bits(vi, VI_VTR, 4, 10);
   page_offset = (vi->regs[VI_TFBL_HI] & 0x1000u) != 0;

   memset(picture, 0, sizeof(*picture));
   picture->x_offset = reg_bits(vi, VI_TFBL_HI, 8, 4);
   picture->interlaced = (vi->regs[VI_DCR] & DCR_NIN) == 0;
   picture->width = wpl * 16u;
   if (picture->width > picture->x_offset) {
      picture->width -= picture->x_offset;
   }
   picture->width &= ~1u;
   picture->height = picture->interlaced ? acv * 2u : acv;
   picture->stride = std * 32u;
   picture->top = field_base(vi, VI_TFBL_HI, VI_TFBL_LO, page_offset);
   picture->bottom = field_base(vi, VI_BFBL_HI, VI_BFBL_LO, page_offset);
   picture->pal = vi->halflines >= 1180u;

   if (wpl == 0 || std == 0 || acv == 0 || picture->width == 0 ||
       picture->width > WII_VI_MAX_WIDTH ||
       picture->height > WII_VI_MAX_HEIGHT) {
      return false;
   }
   return true;
}

/* BT.601 limited range, in 8.8 fixed point. */
typedef struct yuv_tables
{
   int32_t y[256];
   int32_t rv[256];
   int32_t gu[256];
   int32_t gv[256];
   int32_t bu[256];
   bool ready;
} yuv_tables;

static const yuv_tables *
tables(void)
{
   static yuv_tables t;

   if (!t.ready) {
      for (int i = 0; i < 256; i++) {
         t.y[i] = 298 * (i - 16) + 128;
         t.rv[i] = 409 * (i - 128);
         t.gu[i] = -100 * (i - 128);
         t.gv[i] = -208 * (i - 128);
         t.bu[i] = 516 * (i - 128);
      }
      t.ready = true;
   }
   return &t;
}

static uint8_t
clamp8(int32_t value)
{
   value >>= 8;
   return (uint8_t) (value < 0 ? 0 : value > 255 ? 255 : value);
}

void
wii_vi_convert(wii_memory *memory, const wii_vi_picture *picture,
               uint8_t *rgba, size_t pitch)
{
   const yuv_tables *t = tables();
   uint8_t line[WII_VI_MAX_WIDTH * 2u + 32u];

   if (!memory || !picture || !rgba || picture->width > WII_VI_MAX_WIDTH) {
      return;
   }
   for (uint32_t y = 0; y < picture->height; y++) {
      const bool bottom = picture->interlaced && (y & 1u);
      const uint32_t field_line = picture->interlaced ? y / 2u : y;
      const uint32_t address = (bottom ? picture->bottom : picture->top) +
                               field_line * picture->stride +
                               picture->x_offset * 2u;
      uint8_t *out = rgba + (size_t) y * pitch;

      if (!wii_mem_read_bytes(memory, address, line, picture->width * 2u)) {
         memset(out, 0, (size_t) picture->width * 4u);
         for (uint32_t x = 0; x < picture->width; x++) {
            out[x * 4u + 3u] = 0xFF;
         }
         continue;
      }
      for (uint32_t x = 0; x < picture->width; x += 2u) {
         const uint8_t *p = line + x * 2u; /* Y0 U Y1 V */
         const int32_t r = t->rv[p[3]];
         const int32_t g = t->gu[p[1]] + t->gv[p[3]];
         const int32_t b = t->bu[p[1]];
         const int32_t y0 = t->y[p[0]];
         const int32_t y1 = t->y[p[2]];

         out[0] = clamp8(y0 + r);
         out[1] = clamp8(y0 + g);
         out[2] = clamp8(y0 + b);
         out[3] = 0xFF;
         out[4] = clamp8(y1 + r);
         out[5] = clamp8(y1 + g);
         out[6] = clamp8(y1 + b);
         out[7] = 0xFF;
         out += 8;
      }
   }
}

bool
wii_vi_fit(uint32_t src_width, uint32_t src_height, uint32_t dst_width,
           uint32_t dst_height, wii_vi_rect *rect)
{
   uint32_t scale;

   if (!rect || src_width == 0 || src_height == 0 || dst_width == 0 ||
       dst_height == 0) {
      return false;
   }
   scale = dst_width / src_width;
   if (dst_height / src_height < scale) {
      scale = dst_height / src_height;
   }
   if (scale >= 1u) {
      rect->scale = scale;
      rect->width = src_width * scale;
      rect->height = src_height * scale;
   } else {
      /* Fallback: shrink, keeping the aspect ratio; the tighter dimension
       * fills the target exactly. */
      rect->scale = 0;
      if ((uint64_t) dst_height * src_width <= (uint64_t) dst_width * src_height) {
         rect->height = dst_height;
         rect->width = (uint32_t) ((uint64_t) src_width * dst_height / src_height);
      } else {
         rect->width = dst_width;
         rect->height = (uint32_t) ((uint64_t) src_height * dst_width / src_width);
      }
      if (rect->width == 0) {
         rect->width = 1;
      }
      if (rect->height == 0) {
         rect->height = 1;
      }
   }
   rect->x = (dst_width - rect->width) / 2u;
   rect->y = (dst_height - rect->height) / 2u;
   return true;
}

void
wii_vi_blit(const uint8_t *src, uint32_t src_width, uint32_t src_height,
            size_t src_pitch, uint8_t *dst, size_t dst_pitch,
            const wii_vi_rect *rect)
{
   uint32_t step_x;
   uint32_t step_y;

   if (!src || !dst || !rect || rect->width == 0 || rect->height == 0 ||
       src_width == 0 || src_height == 0) {
      return;
   }
   if (rect->scale >= 1u) {
      const uint32_t k = rect->scale;

      for (uint32_t sy = 0; sy < src_height; sy++) {
         const uint32_t *in = (const uint32_t *) (const void *) (src + sy * src_pitch);
         uint8_t *first = dst + (size_t) (rect->y + sy * k) * dst_pitch +
                          (size_t) rect->x * 4u;
         uint32_t *out = (uint32_t *) (void *) first;

         for (uint32_t sx = 0; sx < src_width; sx++) {
            const uint32_t pixel = in[sx];
            for (uint32_t r = 0; r < k; r++) {
               *out++ = pixel;
            }
         }
         for (uint32_t r = 1; r < k; r++) {
            memcpy(first + (size_t) r * dst_pitch, first,
                   (size_t) rect->width * 4u);
         }
      }
      return;
   }
   /* Fallback shrink: nearest pixel, 16.16 steps. */
   step_x = (uint32_t) (((uint64_t) src_width << 16) / rect->width);
   step_y = (uint32_t) (((uint64_t) src_height << 16) / rect->height);
   for (uint32_t dy = 0; dy < rect->height; dy++) {
      const uint32_t sy = (uint32_t) (((uint64_t) dy * step_y) >> 16);
      const uint32_t *in = (const uint32_t *) (const void *) (src + sy * src_pitch);
      uint32_t *out = (uint32_t *) (void *) (dst + (size_t) (rect->y + dy) * dst_pitch +
                                             (size_t) rect->x * 4u);
      uint32_t fx = 0;

      for (uint32_t dx = 0; dx < rect->width; dx++) {
         *out++ = in[fx >> 16];
         fx += step_x;
      }
   }
}
