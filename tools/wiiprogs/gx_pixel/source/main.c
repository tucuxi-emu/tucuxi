/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * gx_pixel - what happens to a pixel after its colour is known: logic
 * operations, fog, depth from a texture, a fixed alpha, and a framebuffer
 * without alpha.
 *
 * Each effect is shown right above the same picture drawn from plain
 * colours, so a wrong one shows at once. README.md describes the picture.
 */

#include <gccore.h>
#include <math.h>

#define WIDTH 640
#define HEIGHT 480
#define CELL_WIDTH 56
#define CELL_HEIGHT 36
#define FOG_BANDS 4
#define OPAQUE_CELLS 3 /* made in a framebuffer without alpha */
#define OPAQUE_SIZE 32

static u8 s_fifo[256 * 1024] __attribute__((aligned(32)));
/* Where the picture is copied; a frame ends there. Nothing scans it out. */
static u8 s_xfb[WIDTH * 528 * 2] __attribute__((aligned(32)));
static u8 s_opaque[OPAQUE_CELLS][OPAQUE_SIZE * OPAQUE_SIZE * 4] __attribute__((aligned(32)));
/* Depths of the left and the right half, as 24 and as 8 bits. */
static u8 s_depth24[64] __attribute__((aligned(32)));
static u8 s_depth8[32] __attribute__((aligned(32)));

static Mtx44 s_flat;   /* pixels, and depths from 0 to 1 */
static Mtx44 s_solid;  /* a perspective */

#define NEAR 1.0f
#define FAR 11.0f

static const GXColor k_fog = { 0x20, 0x40, 0xC0, 0xFF };
#define ORANGE 0xFFA040FFu

static f32
cell_x(u32 column)
{
   return 40.0f + 72.0f * (f32) column;
}

static f32
cell_y(u32 row)
{
   return 24.0f + 88.0f * (f32) row;
}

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

/* The effect's place in a cell, and the reference below it. */
static void
effect(u32 column, u32 row, f32 depth, u32 color)
{
   rectangle(cell_x(column), cell_y(row), CELL_WIDTH, CELL_HEIGHT, depth, color);
}

static void
halves(u32 column, u32 row, f32 depth, u32 left, u32 right)
{
   rectangle(cell_x(column), cell_y(row), CELL_WIDTH / 2, CELL_HEIGHT, depth, left);
   rectangle(cell_x(column) + CELL_WIDTH / 2, cell_y(row), CELL_WIDTH / 2, CELL_HEIGHT, depth,
             right);
}

static void
reference(u32 column, u32 row, u32 left, u32 right)
{
   const f32 y = cell_y(row) + CELL_HEIGHT;
   rectangle(cell_x(column), y, CELL_WIDTH / 2, CELL_HEIGHT, 0.0f, left);
   rectangle(cell_x(column) + CELL_WIDTH / 2, y, CELL_WIDTH / 2, CELL_HEIGHT, 0.0f, right);
}

/* Back to plain colours that replace what is there. */
static void
plain(void)
{
   const GXColor none = { 0, 0, 0, 0 };
   GX_SetBlendMode(GX_BM_NONE, GX_BL_ONE, GX_BL_ZERO, GX_LO_COPY);
   GX_SetDstAlpha(GX_FALSE, 0);
   GX_SetAlphaUpdate(GX_TRUE);
   GX_SetZMode(GX_TRUE, GX_ALWAYS, GX_TRUE);
   GX_SetZCompLoc(GX_TRUE);
   GX_SetZTexture(GX_ZT_DISABLE, GX_TF_Z8, 0);
   GX_SetFog(GX_FOG_NONE, 0.0f, 1.0f, 0.0f, 1.0f, none);
   GX_SetFogRangeAdj(GX_FALSE, 0, NULL);
   GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORDNULL, GX_TEXMAP_NULL, GX_COLOR0A0);
   GX_SetTevOp(GX_TEVSTAGE0, GX_PASSCLR);
}

