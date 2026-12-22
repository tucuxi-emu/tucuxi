/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * CPU benchmark with a GX frame per batch: measures interpreter speed.
 *
 * Each frame runs one batch of fixed work, then draws a progress bar and a
 * spinning triangle and waits in GX_DrawDone. The batch mixes the kinds of
 * work games do:
 *
 *   integer  table-driven CRC32 over a 4 KiB buffer (loads, shifts, xor)
 *   float    chained 4x4 single-precision matrix multiplies (fmul/fadd)
 *   double   a polynomial and a reciprocal series in double precision
 *   memory   memcpy of 8 KiB and an insertion sort of 128 words (branches)
 *
 * The VM (vm_test) shows one guest frame per display refresh, so the frame
 * rate falls below 60 once the interpreter cannot finish a batch in a frame.
 * vm_test's result file reports the interpreter's MIPS directly.
 *
 * Results:
 *   0x80001000  frames completed
 *   0x80001004  checksum of all work (identical on every correct
 *               interpreter; compare host and hardware)
 *
 * No libm: everything is basic arithmetic.
 */

#include <gccore.h>
#include <string.h>

#define BENCH_FRAMES 600
/* Repeats of the whole batch per frame: about 527,000 instructions per
 * frame, so 60 fps needs about 32 MIPS. */
#define BATCH_REPEAT 4

#define STEP_COS 0.99939083f
#define STEP_SIN 0.03489950f

static u8 s_fifo[256 * 1024] __attribute__((aligned(32)));
/* Where the picture is copied; a frame ends there. Nothing scans it out. */
static u8 s_xfb[640 * 528 * 2] __attribute__((aligned(32)));

static u32 s_crc_table[256];
static u8 s_buffer[4096];
static u8 s_copy[8192];
static u8 s_source[8192];
static u32 s_sort[128];

static void
crc_init(void)
{
   for (u32 i = 0; i < 256; i++) {
      u32 c = i;
      for (int k = 0; k < 8; k++) {
         c = (c & 1u) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      }
      s_crc_table[i] = c;
   }
}

static u32
work_integer(u32 seed)
{
   for (u32 i = 0; i < sizeof(s_buffer); i++) {
      seed = seed * 1103515245u + 12345u;
      s_buffer[i] = (u8) (seed >> 16);
   }
   u32 crc = 0xFFFFFFFFu;
   for (u32 i = 0; i < sizeof(s_buffer); i++) {
      crc = s_crc_table[(crc ^ s_buffer[i]) & 0xFFu] ^ (crc >> 8);
   }
   return ~crc;
}

static u32
work_float(u32 seed)
{
   f32 a[4][4];
   f32 b[4][4];
   f32 c[4][4];
   for (int i = 0; i < 4; i++) {
      for (int j = 0; j < 4; j++) {
         a[i][j] = (f32) ((seed >> ((i * 4 + j) & 15)) & 7) * 0.125f + (i == j ? 1.0f : 0.0f);
         b[i][j] = (i == j) ? 0.5f : 0.0625f * (f32) (i - j);
      }
   }
   for (int n = 0; n < 64; n++) {
      for (int i = 0; i < 4; i++) {
         for (int j = 0; j < 4; j++) {
            c[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j] +
                      a[i][3] * b[3][j];
         }
      }
      /* Keep values bounded: renormalize by the largest element's scale. */
      for (int i = 0; i < 4; i++) {
         for (int j = 0; j < 4; j++) {
            a[i][j] = c[i][j] * 0.5f + (i == j ? 0.5f : 0.0f);
         }
      }
   }
   f32 sum = 0.0f;
   for (int i = 0; i < 4; i++) {
      for (int j = 0; j < 4; j++) {
         sum += a[i][j];
      }
   }
   return (u32) (s32) (sum * 1024.0f);
}

static u32
work_double(u32 seed)
{
   f64 x = (f64) (seed & 0xFFFF) / 65536.0;
   f64 poly = 0.0;
   static const f64 coefficients[8] = { 1.0, -0.5, 0.25, -0.125, 0.0625, -0.03125,
                                        0.015625, -0.0078125 };
   for (int n = 0; n < 128; n++) {
      f64 p = coefficients[7];
      for (int k = 6; k >= 0; k--) {
         p = p * x + coefficients[k];
      }
      poly += p;
      x = x * 0.999 + 0.0001;
   }
   f64 series = 0.0;
   for (int n = 1; n <= 256; n++) {
      series += 1.0 / (f64) (n * n);
   }
   return (u32) (s32) (poly * 1000.0) ^ (u32) (s32) (series * 1000000.0);
}

static u32
work_memory(u32 seed)
{
   for (u32 i = 0; i < sizeof(s_source); i += 4) {
      seed = seed * 1664525u + 1013904223u;
      memcpy(&s_source[i], &seed, 4);
   }
   memcpy(s_copy, s_source, sizeof(s_copy));
   for (u32 i = 0; i < 128; i++) {
      memcpy(&s_sort[i], &s_copy[i * 64], 4);
   }
   for (int i = 1; i < 128; i++) {
      const u32 key = s_sort[i];
      int j = i - 1;
      while (j >= 0 && s_sort[j] > key) {
         s_sort[j + 1] = s_sort[j];
         j--;
      }
      s_sort[j + 1] = key;
   }
   return s_sort[0] ^ s_sort[64] ^ s_sort[127] ^ s_copy[sizeof(s_copy) - 1];
}

