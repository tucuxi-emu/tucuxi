/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <stdlib.h>
#include <string.h>

#include "wii/irq.h"
#include "wii/memory.h"
#include "wii/vi.h"

typedef struct vi_fixture
{
   uint64_t tb;
   wii_irq irq;
   wii_vi vi;
} vi_fixture;

static void
vi_write16(wii_vi *vi, uint32_t offset, uint32_t value)
{
   WII_CHECK(wii_vi_mmio(vi, WII_VI_BASE + offset, 2, true, &value));
}

static uint32_t
vi_read16(wii_vi *vi, uint32_t offset)
{
   uint32_t value = 0;
   WII_CHECK(wii_vi_mmio(vi, WII_VI_BASE + offset, 2, false, &value));
   return value;
}

/* NTSC 480i as libogc's __VIInit programs it: EQU 6, ACV 240, odd field
 * PSB 24 / PRB 3, even field PSB 25 / PRB 2 (1050 half-lines a frame), a
 * 640-pixel double-field XFB, and DI0/DI1 at lines 263 and 1. */
static void
setup_ntsc(vi_fixture *f, uint32_t xfb_physical)
{
   memset(f, 0, sizeof(*f));
   wii_irq_init(&f->irq);
   f->irq.mask = WII_IRQ_PI_VI;
   wii_vi_init(&f->vi, &f->irq, &f->tb);
   vi_write16(&f->vi, 0x00, (240u << 4) | 6u); /* VTR */
   vi_write16(&f->vi, 0x06, 0x01AD);           /* HTR0: HLW 429 */
   vi_write16(&f->vi, 0x0C, 24u);              /* VTO PSB */
   vi_write16(&f->vi, 0x0E, 3u);               /* VTO PRB */
   vi_write16(&f->vi, 0x10, 25u);              /* VTE PSB */
   vi_write16(&f->vi, 0x12, 2u);               /* VTE PRB */
   vi_write16(&f->vi, 0x1C, (uint32_t) (xfb_physical >> 16) & 0xFFu);
   vi_write16(&f->vi, 0x1E, xfb_physical & 0xFFFFu);
   vi_write16(&f->vi, 0x24, ((xfb_physical + 1280u) >> 16) & 0xFFu);
   vi_write16(&f->vi, 0x26, (xfb_physical + 1280u) & 0xFFFFu);
   vi_write16(&f->vi, 0x48, (40u << 8) | 80u); /* WPL 40, STD 80 */
   vi_write16(&f->vi, 0x30, 0x1000u | 263u);   /* DI0 */
   vi_write16(&f->vi, 0x34, 0x1000u | 1u);     /* DI1 */
   vi_write16(&f->vi, 0x02, 0x0001u);          /* DCR: enable, interlaced */
}

WII_TEST(vi_display_interrupts_follow_the_beam)
{
   vi_fixture f;
   const uint64_t frame = 2u * WII_VI_TB_HZ / 60u;
   /* DI0 at line 263 starts at half-line 524 of 1050 (rounded up). */
   const uint64_t di0 = (524u * frame + 1049u) / 1050u;

   setup_ntsc(&f, 0x00100000u);

   /* DI1 (line 1) is due at once. */
   wii_vi_tick(&f.vi);
   WII_CHECK((vi_read16(&f.vi, 0x34) & 0x8000u) != 0);
   WII_CHECK(wii_irq_pending(&f.irq));
   vi_write16(&f.vi, 0x34, vi_read16(&f.vi, 0x34) & ~0x8000u);
   WII_CHECK(!wii_irq_pending(&f.irq));

   f.tb = di0 - 1u;
   wii_vi_tick(&f.vi);
   WII_CHECK((vi_read16(&f.vi, 0x30) & 0x8000u) == 0);
   f.tb = di0;
   wii_vi_tick(&f.vi);
   WII_CHECK((vi_read16(&f.vi, 0x30) & 0x8000u) != 0);
   WII_CHECK(wii_irq_pending(&f.irq));

   /* The beam is on line 263 at the start of the second field. */
   WII_CHECK_U32(vi_read16(&f.vi, 0x2C), 263u);
   vi_write16(&f.vi, 0x30, vi_read16(&f.vi, 0x30) & ~0x8000u);

   /* Ten frames later: both lines fired again, two interrupts a frame. The
    * VI is ticked at least once a frame, as the CPU loop does; a longer gap
    * is a timebase write (vi_timebase_jump_does_not_replay_missed_fields). */
   while (f.tb < 10u * frame + di0) {
      f.tb += frame / 4u;
      if (f.tb > 10u * frame + di0) {
         f.tb = 10u * frame + di0;
      }
      wii_vi_tick(&f.vi);
   }
   WII_CHECK_U32(f.vi.interrupts, 22u);
   WII_CHECK_U32(f.vi.frames, 10u);
}