/* ---- Logic operations ---- */

/* The source has all its bits, none, or every other one, and so have the two
 * destinations: each operation meets every pair of bits. All are exact in the
 * framebuffer's 6 bits. */
#define LOGIC_SOURCE 0x5500FFFFu
#define LOGIC_LEFT 0xAAAAAAFFu
#define LOGIC_RIGHT 0x555555FFu

static u32
logic(u32 op, u32 s, u32 d)
{
   u32 out = 0;
   switch (op) {
   case GX_LO_CLEAR: out = 0; break;
   case GX_LO_AND: out = s & d; break;
   case GX_LO_REVAND: out = s & ~d; break;
   case GX_LO_COPY: out = s; break;
   case GX_LO_INVAND: out = ~s & d; break;
   case GX_LO_NOOP: out = d; break;
   case GX_LO_XOR: out = s ^ d; break;
   case GX_LO_OR: out = s | d; break;
   case GX_LO_NOR: out = ~(s | d); break;
   case GX_LO_EQUIV: out = ~(s ^ d); break;
   case GX_LO_INV: out = ~d; break;
   case GX_LO_REVOR: out = s | ~d; break;
   case GX_LO_INVCOPY: out = ~s; break;
   case GX_LO_INVOR: out = ~s | d; break;
   case GX_LO_NAND: out = ~(s & d); break;
   default: out = ~0u; break;
   }
   return out | 0xFFu;
}

static void
draw_logic(void)
{
   for (u32 op = 0; op < 16; op++) {
      const u32 column = op % 8, row = op / 8;
      halves(column, row, 0.0f, LOGIC_LEFT, LOGIC_RIGHT);
      GX_SetBlendMode(GX_BM_LOGIC, GX_BL_ONE, GX_BL_ZERO, (u8) op);
      effect(column, row, 0.0f, LOGIC_SOURCE);
      plain();
      reference(column, row, logic(op, LOGIC_SOURCE, LOGIC_LEFT),
                logic(op, LOGIC_SOURCE, LOGIC_RIGHT));
   }
}

/* ---- Fog ---- */

/* Orange with an amount of fog. */
static u32
fogged(u32 kind, f32 amount)
{
   f32 f = amount < 0.0f ? 0.0f : amount > 1.0f ? 1.0f : amount;
   switch (kind & 7u) {
   case GX_FOG_PERSP_EXP: f = 1.0f - powf(2.0f, -8.0f * f); break;
   case GX_FOG_PERSP_EXP2: f = 1.0f - powf(2.0f, -8.0f * f * f); break;
   case GX_FOG_PERSP_REVEXP: f = powf(2.0f, -8.0f * (1.0f - f)); break;
   case GX_FOG_PERSP_REVEXP2: f = powf(2.0f, -8.0f * (1.0f - f) * (1.0f - f)); break;
   default: break;
   }
   const u32 mixed = (u32) (f * 256.0f + 0.5f);
   const u32 r = (((ORANGE >> 24) & 0xFF) * (256 - mixed) + k_fog.r * mixed) >> 8;
   const u32 g = (((ORANGE >> 16) & 0xFF) * (256 - mixed) + k_fog.g * mixed) >> 8;
   const u32 b = (((ORANGE >> 8) & 0xFF) * (256 - mixed) + k_fog.b * mixed) >> 8;
   return r << 24 | g << 16 | b << 8 | 0xFFu;
}

/* A quad in the perspective that covers a part of the screen, with its left
 * and its right side at distances of their own. */
