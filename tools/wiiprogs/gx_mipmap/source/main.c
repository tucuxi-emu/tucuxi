/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * gx_mipmap - the program's own smaller versions of a texture, the LOD range,
 * the LOD bias and anisotropic filtering.
 *
 * Every level of the texture has a colour of its own, which no real program
 * does, so the picture shows which level the graphics chip took. README.md
 * describes the picture.
 */

#include <gccore.h>

#define WIDTH 640
#define HEIGHT 480

/* RGB5A3 in 4x4 blocks of 32 bytes: 32x32, 16x16, 8x8, then 4x4, 2x2 and 1x1,
 * which take a block each. Not in .bss, which is not in the DOL image and which
 * the host VM does not map. */
#define SIDE 32
#define LEVELS 6
#define TEXELS ((64 + 16 + 4 + 1 + 1 + 1) * 16)
static u16 s_image[TEXELS] __attribute__((aligned(32))) = { 1 };

/* Red, green, blue, yellow, magenta, cyan. */
static const u16 k_colors[LEVELS] = { 0xE084, 0x8704, 0x909F, 0xEF24, 0xE09C, 0x8F9C };
#define WHITE 0xFFFF

static u8 s_fifo[256 * 1024] __attribute__((aligned(32)));
/* Where the picture is copied; a frame ends there. Nothing scans it out. */
static u8 s_xfb[WIDTH * 528 * 2] __attribute__((aligned(32)));

/* Each level in its colour, with a white top left quarter: a level read with a
 * wrong size or row length would not show one clean corner. */
static void
make_image(void)
{
   u16 *block = s_image;
   for (u32 level = 0; level < LEVELS; level++) {
      const u32 side = SIDE >> level;
      for (u32 by = 0; by < side; by += 4) {
         for (u32 bx = 0; bx < side; bx += 4) {
            for (u32 i = 0; i < 16; i++) {
               const bool corner = bx + (i & 3) < side / 2 && by + (i >> 2) < side / 2;
               block[i] = corner ? WHITE : k_colors[level];
            }
            block += 16;
         }
      }
   }
   DCFlushRange(s_image, sizeof(s_image));
}

static void
use_image(u8 filter, f32 min_lod, f32 max_lod, f32 bias, u8 anisotropy)
{
   GXTexObj image;
   GX_InitTexObj(&image, s_image, SIDE, SIDE, GX_TF_RGB5A3, GX_REPEAT, GX_REPEAT, GX_TRUE);
   GX_InitTexObjLOD(&image, filter, GX_NEAR, min_lod, max_lod, bias, GX_DISABLE, GX_ENABLE,
                    anisotropy);
   GX_LoadTexObj(&image, GX_TEXMAP0);
}

static void
corner(f32 x, f32 y, f32 z, f32 s, f32 t)
{
   GX_Position3f32(x, y, z);
   GX_TexCoord2f32(s, t);
}

/* A square of the screen with `repeat` images across. */
static void
square(f32 x, f32 y, f32 side, f32 repeat)
{
   GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
   corner(x, y, 0.0f, 0.0f, 0.0f);
   corner(x + side, y, 0.0f, repeat, 0.0f);
   corner(x + side, y + side, 0.0f, repeat, repeat);
   corner(x, y + side, 0.0f, 0.0f, repeat);
   GX_End();
}

/* The LOD range alone picks the level, whatever the size on the screen. */
static void
draw_levels(void)
{
   for (u32 level = 0; level < LEVELS; level++) {
      use_image(GX_NEAR_MIP_NEAR, level, level, 0.0f, GX_ANISO_1);
      square(35.0f + 100.0f * (f32) level, 30.0f, 70.0f, 1.0f);
   }
}

/* The same square with another bias, which moves the level. The numbers keep the
 * result away from the border between two levels, also on a TV that shows the
 * picture 1.5 times as large. */
