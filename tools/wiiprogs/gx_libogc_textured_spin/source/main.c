/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * libogc textured GX animation fixture: textures and TEV on screen.
 *
 * Two rotating triangles sample the two textures from gx_libogc_textured:
 * the RGB5A3 checkerboard on the left and the CI8/TLUT ramp on the right,
 * both through GX_MODULATE with blend and depth test enabled. It draws
 * TEXTURED_FRAMES frames and exits with sc, so vm_test presents each frame
 * and a real Wii U or Cemu shows the result for long enough to inspect.
 *
 * 0x80001000 holds the number of frames drawn, for the VM's result file.
 */

#include <gccore.h>
#include <math.h>
#include <string.h>

#define TEXTURED_FRAMES 600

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

/* Rotation around z with a translation, for the position matrix. */
static void
model_matrix(Mtx m, f32 radians, f32 x, f32 y)
{
   const f32 c = cosf(radians);
   const f32 s = sinf(radians);
   m[0][0] = c;
   m[0][1] = -s;
   m[0][2] = 0.0f;
   m[0][3] = x;
   m[1][0] = s;
   m[1][1] = c;
   m[1][2] = 0.0f;
   m[1][3] = y;
   m[2][0] = 0.0f;
   m[2][1] = 0.0f;
   m[2][2] = 1.0f;
   m[2][3] = 0.0f;
}

int
main(void)
{
   Mtx viewMtx;
   Mtx44 projection;
   GXTexObj rgb5a3;
   GXTexObj c8;
   GXTlutObj palette;
   volatile u32 *const frames_drawn = (volatile u32 *) 0x80001000;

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

   for (u32 frame = 0; frame < TEXTURED_FRAMES; frame++) {
      const f32 angle = (f32) frame * 0.02f;
      /* Left triangle: RGB5A3 in map 0. */
      model_matrix(viewMtx, angle, -0.55f, 0.0f);
      GX_LoadPosMtxImm(viewMtx, GX_PNMTX0);
      GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLOR0A0);
      draw_triangle();
      /* Right triangle: CI8 through TLUT0 in map 1. */
      model_matrix(viewMtx, -angle, 0.55f, 0.0f);
      GX_LoadPosMtxImm(viewMtx, GX_PNMTX0);
      GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP1, GX_COLOR0A0);
      draw_triangle();
      GX_CopyDisp(s_xfb, GX_TRUE);
      GX_DrawDone();
      *frames_drawn = frame + 1;
   }

   /* The host and Wii U runners end the run at an sc with the exit marker
    * in r0 (WII_SC_EXIT_MARKER, "TUCX"); any other sc is a system call. */
   __asm__ volatile("lis 0, 0x5455\n\tori 0, 0, 0x4358\n\tsc" : : : "r0", "memory");

   for (;;) {
   }
   return 0;
}
