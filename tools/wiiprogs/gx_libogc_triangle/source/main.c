/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * libogc GX triangle fixture.
 *
 * Calls GX_Init and draws one unlit, vertex-coloured triangle through the
 * normal libogc GX API, then exits with sc. No VIDEO setup is done, so the
 * fixture isolates the GX device path from VI and framebuffer allocation.
 */

#include <gccore.h>

/* Command FIFO backing store; GX requires a 32-byte aligned buffer. */
static u8 s_fifo[256 * 1024] __attribute__((aligned(32)));
/* Where the picture is copied; a frame ends there. Nothing scans it out. */
static u8 s_xfb[640 * 528 * 2] __attribute__((aligned(32)));

int
main(void)
{
   Mtx viewMtx;
   Mtx44 projection;

   GX_Init(s_fifo, sizeof(s_fifo));
   GX_SetDispCopySrc(0, 0, 640, 528);
   GX_SetDispCopyDst(640, 528);

   GXColor clearColor = {0, 0, 0, 0};
   GX_SetCopyClear(clearColor, GX_MAX_Z24);
   GX_SetViewport(0.0f, 0.0f, 640.0f, 528.0f, 0.0f, 1.0f);
   GX_SetScissor(0, 0, 640, 528);
   GX_SetDither(GX_DISABLE);
   GX_SetBlendMode(GX_BM_NONE, GX_BL_ONE, GX_BL_ZERO, GX_LO_CLEAR);
   GX_SetColorUpdate(GX_ENABLE);
   GX_SetAlphaUpdate(GX_DISABLE);
   GX_SetZMode(GX_DISABLE, GX_ALWAYS, GX_DISABLE);
   GX_SetCullMode(GX_CULL_NONE);
   GX_SetClipMode(GX_CLIP_DISABLE);

   guMtxIdentity(viewMtx);
   GX_LoadPosMtxImm(viewMtx, GX_PNMTX0);
   /* Unit orthographic projection: x and y in [-1, 1] fill the viewport,
    * z in [0, -1] is the depth range. GX_Init does not load a projection. */
   guOrtho(projection, 1.0f, -1.0f, -1.0f, 1.0f, 0.0f, 1.0f);
   GX_LoadProjectionMtx(projection, GX_ORTHOGRAPHIC);
   GX_SetNumTexGens(0);
   GX_SetNumChans(0);
   GX_SetTexCoordGen(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_POS, GX_IDENTITY);

   GX_ClearVtxDesc();
   GX_SetVtxDesc(GX_VA_POS, GX_DIRECT);
   GX_SetVtxDesc(GX_VA_CLR0, GX_DIRECT);
   GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
   GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);

   GX_Begin(GX_TRIANGLES, GX_VTXFMT0, 3);
   GX_Position3f32(0.0f, 0.5f, 0.0f);
   GX_Color4u8(255, 0, 0, 255);
   GX_Position3f32(-0.5f, -0.5f, 0.0f);
   GX_Color4u8(0, 255, 0, 255);
   GX_Position3f32(0.5f, -0.5f, 0.0f);
   GX_Color4u8(0, 0, 255, 255);
   GX_End();

   GX_CopyDisp(s_xfb, GX_TRUE);
   GX_DrawDone();

   /* The host and Wii U runners end the run at an sc with the exit marker
    * in r0 (WII_SC_EXIT_MARKER, "TUCX"); any other sc is a system call. */
   __asm__ volatile("lis 0, 0x5455\n\tori 0, 0, 0x4358\n\tsc" : : : "r0", "memory");

   for (;;) {
   }
   return 0;
}
