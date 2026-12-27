/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * gx_copies - copies of the picture that convert it: half size, greyscale,
 * single channels and depth.
 *
 * Each copy is shown right above the same picture drawn from plain colours,
 * so a wrong one shows at once. README.md describes the picture.
 */

#include <gccore.h>

#define WIDTH 640
#define HEIGHT 480
#define SIZE 64 /* of the picture that is copied */
#define COPIES 15

static u8 s_fifo[256 * 1024] __attribute__((aligned(32)));
/* Where the picture is copied; a frame ends there. Nothing scans it out. */
static u8 s_xfb[WIDTH * 528 * 2] __attribute__((aligned(32)));
static u8 s_texels[COPIES][SIZE * SIZE * 4] __attribute__((aligned(32)));

/* The picture: four squares, left to right and top to bottom. The alphas are
 * exact in 6 bits. The depths have the squares' colours as their bytes. */
static const u32 k_colors[4] = { 0xFF0000FFu, 0x00FF00AAu, 0x0000FF55u, 0xFFFFFF00u };
static const u32 k_depths[4] = { 0xE02040u, 0x20E040u, 0x2040E0u, 0xC0C0C0u };

typedef struct copy
{
   u32 format;
   u8 stripes;  /* Copy the stripes, not the squares. */
   u8 half;     /* At half the size. */
   u8 alpha;    /* Show the texture's alpha instead of its colour. */
   u32 expect[4];
} copy;

static const copy k_copies[COPIES] = {
   /* Half size and greyscale. */
   { GX_TF_RGBA8, 0, 1, 0, { 0xFF0000FFu, 0x00FF00FFu, 0x0000FFFFu, 0xFFFFFFFFu } },
   { GX_TF_RGBA8, 1, 1, 0, { 0x808080FFu, 0x808080FFu, 0x808080FFu, 0x808080FFu } },
   { GX_TF_I4, 0, 0, 0, { 0x555555FFu, 0x999999FFu, 0x222222FFu, 0xEEEEEEFFu } },
   { GX_TF_I8, 0, 0, 0, { 0x525252FFu, 0x909090FFu, 0x292929FFu, 0xEBEBEBFFu } },
   { GX_TF_IA8, 0, 1, 1, { 0xFFFFFFFFu, 0xAAAAAAFFu, 0x555555FFu, 0x000000FFu } },
   /* Single channels. */
   { GX_CTF_R8, 0, 0, 0, { 0xFFFFFFFFu, 0x000000FFu, 0x000000FFu, 0xFFFFFFFFu } },
   { GX_CTF_RA4, 0, 0, 1, { 0xFFFFFFFFu, 0xAAAAAAFFu, 0x555555FFu, 0x000000FFu } },
   { GX_CTF_A8, 0, 0, 0, { 0xFFFFFFFFu, 0xAAAAAAFFu, 0x555555FFu, 0x000000FFu } },
   { GX_CTF_GB8, 0, 0, 1, { 0x000000FFu, 0x000000FFu, 0xFFFFFFFFu, 0xFFFFFFFFu } },
   { GX_CTF_YUVA8, 0, 0, 0, { 0x525AF0FFu, 0x903622FFu, 0x29F06EFFu, 0xEB8080FFu } },
   /* Depth. */
   { GX_TF_Z8, 0, 0, 0, { 0xE0E0E0FFu, 0x202020FFu, 0x202020FFu, 0xC0C0C0FFu } },
   { GX_CTF_Z8M, 0, 0, 0, { 0x202020FFu, 0xE0E0E0FFu, 0x404040FFu, 0xC0C0C0FFu } },
   { GX_TF_Z16, 0, 0, 1, { 0x202020FFu, 0xE0E0E0FFu, 0x404040FFu, 0xC0C0C0FFu } },
   { GX_CTF_Z16L, 0, 0, 1, { 0x404040FFu, 0x404040FFu, 0xE0E0E0FFu, 0xC0C0C0FFu } },
   { GX_TF_Z24X8, 0, 1, 0, { 0xE02040FFu, 0x20E040FFu, 0x2040E0FFu, 0xC0C0C0FFu } },
};

static void
vertex(f32 x, f32 y, f32 z, u32 color, f32 s, f32 t)
{
   GX_Position3f32(x, y, z);
   GX_Color1u32(color);
   GX_TexCoord2f32(s, t);
}

/* A rectangle at a depth from 0 (near) to 1. */
static void
rectangle(f32 x, f32 y, f32 width, f32 height, f32 depth, u32 color)
{
   GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
   vertex(x, y, -depth, color, 0.0f, 0.0f);
   vertex(x + width, y, -depth, color, 1.0f, 0.0f);
   vertex(x + width, y + height, -depth, color, 1.0f, 1.0f);
   vertex(x, y + height, -depth, color, 0.0f, 1.0f);
   GX_End();
}

static void
squares(f32 x, f32 y, const u32 colors[4], const u32 depths[4])
{
   const f32 half = SIZE / 2;
   for (u32 i = 0; i < 4; i++) {
      const f32 depth = depths ? ((f32) depths[i] + 0.5f) / 16777216.0f : 0.0f;
      rectangle(x + half * (f32) (i & 1), y + half * (f32) (i >> 1), half, half, depth,
                colors[i]);
   }
}

/* Draw with the vertex colours, or with a texture's colour or alpha. */
static void
use_colors(void)
{
   GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORDNULL, GX_TEXMAP_NULL, GX_COLOR0A0);
   GX_SetTevOp(GX_TEVSTAGE0, GX_PASSCLR);
}

