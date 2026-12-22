/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * libogc GX animation fixture: the live Wii to Wii U path test.
 *
 * Draws SPIN_FRAMES frames through the normal libogc GX API. Each frame is a
 * vertex-coloured triangle rotated 2 degrees further than the last, over a
 * static quad, then GX_DrawDone. Like gx_libogc_triangle it does no VIDEO
 * setup, so it exercises only the GX device path; frames are presented by the
 * VM (vm_test draws each completed frame with GX2). It then exits with sc.
 *
 * The rotation uses an incremental recurrence instead of sinf/cosf so the
 * fixture depends on nothing beyond GX and basic floating point.
 *
 * 0x80001000 holds the number of frames drawn, for the VM's result file.
 */

#include <gccore.h>

#define SPIN_FRAMES 3600

/* cos and sin of 2 degrees. */
#define STEP_COS 0.99939083f
#define STEP_SIN 0.03489950f

static u8 s_fifo[256 * 1024] __attribute__((aligned(32)));
/* Where the picture is copied; a frame ends there. Nothing scans it out. */
static u8 s_xfb[640 * 528 * 2] __attribute__((aligned(32)));

static void
draw_quad(void)
{
   /* A dim band across the bottom of the screen. */
   GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
   GX_Position3f32(-0.9f, -0.75f, -0.6f);
   GX_Color4u8(40, 40, 70, 255);
   GX_Position3f32(0.9f, -0.75f, -0.6f);
   GX_Color4u8(40, 40, 70, 255);
   GX_Position3f32(0.9f, -0.9f, -0.6f);
   GX_Color4u8(90, 90, 140, 255);
   GX_Position3f32(-0.9f, -0.9f, -0.6f);
   GX_Color4u8(90, 90, 140, 255);
   GX_End();
}

static void
draw_triangle(f32 c, f32 s)
{
   /* Rotate the unit triangle by (c, s) around z, scaled to fit. */
   static const f32 base[3][2] = {
      { 0.0f, 0.6f },
      { -0.52f, -0.3f },
      { 0.52f, -0.3f },
   };
   static const u8 colours[3][4] = {
      { 255, 0, 0, 255 },
      { 0, 255, 0, 255 },
      { 0, 0, 255, 255 },
   };
   GX_Begin(GX_TRIANGLES, GX_VTXFMT0, 3);
   for (int i = 0; i < 3; i++) {
      const f32 x = base[i][0] * c - base[i][1] * s;
      const f32 y = base[i][0] * s + base[i][1] * c;
      GX_Position3f32(x * 0.75f, y, -0.5f); /* 4:3 aspect correction */
      GX_Color4u8(colours[i][0], colours[i][1], colours[i][2], colours[i][3]);
   }
   GX_End();
}

int
main(void)
{
   Mtx view;
   Mtx44 projection;
   volatile u32 *const frames_drawn = (volatile u32 *) 0x80001000;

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

   f32 c = 1.0f;
   f32 s = 0.0f;
   for (u32 frame = 0; frame < SPIN_FRAMES; frame++) {
      draw_quad();
      draw_triangle(c, s);
      GX_CopyDisp(s_xfb, GX_TRUE);
      GX_DrawDone();
      *frames_drawn = frame + 1;

      const f32 next_c = c * STEP_COS - s * STEP_SIN;
      const f32 next_s = c * STEP_SIN + s * STEP_COS;
      /* One Newton step keeps (c, s) on the unit circle. */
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