static void
solid_quad(f32 x, f32 y, f32 width, f32 height, f32 left, f32 right)
{
   const f32 unit = 2.0f / HEIGHT; /* of a pixel at distance 1 */
   const f32 x0 = (x - WIDTH / 2) * unit, x1 = (x + width - WIDTH / 2) * unit;
   const f32 y0 = (HEIGHT / 2 - y) * unit, y1 = (HEIGHT / 2 - y - height) * unit;
   GX_LoadProjectionMtx(s_solid, GX_PERSPECTIVE);
   GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
   vertex(x0 * left, y0 * left, -left, ORANGE, 0.0f, 0.0f);
   vertex(x1 * right, y0 * right, -right, ORANGE, 1.0f, 0.0f);
   vertex(x1 * right, y1 * right, -right, ORANGE, 1.0f, 1.0f);
   vertex(x0 * left, y1 * left, -left, ORANGE, 0.0f, 1.0f);
   GX_End();
   GX_LoadProjectionMtx(s_flat, GX_ORTHOGRAPHIC);
}

static void
draw_fog(void)
{
   enum { ROW = 2 };
   static const u8 kinds[6] = {
      GX_FOG_PERSP_LIN,    GX_FOG_PERSP_EXP, GX_FOG_PERSP_EXP2,
      GX_FOG_PERSP_REVEXP, GX_FOG_PERSP_REVEXP2, GX_FOG_ORTHO_LIN,
   };
   const f32 band = (f32) CELL_WIDTH / FOG_BANDS;
   const f32 y = cell_y(ROW);
   for (u32 i = 0; i < 6; i++) {
      const bool flat = kinds[i] == GX_FOG_ORTHO_LIN;
      if (flat) {
         GX_SetFog(kinds[i], 0.0f, 1.0f, 0.0f, 1.0f, k_fog);
      } else {
         GX_SetFog(kinds[i], 2.0f, 10.0f, NEAR, FAR, k_fog);
      }
      for (u32 b = 0; b < FOG_BANDS; b++) {
         const f32 amount = 0.125f + 0.25f * (f32) b;
         const f32 x = cell_x(i) + band * (f32) b;
         if (flat) {
            rectangle(x, y, band, CELL_HEIGHT, amount, ORANGE);
         } else {
            solid_quad(x, y, band, CELL_HEIGHT, 2.0f + 8.0f * amount, 2.0f + 8.0f * amount);
         }
      }
      plain();
      for (u32 b = 0; b < FOG_BANDS; b++) {
         rectangle(cell_x(i) + band * (f32) b, y + CELL_HEIGHT, band, CELL_HEIGHT, 0.0f,
                   fogged(kinds[i], 0.125f + 0.25f * (f32) b));
      }
   }

   /* A wall that goes away from the viewer: one shape, all depths. */
   GX_SetFog(GX_FOG_PERSP_LIN, 2.0f, 10.0f, NEAR, FAR, k_fog);
   solid_quad(cell_x(6), y, CELL_WIDTH, CELL_HEIGHT, 2.0f, 10.0f);
   plain();
   for (u32 i = 0; i < CELL_WIDTH; i++) {
      /* 1 / distance is even over the screen. */
      const f32 t = ((f32) i + 0.5f) / CELL_WIDTH;
      const f32 distance = 1.0f / (0.5f + (0.1f - 0.5f) * t);
      rectangle(cell_x(6) + (f32) i, y + CELL_HEIGHT, 1.0f, CELL_HEIGHT, 0.0f,
                fogged(GX_FOG_PERSP_LIN, (distance - 2.0f) / 8.0f));
   }

   /* More fog to the sides: a quarter more for every 32 pixels from the
    * cell's left side. */
   GXFogAdjTbl table;
   for (u32 i = 0; i < 10; i++) {
      table.r[i] = (u16) (256 + 64 * (i + 1));
   }
   GX_SetFog(GX_FOG_ORTHO_LIN, 0.0f, 1.0f, 0.0f, 1.0f, k_fog);
   GX_SetFogRangeAdj(GX_TRUE, (u16) cell_x(7), &table);
   effect(7, ROW, 0.5f, ORANGE);
   plain();
   for (u32 i = 0; i < CELL_WIDTH; i++) {
      const f32 factor = 1.0f + 0.25f * ((f32) i + 0.5f) / 32.0f;
      rectangle(cell_x(7) + (f32) i, y + CELL_HEIGHT, 1.0f, CELL_HEIGHT, 0.0f,
                fogged(GX_FOG_ORTHO_LIN, 0.5f * factor));
   }
}