static void
use_texture(bool alpha)
{
   GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLOR0A0);
   GX_SetTevOp(GX_TEVSTAGE0, GX_REPLACE);
   if (alpha) {
      GX_SetTevColorIn(GX_TEVSTAGE0, GX_CC_ZERO, GX_CC_ZERO, GX_CC_ZERO, GX_CC_TEXA);
   }
}

static void
make_copies(void)
{
   /* The squares at the left, and beside them black and white lines, one
    * pixel wide, that are grey at half the size. */
   squares(0.0f, 0.0f, k_colors, k_depths);
   rectangle(SIZE, 0.0f, SIZE, SIZE, 0.0f, 0xFFFFFFFFu);
   for (u32 x = 0; x < SIZE; x += 2) {
      rectangle(SIZE + x, 0.0f, 1.0f, SIZE, 0.0f, 0x000000FFu);
   }
   for (u32 i = 0; i < COPIES; i++) {
      const copy *c = &k_copies[i];
      const u16 size = c->half ? SIZE / 2 : SIZE;
      GX_SetTexCopySrc(c->stripes ? SIZE : 0, 0, SIZE, SIZE);
      GX_SetTexCopyDst(size, size, c->format, c->half ? GX_TRUE : GX_FALSE);
      GX_CopyTex(s_texels[i], GX_FALSE);
   }
   GX_PixModeSync();
   GX_InvalidateTexAll();
}

static void
show_copies(void)
{
   rectangle(0.0f, 0.0f, WIDTH, HEIGHT, 0.0f, 0x303030FFu);
   for (u32 i = 0; i < COPIES; i++) {
      const copy *c = &k_copies[i];
      const f32 x = 64.0f + 112.0f * (f32) (i % 5);
      const f32 y = 24.0f + 152.0f * (f32) (i / 5);
      const u16 size = c->half ? SIZE / 2 : SIZE;

      /* As it is sampled: the low bits name the format in memory. */
      static const u8 sampled[13] = {
         GX_TF_I4, GX_TF_I8, GX_TF_IA4, GX_TF_IA8, GX_TF_RGB565, GX_TF_RGB5A3, GX_TF_RGBA8,
         GX_TF_I8, GX_TF_I8, GX_TF_I8, GX_TF_I8, GX_TF_IA8, GX_TF_IA8,
      };
      GXTexObj texture;
      GX_InitTexObj(&texture, s_texels[i], size, size, sampled[c->format & 0xF], GX_CLAMP,
                    GX_CLAMP, GX_FALSE);
      GX_InitTexObjFilterMode(&texture, GX_NEAR, GX_NEAR);
      GX_LoadTexObj(&texture, GX_TEXMAP0);
      use_texture(c->alpha);
      rectangle(x, y, SIZE, SIZE, 0.0f, 0xFFFFFFFFu);
      use_colors();
      squares(x, y + SIZE, c->expect, NULL);
   }
}

int
main(void)
{
   Mtx view;
   Mtx44 projection;

   GX_Init(s_fifo, sizeof(s_fifo));
   GX_SetPixelFmt(GX_PF_RGBA6_Z24, GX_ZC_LINEAR);
   GX_SetDispCopySrc(0, 0, WIDTH, HEIGHT);
   GX_SetDispCopyDst(WIDTH, HEIGHT);
   GX_SetCopyFilter(GX_FALSE, NULL, GX_FALSE, NULL);
   GX_SetViewport(0.0f, 0.0f, WIDTH, HEIGHT, 0.0f, 1.0f);
   GX_SetScissor(0, 0, WIDTH, HEIGHT);
   GX_SetZMode(GX_ENABLE, GX_ALWAYS, GX_ENABLE);
   GX_SetBlendMode(GX_BM_NONE, GX_BL_ONE, GX_BL_ZERO, GX_LO_CLEAR);
   GX_SetColorUpdate(GX_TRUE);
   GX_SetAlphaUpdate(GX_TRUE);
   GX_SetCullMode(GX_CULL_NONE);

   guMtxIdentity(view);
   GX_LoadPosMtxImm(view, GX_PNMTX0);
   guOrtho(projection, 0.0f, HEIGHT, 0.0f, WIDTH, 0.0f, 1.0f);
   GX_LoadProjectionMtx(projection, GX_ORTHOGRAPHIC);

   GX_SetNumTexGens(1);
   GX_SetTexCoordGen(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY);
   GX_SetNumChans(1);
   GX_SetNumTevStages(1);
   use_colors();

   GX_ClearVtxDesc();
   GX_SetVtxDesc(GX_VA_POS, GX_DIRECT);
   GX_SetVtxDesc(GX_VA_CLR0, GX_DIRECT);
   GX_SetVtxDesc(GX_VA_TEX0, GX_DIRECT);
   GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
   GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);
   GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_TEX0, GX_TEX_ST, GX_F32, 0);

   make_copies();
   show_copies();
   GX_CopyDisp(s_xfb, GX_TRUE);
   GX_DrawDone();

   /* The host and Wii U runners end the run at an sc with the exit marker
    * in r0 (WII_SC_EXIT_MARKER, "TUCX"); any other sc is a system call. */
   __asm__ volatile("lis 0, 0x5455\n\tori 0, 0, 0x4358\n\tsc" : : : "r0", "memory");
   for (;;) {
   }
   return 0;
}