/* The idle hook's answer is exactly when the next interrupt fires. */
WII_TEST(vi_next_event_is_the_next_display_interrupt)
{
   vi_fixture f;
   const uint64_t frame = 2u * WII_VI_TB_HZ / 60u;
   const uint64_t di0 = (524u * frame + 1049u) / 1050u;

   setup_ntsc(&f, 0x00100000u);
   /* Right after a register write the time is not known yet. */
   WII_CHECK(wii_vi_next_event(&f.vi) <= f.tb);
   wii_vi_tick(&f.vi); /* DI1 (line 1) fires at once */
   vi_write16(&f.vi, 0x34, vi_read16(&f.vi, 0x34) & ~0x8000u);
   wii_vi_tick(&f.vi);
   WII_CHECK(wii_vi_next_event(&f.vi) == di0);

   f.tb = wii_vi_next_event(&f.vi) - 1u;
   wii_vi_tick(&f.vi);
   WII_CHECK(!wii_irq_pending(&f.irq));
   f.tb = wii_vi_next_event(&f.vi);
   wii_vi_tick(&f.vi);
   WII_CHECK(wii_irq_pending(&f.irq));

   WII_CHECK(wii_vi_next_event(NULL) == UINT64_MAX);
}

/* The VI runs on its own clock, not the timebase. When the guest sets the
 * timebase forward (the SDK loads it from the RTC at boot), the VI must not
 * replay every field in between: it carries on from the new time. */
WII_TEST(vi_timebase_jump_does_not_replay_missed_fields)
{
   vi_fixture f;
   const uint64_t frame = 2u * WII_VI_TB_HZ / 60u;

   setup_ntsc(&f, 0x00100000u);
   while (f.tb < 3u * frame) {
      f.tb += frame / 2u;
      wii_vi_tick(&f.vi);
   }
   WII_CHECK_U32(f.vi.frames, 3u);
   const uint32_t before = f.vi.interrupts;

   f.tb = 0x0028E0129C048000ull;
   wii_vi_tick(&f.vi);
   WII_CHECK(f.vi.interrupts - before <= 2u);
   WII_CHECK(f.vi.frames <= 4u);
   WII_CHECK(wii_vi_next_event(&f.vi) > f.tb);
   WII_CHECK(wii_vi_next_event(&f.vi) <= f.tb + frame);

   /* Ordinary time keeps working after the jump. */
   const uint32_t frames = f.vi.frames;
   for (unsigned i = 0; i < 20u; i++) {
      f.tb += frame / 2u;
      wii_vi_tick(&f.vi);
   }
   WII_CHECK_U32(f.vi.frames, frames + 10u);
}

WII_TEST(vi_disabled_raises_nothing)
{
   vi_fixture f;

   setup_ntsc(&f, 0x00100000u);
   vi_write16(&f.vi, 0x02, 0x0000u);
   f.tb = 10u * WII_VI_TB_HZ;
   wii_vi_tick(&f.vi);
   WII_CHECK_U32(f.vi.interrupts, 0u);
   WII_CHECK(!wii_irq_pending(&f.irq));
}