/* ---- Depth from a texture ---- */

#define RED 0xFF0000FFu
#define GREEN 0x00FF00FFu
#define BLUE 0x0000FFFFu

static void
make_depths(void)
{
   for (u32 i = 0; i < 16; i++) {
      const bool right = (i & 3) >= 2;
      /* RGBA8: alpha and red in the first half, green and blue after it. */
      s_depth24[i * 2] = 0;
      s_depth24[i * 2 + 1] = right ? 0xC0 : 0x40;
      s_depth24[32 + i * 2] = 0;
      s_depth24[32 + i * 2 + 1] = 0;
   }
   for (u32 i = 0; i < 32; i++) {
      s_depth8[i] = (i & 7) >= 4 ? 0x80 : 0x00;
   }
   DCFlushRange(s_depth24, sizeof(s_depth24));
   DCFlushRange(s_depth8, sizeof(s_depth8));
}

/* The texture gives depth, not colour. */
static void
use_depths(u8 op, u32 format, u32 bias, u8 before_texture)
{
   GXTexObj texture;
   if (format == GX_TF_Z8) {
      GX_InitTexObj(&texture, s_depth8, 8, 4, GX_TF_I8, GX_CLAMP, GX_CLAMP, GX_FALSE);
   } else {
      GX_InitTexObj(&texture, s_depth24, 4, 4, GX_TF_RGBA8, GX_CLAMP, GX_CLAMP, GX_FALSE);
   }
   GX_InitTexObjFilterMode(&texture, GX_NEAR, GX_NEAR);
   GX_LoadTexObj(&texture, GX_TEXMAP0);
   GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLOR0A0);
   GX_SetTevOp(GX_TEVSTAGE0, GX_PASSCLR);
   GX_SetZTexture(op, (u8) format, bias);
   GX_SetZCompLoc(before_texture);
   GX_SetZMode(GX_TRUE, GX_LEQUAL, GX_TRUE);
}

static void
draw_depth(void)
{
   enum { ROW = 3 };
   /* Blue in the middle; red where the texture's depth is nearer. */
   for (u32 i = 0; i < 4; i++) {
      effect(i, ROW, 0.5f, BLUE);
   }
   use_depths(GX_ZT_REPLACE, GX_TF_Z24X8, 0, GX_FALSE);
   effect(0, ROW, 0.9f, RED);
   use_depths(GX_ZT_REPLACE, GX_TF_Z8, 0x7FFFC0, GX_FALSE);
   effect(1, ROW, 0.9f, RED);
   use_depths(GX_ZT_ADD, GX_TF_Z24X8, 0, GX_FALSE);
   effect(2, ROW, 0.125f, RED);
   /* Tested before the texture is read: its depths do nothing. */
   use_depths(GX_ZT_REPLACE, GX_TF_Z24X8, 0, GX_TRUE);
   effect(3, ROW, 0.25f, RED);
   plain();
   reference(0, ROW, RED, BLUE);
   reference(1, ROW, RED, BLUE);
   reference(2, ROW, RED, BLUE);
   reference(3, ROW, RED, RED);

   /* The texture's depth stays in the framebuffer: green comes after it. */
   use_depths(GX_ZT_REPLACE, GX_TF_Z24X8, 0, GX_FALSE);
   GX_SetZMode(GX_TRUE, GX_ALWAYS, GX_TRUE);
   effect(4, ROW, 0.9f, RED);
   plain();
   GX_SetZMode(GX_TRUE, GX_LEQUAL, GX_TRUE);
   effect(4, ROW, 0.5f, GREEN);
   plain();
   reference(4, ROW, RED, GREEN);

   /* Fog from the texture's depth, which is not tested here. */
   use_depths(GX_ZT_REPLACE, GX_TF_Z24X8, 0, GX_TRUE);
   GX_SetZMode(GX_TRUE, GX_ALWAYS, GX_TRUE);
   GX_SetFog(GX_FOG_ORTHO_LIN, 0.0f, 1.0f, 0.0f, 1.0f, k_fog);
   effect(5, ROW, 0.0f, ORANGE);
   plain();
   reference(5, ROW, fogged(GX_FOG_ORTHO_LIN, 0.25f), fogged(GX_FOG_ORTHO_LIN, 0.75f));
}

