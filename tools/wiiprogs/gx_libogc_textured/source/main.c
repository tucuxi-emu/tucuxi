/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * libogc textured GX fixture.
 *
 * Draws two triangles whose positions and colours come from indexed vertex
 * arrays (GX_SetArray with GX_INDEX8), sampling an 8x8 RGB5A3 texture in
 * map 0 and an 8x4 C8 texture with an RGB5A3 TLUT in map 1, through TEV
 * GX_MODULATE. It exercises indexed attribute fetch from guest memory, the
 * texture image/TLUT BP registers and the TEV setup, then exits with sc.
 * Like gx_libogc_triangle, it does no VIDEO setup.
 */

#include <gccore.h>
#include <string.h>

/* Command FIFO backing store; GX requires a 32-byte aligned buffer. */
static u8 s_fifo[256 * 1024] __attribute__((aligned(32)));
/* Where the picture is copied; a frame ends there. Nothing scans it out. */
static u8 s_xfb[640 * 528 * 2] __attribute__((aligned(32)));

/* Three positions, deliberately stored in the reverse of draw order so a
 * decoder that ignores the index would place them wrongly. */
static f32 s_positions[3 * 3] __attribute__((aligned(32))) = {
   0.5f, -0.5f, 0.0f,  /* index 0: bottom right */
   -0.5f, -0.5f, 0.0f, /* index 1: bottom left */
   0.0f, 0.5f, 0.0f,   /* index 2: top */
};

/* RGBA8 colours, index 0 red, 1 green, 2 blue. */
static u8 s_colors[3 * 4] __attribute__((aligned(32))) = {
   255, 0, 0, 255,
   0, 255, 0, 255,
   0, 0, 255, 255,
};

/* 8x8 RGB5A3: two 4x4 blocks per row of blocks, 32 bytes each. */
static u16 s_rgb5a3[8 * 8] __attribute__((aligned(32)));
/* 8x4 C8: one 32-byte block. */
static u8 s_c8[8 * 4] __attribute__((aligned(32)));
/* 16-entry RGB5A3 palette (TLUT loads move 16-entry units). */
static u16 s_palette[16] __attribute__((aligned(32)));

static void
make_textures(void)
{
   /* Checkerboard of opaque white and opaque red, one 4x4 block each. */
   for (unsigned block = 0; block < 4; block++) {
      const u16 texel = ((block ^ (block >> 1)) & 1) ? 0xFC00 : 0xFFFF;
      for (unsigned i = 0; i < 16; i++) {
         s_rgb5a3[block * 16 + i] = texel;
      }
   }
   for (unsigned i = 0; i < sizeof(s_c8); i++) {
      s_c8[i] = (u8)(i & 15);
   }
   for (unsigned i = 0; i < 16; i++) {
      /* Opaque RGB555 ramp from black to green. */
      s_palette[i] = (u16)(0x8000 | ((i * 2) << 5));
   }
   DCFlushRange(s_rgb5a3, sizeof(s_rgb5a3));
   DCFlushRange(s_c8, sizeof(s_c8));
   DCFlushRange(s_palette, sizeof(s_palette));
}

static void
draw_triangle(void)
{
   GX_Begin(GX_TRIANGLES, GX_VTXFMT0, 3);
   GX_Position1x8(2);
   GX_Color1x8(0);
   GX_TexCoord2f32(0.5f, 0.0f);
   GX_Position1x8(1);
   GX_Color1x8(1);
   GX_TexCoord2f32(0.0f, 1.0f);
   GX_Position1x8(0);
   GX_Color1x8(2);
   GX_TexCoord2f32(1.0f, 1.0f);
   GX_End();
}

int
main(void)
{
   Mtx viewMtx;
   Mtx44 projection;
   GXTexObj rgb5a3;
   GXTexObj c8;
   GXTlutObj palette;

   GX_Init(s_fifo, sizeof(s_fifo));
   GX_SetDispCopySrc(0, 0, 640, 528);
   GX_SetDispCopyDst(640, 528);

   GX_SetViewport(0.0f, 0.0f, 640.0f, 528.0f, 0.0f, 1.0f);
   GX_SetScissor(0, 0, 640, 528);
   GX_SetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA, GX_LO_CLEAR);
   GX_SetZMode(GX_ENABLE, GX_LEQUAL, GX_ENABLE);
   GX_SetCullMode(GX_CULL_NONE);

   guMtxIdentity(viewMtx);
   GX_LoadPosMtxImm(viewMtx, GX_PNMTX0);
   guOrtho(projection, 1.0f, -1.0f, -1.0f, 1.0f, 0.0f, 1.0f);
   GX_LoadProjectionMtx(projection, GX_ORTHOGRAPHIC);

   make_textures();
   GX_InitTexObj(&rgb5a3, s_rgb5a3, 8, 8, GX_TF_RGB5A3, GX_CLAMP, GX_CLAMP, GX_FALSE);
   GX_LoadTexObj(&rgb5a3, GX_TEXMAP0);
   GX_InitTlutObj(&palette, s_palette, GX_TL_RGB5A3, 16);
   GX_LoadTlut(&palette, GX_TLUT0);
   GX_InitTexObjCI(&c8, s_c8, 8, 4, GX_TF_CI8, GX_REPEAT, GX_REPEAT, GX_FALSE, GX_TLUT0);
   GX_LoadTexObj(&c8, GX_TEXMAP1);

   GX_SetNumChans(1);
   GX_SetNumTexGens(1);
   GX_SetTexCoordGen(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY);
   GX_SetNumTevStages(1);
   GX_SetTevOp(GX_TEVSTAGE0, GX_MODULATE);

   GX_ClearVtxDesc();
   GX_SetVtxDesc(GX_VA_POS, GX_INDEX8);
   GX_SetVtxDesc(GX_VA_CLR0, GX_INDEX8);
   GX_SetVtxDesc(GX_VA_TEX0, GX_DIRECT);
   GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
   GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);
   GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_TEX0, GX_TEX_ST, GX_F32, 0);
   GX_SetArray(GX_VA_POS, s_positions, 3 * sizeof(f32));
   GX_SetArray(GX_VA_CLR0, s_colors, 4 * sizeof(u8));
   DCFlushRange(s_positions, sizeof(s_positions));
   DCFlushRange(s_colors, sizeof(s_colors));

   /* First triangle samples the RGB5A3 texture in map 0. */
   GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLOR0A0);
   draw_triangle();
   /* Second triangle samples the colour-indexed texture in map 1. */
   GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP1, GX_COLOR0A0);
   draw_triangle();

   GX_CopyDisp(s_xfb, GX_TRUE);
   GX_DrawDone();

   /* The host and Wii U runners end the run at an sc with the exit marker
    * in r0 (WII_SC_EXIT_MARKER, "TUCX"); any other sc is a system call. */
   __asm__ volatile("lis 0, 0x5455\n\tori 0, 0, 0x4358\n\tsc" : : : "r0", "memory");

   for (;;) {
   }
   return 0;
}