static void
draw_bias(void)
{
   static const f32 bias[3] = { 1.625f, 2.625f, 3.625f };
   for (u32 i = 0; i < 3; i++) {
      use_image(GX_NEAR_MIP_NEAR, 0.0f, 10.0f, bias[i], GX_ANISO_1);
      square(30.0f + 100.0f * (f32) i, 130.0f, 80.0f, 1.0f);
   }
   use_image(GX_NEAR_MIP_NEAR, 0.0f, 10.0f, -1.375f, GX_ANISO_1);
   square(330.0f, 130.0f, 80.0f, 8.0f);
   /* No mip filter: always the first level. */
   use_image(GX_NEAR, 0.0f, 10.0f, 3.625f, GX_ANISO_1);
   square(430.0f, 130.0f, 80.0f, 1.0f);
   /* Half way between two levels, mixed. */
   use_image(GX_NEAR_MIP_LIN, 0.5f, 0.5f, 0.0f, GX_ANISO_1);
   square(530.0f, 130.0f, 80.0f, 1.0f);
}

/* Two floors that run into the distance, without and with anisotropy. */
static void
draw_floors(void)
{
   Mtx44 projection;
   guPerspective(projection, 60.0f, (f32) WIDTH / (f32) HEIGHT, 1.0f, 100.0f);
   GX_LoadProjectionMtx(projection, GX_PERSPECTIVE);
   for (u32 i = 0; i < 2; i++) {
      const f32 left = i == 0 ? -20.0f : 0.05f;
      const f32 right = i == 0 ? -0.05f : 20.0f;
      use_image(GX_LIN_MIP_LIN, 0.0f, 10.0f, 0.0f, i == 0 ? GX_ANISO_1 : GX_ANISO_4);
      GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
      corner(left, -1.0f, -60.0f, left * 3.0f, -180.0f);
      corner(right, -1.0f, -60.0f, right * 3.0f, -180.0f);
      corner(right, -1.0f, -1.2f, right * 3.0f, -3.6f);
      corner(left, -1.0f, -1.2f, left * 3.0f, -3.6f);
      GX_End();
   }
}

int
main(void)
{
   Mtx view;
   Mtx44 projection;

   GX_Init(s_fifo, sizeof(s_fifo));
   GX_SetDispCopySrc(0, 0, WIDTH, HEIGHT);
   GX_SetDispCopyDst(WIDTH, HEIGHT);
   GX_SetViewport(0.0f, 0.0f, WIDTH, HEIGHT, 0.0f, 1.0f);
   GX_SetScissor(0, 0, WIDTH, HEIGHT);
   GX_SetZMode(GX_DISABLE, GX_ALWAYS, GX_DISABLE);
   GX_SetBlendMode(GX_BM_NONE, GX_BL_ONE, GX_BL_ZERO, GX_LO_CLEAR);
   GX_SetCullMode(GX_CULL_NONE);

   guMtxIdentity(view);
   GX_LoadPosMtxImm(view, GX_PNMTX0);
   guOrtho(projection, 0.0f, HEIGHT, 0.0f, WIDTH, 0.0f, 1.0f);
   GX_LoadProjectionMtx(projection, GX_ORTHOGRAPHIC);

   GX_SetNumTexGens(1);
   GX_SetTexCoordGen(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY);
   GX_SetNumChans(0);
   GX_SetNumTevStages(1);
   GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLORNULL);
   GX_SetTevOp(GX_TEVSTAGE0, GX_REPLACE);

   GX_ClearVtxDesc();
   GX_SetVtxDesc(GX_VA_POS, GX_DIRECT);
   GX_SetVtxDesc(GX_VA_TEX0, GX_DIRECT);
   GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
   GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_TEX0, GX_TEX_ST, GX_F32, 0);

   make_image();
   draw_levels();
   draw_bias();
   draw_floors();
   GX_CopyDisp(s_xfb, GX_TRUE);
   GX_DrawDone();

   /* The host and Wii U runners end the run at an sc with the exit marker
    * in r0 (WII_SC_EXIT_MARKER, "TUCX"); any other sc is a system call. */
   __asm__ volatile("lis 0, 0x5455\n\tori 0, 0, 0x4358\n\tsc" : : : "r0", "memory");
   for (;;) {
   }
   return 0;
}