/* ---- Alpha ---- */

/* Show the alpha that is in the framebuffer as grey. */
static void
show_alpha(u32 column, u32 row)
{
   GX_SetAlphaUpdate(GX_FALSE);
   GX_SetBlendMode(GX_BM_BLEND, GX_BL_DSTALPHA, GX_BL_ZERO, GX_LO_COPY);
   effect(column, row, 0.0f, 0xFFFFFFFFu);
   plain();
}

static void
draw_alpha(void)
{
   enum { ROW = 4 };
   /* Stored instead of the pixel's own, which is opaque. */
   GX_SetDstAlpha(GX_TRUE, 0x55);
   effect(0, ROW, 0.0f, 0xFF0000FFu);
   plain();
   show_alpha(0, ROW);
   reference(0, ROW, 0x555555FFu, 0x555555FFu);

   /* Blended with the pixel's alpha: the colour, then what is stored. */
   for (u32 i = 1; i < 3; i++) {
      halves(i, ROW, 0.0f, 0x000000FFu, 0x0000FFFFu);
      GX_SetDstAlpha(GX_TRUE, 0x55);
      GX_SetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA, GX_LO_COPY);
      effect(i, ROW, 0.0f, 0xFF0000AAu);
      plain();
   }
   reference(1, ROW, 0xAA0000FFu, 0xAA0055FFu);
   show_alpha(2, ROW);
   reference(2, ROW, 0x555555FFu, 0x555555FFu);

   /* Blended with the pixel's alpha and with the one that is there. */
   for (u32 i = 3; i < 5; i++) {
      halves(i, ROW, 0.0f, 0x00FF0055u, 0x00FF00FFu);
      GX_SetDstAlpha(GX_TRUE, 0xAA);
      GX_SetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_DSTALPHA, GX_LO_COPY);
      effect(i, ROW, 0.0f, 0xFF000055u);
      plain();
   }
   reference(3, ROW, 0x555500FFu, 0x55FF00FFu);
   show_alpha(4, ROW);
   reference(4, ROW, 0xAAAAAAFFu, 0xAAAAAAFFu);
}

/* Drawn first, in a framebuffer without alpha, and kept as textures: the
 * format cannot change over a picture. */
static void
make_opaque(void)
{
   GX_SetPixelFmt(GX_PF_RGB8_Z24, GX_ZC_LINEAR);
   for (u32 i = 0; i < OPAQUE_CELLS; i++) {
      const f32 x = (f32) (OPAQUE_SIZE * i);
      rectangle(x, 0.0f, OPAQUE_SIZE, OPAQUE_SIZE, 0.0f, 0x0000FF00u);
      if (i == 0) {
         /* The alpha there counts as 1: all of the source ... */
         GX_SetBlendMode(GX_BM_BLEND, GX_BL_DSTALPHA, GX_BL_ZERO, GX_LO_COPY);
      } else {
         /* ... or none of it. */
         GX_SetBlendMode(GX_BM_BLEND, GX_BL_INVDSTALPHA, GX_BL_ONE, GX_LO_COPY);
      }
      if (i < 2) {
         rectangle(x, 0.0f, OPAQUE_SIZE, OPAQUE_SIZE, 0.0f, 0xFF800000u);
      }
      plain();
      GX_SetTexCopySrc((u16) x, 0, OPAQUE_SIZE, OPAQUE_SIZE);
      GX_SetTexCopyDst(OPAQUE_SIZE, OPAQUE_SIZE, i == 2 ? GX_CTF_A8 : GX_TF_RGBA8, GX_FALSE);
      GX_CopyTex(s_opaque[i], GX_FALSE);
   }
   GX_PixModeSync();
   GX_InvalidateTexAll();
   GX_SetPixelFmt(GX_PF_RGBA6_Z24, GX_ZC_LINEAR);
}