static void
draw_frame(u32 frame, f32 c, f32 s)
{
   /* Progress bar: grows from left to right over the run. */
   const f32 right = -0.9f + 1.8f * (f32) (frame + 1) / (f32) BENCH_FRAMES;
   GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
   GX_Position3f32(-0.9f, -0.75f, -0.6f);
   GX_Color4u8(200, 160, 40, 255);
   GX_Position3f32(right, -0.75f, -0.6f);
   GX_Color4u8(200, 160, 40, 255);
   GX_Position3f32(right, -0.9f, -0.6f);
   GX_Color4u8(120, 90, 20, 255);
   GX_Position3f32(-0.9f, -0.9f, -0.6f);
   GX_Color4u8(120, 90, 20, 255);
   GX_End();

   static const f32 base[3][2] = { { 0.0f, 0.5f }, { -0.43f, -0.25f }, { 0.43f, -0.25f } };
   static const u8 colours[3][3] = { { 255, 255, 255 }, { 255, 120, 0 }, { 0, 160, 255 } };
   GX_Begin(GX_TRIANGLES, GX_VTXFMT0, 3);
   for (int i = 0; i < 3; i++) {
      const f32 x = base[i][0] * c - base[i][1] * s;
      const f32 y = base[i][0] * s + base[i][1] * c;
      GX_Position3f32(x * 0.75f, y + 0.1f, -0.5f);
      GX_Color4u8(colours[i][0], colours[i][1], colours[i][2], 255);
   }
   GX_End();
}

int
main(void)
{
   Mtx view;
   Mtx44 projection;
   volatile u32 *const results = (volatile u32 *) 0x80001000;

   GX_Init(s_fifo, sizeof(s_fifo));
   GX_SetDispCopySrc(0, 0, 640, 528);
   GX_SetDispCopyDst(640, 528);
   GX_SetViewport(0.0f, 0.0f, 640.0f, 528.0f, 0.0f, 1.0f);
   GX_SetScissor(0, 0, 640, 528);
   GX_SetCullMode(GX_CULL_NONE);
   GX_SetZMode(GX_DISABLE, GX_ALWAYS, GX_DISABLE);
   guMtxIdentity(view);
   GX_LoadPosMtxImm(view, GX_PNMTX0);
   guOrtho(projection, 1.0f, -1.0f, -1.0f, 1.0f, 0.0f, 1.0f);
   GX_LoadProjectionMtx(projection, GX_ORTHOGRAPHIC);
   GX_SetNumTexGens(0);
   GX_SetNumChans(1);
   GX_SetChanCtrl(GX_COLOR0A0, GX_DISABLE, GX_SRC_REG, GX_SRC_VTX, GX_LIGHTNULL,
                  GX_DF_NONE, GX_AF_NONE);
   GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORDNULL, GX_TEXMAP_NULL, GX_COLOR0A0);
   GX_SetTevOp(GX_TEVSTAGE0, GX_PASSCLR);
   GX_ClearVtxDesc();
   GX_SetVtxDesc(GX_VA_POS, GX_DIRECT);
   GX_SetVtxDesc(GX_VA_CLR0, GX_DIRECT);
   GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
   GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);

   crc_init();
   u32 checksum = 0;
   f32 c = 1.0f;
   f32 s = 0.0f;
   for (u32 frame = 0; frame < BENCH_FRAMES; frame++) {
      for (int r = 0; r < BATCH_REPEAT; r++) {
         const u32 seed = frame * 7919u + (u32) r;
         checksum = (checksum << 5 | checksum >> 27) ^ work_integer(seed);
         checksum = (checksum << 5 | checksum >> 27) ^ work_float(seed);
         checksum = (checksum << 5 | checksum >> 27) ^ work_double(seed);
         checksum = (checksum << 5 | checksum >> 27) ^ work_memory(seed);
      }

      draw_frame(frame, c, s);
      GX_CopyDisp(s_xfb, GX_TRUE);
      GX_DrawDone();
      results[0] = frame + 1;
      results[1] = checksum;

      const f32 next_c = c * STEP_COS - s * STEP_SIN;
      const f32 next_s = c * STEP_SIN + s * STEP_COS;
      const f32 scale = 0.5f * (3.0f - (next_c * next_c + next_s * next_s));
      c = next_c * scale;
      s = next_s * scale;
   }

   /* The host and Wii U runners end the run at an sc with the exit marker
    * in r0 (WII_SC_EXIT_MARKER, "TUCX"); any other sc is a system call. */
   __asm__ volatile("lis 0, 0x5455\n\tori 0, 0, 0x4358\n\tsc" : : : "r0", "memory");
   for (;;) {
   }
   return 0;
}
