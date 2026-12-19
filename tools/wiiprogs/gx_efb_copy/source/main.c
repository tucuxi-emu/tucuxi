/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * libogc EFB copy fixture.
 *
 * Draws a triangle, copies a 64x64 EFB region into a texture, draws a second
 * triangle, then copies the EFB to a fake external framebuffer and exits
 * with sc. It exercises the BP copy registers (0x49-0x52) in the order a
 * render-to-texture program uses them: one texture copy in the middle of a
 * frame, then a display copy that ends it. Like the other GX fixtures it
 * does no VIDEO setup.
 */

#include <gccore.h>
#include <string.h>

static u8 s_fifo[256 * 1024] __attribute__((aligned(32)));
static u8 s_xfb[640 * 528 * 2] __attribute__((aligned(32)));
static u8 s_texture[64 * 64 * 4] __attribute__((aligned(32)));

static void
draw_triangle(void)
{
   GX_Begin(GX_TRIANGLES, GX_VTXFMT0, 3);
   GX_Position3f32(0.0f, 0.5f, -0.5f);
   GX_Color4u8(255, 0, 0, 255);
   GX_Position3f32(-0.5f, -0.5f, -0.5f);
   GX_Color4u8(0, 255, 0, 255);
   GX_Position3f32(0.5f, -0.5f, -0.5f);
   GX_Color4u8(0, 0, 255, 255);
   GX_End();
}

int
main(void)
{
   Mtx view;
   Mtx44 projection;
   const GXColor clear = { 0, 0, 255, 255 };

   GX_Init(s_fifo, sizeof(s_fifo));
   GX_SetViewport(0.0f, 0.0f, 640.0f, 528.0f, 0.0f, 1.0f);
   GX_SetScissor(0, 0, 640, 528);
   GX_SetCullMode(GX_CULL_NONE);
   GX_SetZMode(GX_ENABLE, GX_LEQUAL, GX_ENABLE);
   GX_SetCopyClear(clear, GX_MAX_Z24);

   guMtxIdentity(view);
   GX_LoadPosMtxImm(view, GX_PNMTX0);
   guOrtho(projection, 1.0f, -1.0f, -1.0f, 1.0f, 0.0f, 1.0f);
   GX_LoadProjectionMtx(projection, GX_ORTHOGRAPHIC);
   GX_SetNumTexGens(0);
   GX_SetNumChans(1);
   GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORDNULL, GX_TEXMAP_NULL, GX_COLOR0A0);
   GX_SetTevOp(GX_TEVSTAGE0, GX_PASSCLR);

   GX_ClearVtxDesc();
   GX_SetVtxDesc(GX_VA_POS, GX_DIRECT);
   GX_SetVtxDesc(GX_VA_CLR0, GX_DIRECT);
   GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
   GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);

   /* Frame 1: draw, copy a 64x64 EFB region to a texture, draw again. The
    * texture copy does not end the frame. */
   draw_triangle();
   GX_SetTexCopySrc(16, 16, 64, 64);
   GX_SetTexCopyDst(64, 64, GX_TF_RGBA8, GX_FALSE);
   GX_CopyTex(s_texture, GX_TRUE);
   GX_PixModeSync();
   draw_triangle();

   /* The display copy ends the frame: 640x528 EFB to the external buffer. */
   GX_SetDispCopySrc(0, 0, 640, 528);
   GX_SetDispCopyDst(640, 528);
   GX_CopyDisp(s_xfb, GX_FALSE);
   GX_DrawDone();

   /* The host and Wii U runners end the run at an sc with the exit marker
    * in r0 (WII_SC_EXIT_MARKER, "TUCX"); any other sc is a system call. */
   __asm__ volatile("lis 0, 0x5455\n\tori 0, 0, 0x4358\n\tsc" : : : "r0", "memory");
   for (;;) {
   }
   return 0;
}