static void
show_opaque(void)
{
   enum { ROW = 4, FIRST = 5 };
   static const u32 expect[OPAQUE_CELLS] = { 0xFF8000FFu, 0x0000FFFFu, 0xFFFFFFFFu };
   for (u32 i = 0; i < OPAQUE_CELLS; i++) {
      GXTexObj texture;
      GX_InitTexObj(&texture, s_opaque[i], OPAQUE_SIZE, OPAQUE_SIZE,
                    i == 2 ? GX_TF_I8 : GX_TF_RGBA8, GX_CLAMP, GX_CLAMP, GX_FALSE);
      GX_InitTexObjFilterMode(&texture, GX_NEAR, GX_NEAR);
      GX_LoadTexObj(&texture, GX_TEXMAP0);
      GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLOR0A0);
      GX_SetTevOp(GX_TEVSTAGE0, GX_REPLACE);
      effect(FIRST + i, ROW, 0.0f, 0xFFFFFFFFu);
      plain();
      reference(FIRST + i, ROW, expect[i], expect[i]);
   }
}

int
main(void)
{
   Mtx view;

   GX_Init(s_fifo, sizeof(s_fifo));
   GX_SetDispCopySrc(0, 0, WIDTH, HEIGHT);
   GX_SetDispCopyDst(WIDTH, HEIGHT);
   GX_SetCopyFilter(GX_FALSE, NULL, GX_FALSE, NULL);
   GX_SetDither(GX_FALSE);
   GX_SetViewport(0.0f, 0.0f, WIDTH, HEIGHT, 0.0f, 1.0f);
   GX_SetScissor(0, 0, WIDTH, HEIGHT);
   GX_SetColorUpdate(GX_TRUE);
   GX_SetCullMode(GX_CULL_NONE);

   guMtxIdentity(view);
   GX_LoadPosMtxImm(view, GX_PNMTX0);
   guOrtho(s_flat, 0.0f, HEIGHT, 0.0f, WIDTH, 0.0f, 1.0f);
   guPerspective(s_solid, 90.0f, (f32) WIDTH / HEIGHT, NEAR, FAR);
   GX_LoadProjectionMtx(s_flat, GX_ORTHOGRAPHIC);

   GX_SetNumTexGens(1);
   GX_SetTexCoordGen(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY);
   GX_SetNumChans(1);
   GX_SetNumTevStages(1);

   GX_ClearVtxDesc();
   GX_SetVtxDesc(GX_VA_POS, GX_DIRECT);
   GX_SetVtxDesc(GX_VA_CLR0, GX_DIRECT);
   GX_SetVtxDesc(GX_VA_TEX0, GX_DIRECT);
   GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
   GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);
   GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_TEX0, GX_TEX_ST, GX_F32, 0);

   make_depths();
   plain();
   make_opaque();
   rectangle(0.0f, 0.0f, WIDTH, HEIGHT, 1.0f, 0x303030FFu);
   draw_logic();
   draw_fog();
   draw_depth();
   draw_alpha();
   show_opaque();
   GX_CopyDisp(s_xfb, GX_TRUE);
   GX_DrawDone();

   /* The host and Wii U runners end the run at an sc with the exit marker
    * in r0 (WII_SC_EXIT_MARKER, "TUCX"); any other sc is a system call. */
   __asm__ volatile("lis 0, 0x5455\n\tori 0, 0, 0x4358\n\tsc" : : : "r0", "memory");
   for (;;) {
   }
   return 0;
}
