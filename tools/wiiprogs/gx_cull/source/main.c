/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * libogc GX cull fixture: which winding is GX's front, and which face the
 * GEN_MODE cull mode culls.
 *
 * Four quads are drawn side by side, one per cull mode (none, front, back,
 * all), each over a 2x2 texture of four distinctly coloured texels. The
 * quads are wound counter-clockwise as seen by the viewer: the triangle strip
 * starts bottom-left, bottom-right, top-left, so cross(p1 - p0, p2 - p0)
 * points at the viewer (+z). libogc's gx.h calls clockwise faces the front
 * ones, so these should be back faces.
 *
 * The picture answers both questions at once:
 *
 * - GX_CULL_NONE (leftmost) always shows the quad; which of GX_CULL_FRONT
 *   (second) and GX_CULL_BACK (third) hides it names the face a
 *   counter-clockwise winding is in GX's terms, and GX_CULL_ALL (rightmost)
 *   shows nothing;
 * - the texture's own left-to-right order (magenta, cyan on the top row; see
 *   below for the tiled layout) shows whether the image is mirrored on the
 *   way to the screen, which would flip the apparent winding.
 *
 * vm_test culls only when built with GX_CULL_VERIFIED set to 1 in
 * gxToGx2/include/gx/cull.h; see the README. Record the result in
 * docs/hardware-testing.md and, if needed, change GX_CULL_FRONT_FACE.
 *
 * Like gx_libogc_triangle it does no VIDEO setup; vm_test presents the one
 * frame it draws. It then waits, so the picture stays, and exits with sc
 * after a few seconds of guest time.
 */

#include <gccore.h>

#define HOLD_LOOPS 3000000u

static u8 s_fifo[256 * 1024] __attribute__((aligned(32)));
/* Where the picture is copied; a frame ends there. Nothing scans it out. */
static u8 s_xfb[640 * 528 * 2] __attribute__((aligned(32)));

/* 2x2 RGB5A3: the whole image is inside one 4x4 block of 32 bytes (16
 * texels, 2 bytes each), and only the top-left 2x2 texels are the image;
 * the rest is padding. make_image() writes those four. They are
 * initializers (not .bss) because .bss is not in the DOL image and the host
 * VM maps only what is. 0xFC1F is red + blue, 0x83FF green + blue, 0xFFE0
 * red + green, 0xFFFF white. */
static u16 s_image[16] __attribute__((aligned(32))) = {
   0xFC1F, 0x83FF, 0xFFE0, 0xFFFF,
};

static void
make_image(void)
{
   /* Texel order: top-left magenta, top-right cyan, bottom-left yellow,
    * bottom-right white, at texels (y * 4 + x) of the one block. */
   static const u16 texels[4] = { 0xFC1F, 0x83FF, 0xFFE0, 0xFFFF };
   for (unsigned y = 0; y < 2; y++) {
      for (unsigned x = 0; x < 2; x++) {
         s_image[y * 4u + x] = texels[y * 2u + x];
      }
   }
   DCFlushRange(s_image, 32);
}

/* A quad wound counter-clockwise as seen, in a column for its mode, by
 * libogc's numbers: 0 none, 1 front, 2 back, 3 all. */
static void
draw_quad(u8 cull)
{
   const f32 positions[4][3] = {
      { -0.8f, -0.5f, 0.0f }, /* bottom-left */
      { 0.8f, -0.5f, 0.0f },  /* bottom-right */
      { -0.8f, 0.5f, 0.0f },  /* top-left */
      { 0.8f, 0.5f, 0.0f },   /* top-right */
   };
   const f32 coords[4][2] = {
      { 0.0f, 1.0f },
      { 1.0f, 1.0f },
      { 0.0f, 0.0f },
      { 1.0f, 0.0f },
   };
   const f32 x = ((f32) cull - 1.5f) * 0.5f;

   GX_SetCullMode(cull);
   GX_Begin(GX_TRIANGLESTRIP, GX_VTXFMT0, 4);
   for (int i = 0; i < 4; i++) {
      GX_Position3f32(positions[i][0] * 0.45f + x, positions[i][1], positions[i][2]);
      GX_Color4u8(255, 255, 255, 255);
      GX_TexCoord2f32(coords[i][0], coords[i][1]);
   }
   GX_End();
}

int
main(void)
{
   Mtx view;
   Mtx44 projection;
   GXTexObj image;

   GX_Init(s_fifo, sizeof(s_fifo));
   GX_SetDispCopySrc(0, 0, 640, 528);
   GX_SetDispCopyDst(640, 528);
   GX_SetViewport(0.0f, 0.0f, 640.0f, 528.0f, 0.0f, 1.0f);
   GX_SetScissor(0, 0, 640, 528);
   GX_SetZMode(GX_DISABLE, GX_ALWAYS, GX_DISABLE);
   GX_SetBlendMode(GX_BM_NONE, GX_BL_ONE, GX_BL_ZERO, GX_LO_CLEAR);

   guMtxIdentity(view);
   GX_LoadPosMtxImm(view, GX_PNMTX0);
   guOrtho(projection, 1.0f, -1.0f, -1.0f, 1.0f, 0.0f, 1.0f);
   GX_LoadProjectionMtx(projection, GX_ORTHOGRAPHIC);

   make_image();
   GX_InitTexObj(&image, s_image, 2, 2, GX_TF_RGB5A3, GX_CLAMP, GX_CLAMP, GX_FALSE);
   GX_LoadTexObj(&image, GX_TEXMAP0);

   GX_SetNumChans(1);
   GX_SetNumTexGens(1);
   GX_SetTexCoordGen(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY);
   GX_SetNumTevStages(1);
   GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLOR0A0);
   GX_SetTevOp(GX_TEVSTAGE0, GX_REPLACE);

   GX_ClearVtxDesc();
   GX_SetVtxDesc(GX_VA_POS, GX_DIRECT);
   GX_SetVtxDesc(GX_VA_CLR0, GX_DIRECT);
   GX_SetVtxDesc(GX_VA_TEX0, GX_DIRECT);
   GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
   GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);
   GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_TEX0, GX_TEX_ST, GX_F32, 0);

   for (u8 cull = 0; cull < 4; cull++) {
      draw_quad(cull);
   }
   GX_CopyDisp(s_xfb, GX_TRUE);
   GX_DrawDone();

   /* Keep the picture up (the presenter repeats the last frame) while a
    * person reads it, then exit so the run ends by itself. */
   for (volatile u32 i = 0; i < HOLD_LOOPS; i++) {
   }
   /* The host and Wii U runners end the run at an sc with the exit marker
    * in r0 (WII_SC_EXIT_MARKER, "TUCX"); any other sc is a system call. */
   __asm__ volatile("lis 0, 0x5455\n\tori 0, 0, 0x4358\n\tsc" : : : "r0", "memory");
   for (;;) {
   }
   return 0;
}