WII_TEST(vi_unset_timing_falls_back_to_ntsc)
{
   vi_fixture f;

   memset(&f, 0, sizeof(f));
   wii_irq_init(&f.irq);
   wii_vi_init(&f.vi, &f.irq, &f.tb);
   vi_write16(&f.vi, 0x30, 0x1000u | 263u);
   vi_write16(&f.vi, 0x02, 0x0001u);
   WII_CHECK_U32(f.vi.halflines, 1050u);
   WII_CHECK(f.vi.frame_ticks == 2u * WII_VI_TB_HZ / 60u);
}

WII_TEST(vi_32_bit_access_covers_two_registers)
{
   vi_fixture f;
   uint32_t value = 0x12345678u;

   setup_ntsc(&f, 0x00100000u);
   WII_CHECK(wii_vi_mmio(&f.vi, WII_VI_BASE + 0x1C, 4, true, &value));
   WII_CHECK_U32(vi_read16(&f.vi, 0x1C), 0x1234u);
   WII_CHECK_U32(vi_read16(&f.vi, 0x1E), 0x5678u);
   value = 0;
   WII_CHECK(wii_vi_mmio(&f.vi, WII_VI_BASE + 0x1C, 4, false, &value));
   WII_CHECK_U32(value, 0x12345678u);
   /* GPIO block: storage, and GPIOB_IN reads 0 (the encoder acknowledges). */
   value = 0xFFFFFFFFu;
   WII_CHECK(wii_vi_mmio(&f.vi, 0xCD8000C8u, 4, false, &value));
   WII_CHECK_U32(value, 0u);
   WII_CHECK(!wii_vi_mmio(&f.vi, WII_VI_BASE + 0x100u, 2, false, &value));
}

WII_TEST(vi_picture_describes_double_field_xfb)
{
   vi_fixture f;
   wii_vi_picture picture;

   setup_ntsc(&f, 0x00100000u);
   WII_CHECK(wii_vi_picture_get(&f.vi, &picture));
   WII_CHECK_U32(picture.width, 640u);
   WII_CHECK_U32(picture.height, 480u);
   WII_CHECK(picture.interlaced);
   WII_CHECK(!picture.pal);
   WII_CHECK_U32(picture.top, 0x80100000u);
   WII_CHECK_U32(picture.bottom, 0x80100500u);
   WII_CHECK_U32(picture.stride, 2560u);

   /* Page offset: addresses above 16 MiB are stored shifted by 5. */
   vi_write16(&f.vi, 0x1C, 0x1000u | ((0x10000000u >> 5) >> 16));
   vi_write16(&f.vi, 0x1E, (0x10000000u >> 5) & 0xFFFFu);
   WII_CHECK(wii_vi_picture_get(&f.vi, &picture));
   WII_CHECK_U32(picture.top, 0x90000000u);

   /* Not handled: 3D, and nothing when disabled. */
   vi_write16(&f.vi, 0x02, 0x0009u);
   WII_CHECK(!wii_vi_picture_get(&f.vi, &picture));
   vi_write16(&f.vi, 0x02, 0x0000u);
   WII_CHECK(!wii_vi_picture_get(&f.vi, &picture));
}

WII_TEST(vi_convert_yuy2_to_rgba)
{
   uint8_t *mem1 = calloc(1, 0x200000);
   uint8_t *mem2 = calloc(1, 0x1000);
   wii_memory memory;
   vi_fixture f;
   wii_vi_picture picture;
   uint8_t *rgba = calloc(640u * 480u, 4u);

   WII_CHECK(mem1 && mem2 && rgba);
   WII_CHECK(wii_memory_init(&memory, mem1, 0x200000, mem2, 0x1000));
   setup_ntsc(&f, 0x00100000u);
   /* Top field line 0: white then black (libogc COLOR_WHITE/COLOR_BLACK).
    * Bottom field line 0 (frame line 1): pure red, Y 82 U 90 V 240. */
   WII_CHECK(wii_mem_write(&memory, 0x80100000u, 4, 0xEB80EB80u));
   WII_CHECK(wii_mem_write(&memory, 0x80100004u, 4, 0x10801080u));
   WII_CHECK(wii_mem_write(&memory, 0x80100500u, 4, 0x525A52F0u));
   WII_CHECK(wii_vi_picture_get(&f.vi, &picture));
   wii_vi_convert(&memory, &picture, rgba, 640u * 4u);

   WII_CHECK_U32((uint32_t) rgba[0] << 16 | rgba[1] << 8 | rgba[2], 0xFFFFFFu);
   WII_CHECK_U32(rgba[3], 0xFFu);
   WII_CHECK_U32((uint32_t) rgba[8] << 16 | rgba[9] << 8 | rgba[10], 0x000000u);
   /* Red: integer BT.601 gives 255, 0, 0 within one step. */
   WII_CHECK(rgba[640u * 4u] >= 254u);
   WII_CHECK(rgba[640u * 4u + 1u] <= 1u);
   WII_CHECK(rgba[640u * 4u + 2u] <= 1u);

   free(rgba);
   free(mem1);
   free(mem2);
}

WII_TEST(vi_fit_uses_whole_number_scales)
{
   wii_vi_rect rect;

   /* TV 1080p: 640x480 at 2x, centred. */
   WII_CHECK(wii_vi_fit(640, 480, 1920, 1080, &rect));
   WII_CHECK_U32(rect.scale, 2u);
   WII_CHECK_U32(rect.width, 1280u);
   WII_CHECK_U32(rect.height, 960u);
   WII_CHECK_U32(rect.x, 320u);
   WII_CHECK_U32(rect.y, 60u);

   /* GamePad: 1x. */
   WII_CHECK(wii_vi_fit(640, 480, 854, 480, &rect));
   WII_CHECK_U32(rect.scale, 1u);
   WII_CHECK_U32(rect.x, 107u);
   WII_CHECK_U32(rect.y, 0u);

   /* PAL 576 lines on the GamePad: the fallback shrink keeps the aspect. */
   WII_CHECK(wii_vi_fit(640, 576, 854, 480, &rect));
   WII_CHECK_U32(rect.scale, 0u);
   WII_CHECK_U32(rect.height, 480u);
   WII_CHECK_U32(rect.width, 533u);
   WII_CHECK_U32(rect.x, 160u);

   WII_CHECK(!wii_vi_fit(0, 480, 854, 480, &rect));
}

WII_TEST(vi_blit_repeats_pixels_and_shrinks)
{
   const uint32_t src[4] = { 0x11111111u, 0x22222222u,
                             0x33333333u, 0x44444444u }; /* 2x2 */
   uint32_t dst[6 * 6];
   wii_vi_rect rect = { 1, 1, 4, 4, 2 };

   memset(dst, 0, sizeof(dst));
   wii_vi_blit((const uint8_t *) src, 2, 2, 8, (uint8_t *) dst, 24, &rect);
   WII_CHECK_U32(dst[0], 0u);              /* outside the rectangle */
   WII_CHECK_U32(dst[1 * 6 + 1], 0x11111111u);
   WII_CHECK_U32(dst[2 * 6 + 2], 0x11111111u);
   WII_CHECK_U32(dst[2 * 6 + 3], 0x22222222u);
   WII_CHECK_U32(dst[4 * 6 + 4], 0x44444444u);
   WII_CHECK_U32(dst[5 * 6 + 5], 0u);

   /* Shrink 2x2 to 1x1: the nearest (first) pixel. */
   rect = (wii_vi_rect) { 0, 0, 1, 1, 0 };
   memset(dst, 0, sizeof(dst));
   wii_vi_blit((const uint8_t *) src, 2, 2, 8, (uint8_t *) dst, 24, &rect);
   WII_CHECK_U32(dst[0], 0x11111111u);
   WII_CHECK_U32(dst[1], 0u);
}
