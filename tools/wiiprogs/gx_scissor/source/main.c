/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * gx_scissor - the scissor box, its offset, and line and point sizes.
 *
 * Every shape has a grey frame around where it belongs, drawn from plain
 * rectangles and without a scissor box, so a wrong size or place shows at
 * once. README.md describes the picture.
 */

#include <gccore.h>

#define WIDTH 640
#define HEIGHT 480

#define RED 0xE04040FFu
#define GREEN 0x40C040FFu
#define BLUE 0x4060E0FFu
#define YELLOW 0xE0D040FFu
#define GREY 0x909090FFu

static u8 s_fifo[256 * 1024] __attribute__((aligned(32)));
/* Where the picture is copied; a frame ends there. Nothing scans it out. */
static u8 s_xfb[WIDTH * 528 * 2] __attribute__((aligned(32)));

static void
vertex(f32 x, f32 y, u32 color)
{
   GX_Position3f32(x, y, 0.0f);
   GX_Color1u32(color);
}

static void
rectangle(f32 x, f32 y, f32 width, f32 height, u32 color)
{
   GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
   vertex(x, y, color);
   vertex(x + width, y, color);
   vertex(x + width, y + height, color);
   vertex(x, y + height, color);
   GX_End();
}

/* A frame two pixels thick, just outside a rectangle. */
static void
frame(f32 x, f32 y, f32 width, f32 height)
{
   rectangle(x - 2.0f, y - 2.0f, width + 4.0f, 2.0f, GREY);
   rectangle(x - 2.0f, y + height, width + 4.0f, 2.0f, GREY);
   rectangle(x - 2.0f, y, 2.0f, height, GREY);
   rectangle(x + width, y, 2.0f, height, GREY);
}

static void
whole_screen(void)
{
   GX_SetScissor(0, 0, WIDTH, HEIGHT);
   GX_SetScissorBoxOffset(0, 0);
}

/* Four squares cut in four ways. */
static void
draw_scissors(void)
{
   /* 1: a box in the middle of a larger square. */
   frame(60.0f, 60.0f, 80.0f, 80.0f);
   GX_SetScissor(60, 60, 80, 80);
   rectangle(30.0f, 30.0f, 140.0f, 140.0f, RED);
   whole_screen();

   /* 2: four boxes that touch, one colour each: no gaps, nothing twice. */
   static const u32 colors[4] = { RED, GREEN, BLUE, YELLOW };
   frame(205.0f, 55.0f, 90.0f, 90.0f);
   for (u32 i = 0; i < 4; i++) {
      GX_SetScissor(205 + (i & 1) * 45, 55 + (i >> 1) * 45, 45, 45);
      rectangle(180.0f, 30.0f, 140.0f, 140.0f, colors[i]);
   }
   whole_screen();

   /* 3: the offset moves the square and its box 40 left and 20 up. */
   frame(360.0f, 60.0f, 80.0f, 80.0f);
   GX_SetScissor(400, 80, 80, 80);
   GX_SetScissorBoxOffset(40, 20);
   rectangle(400.0f, 80.0f, 80.0f, 80.0f, GREEN);
   rectangle(480.0f, 80.0f, 40.0f, 80.0f, RED); /* outside the box */
   whole_screen();

   /* 4: a box elsewhere, so nothing. */
   frame(520.0f, 60.0f, 80.0f, 80.0f);
   GX_SetScissor(0, 440, 20, 20);
   rectangle(520.0f, 60.0f, 80.0f, 80.0f, RED);
   whole_screen();
}

/* Lines and points of 1, 4, 10, 20 and 42 pixels (sixths in the register). */
static void
draw_sizes(void)
{
   static const u8 pixels[5] = { 1, 4, 10, 20, 42 };
   for (u32 i = 0; i < 5; i++) {
      const f32 size = pixels[i];
      const f32 x = 80.0f + 120.0f * (f32) i;

      frame(x - size * 0.5f, 190.0f, size, 80.0f);
      GX_SetLineWidth(pixels[i] * 6, GX_TO_ZERO);
      GX_Begin(GX_LINES, GX_VTXFMT0, 2);
      vertex(x, 190.0f, BLUE);
      vertex(x, 270.0f, BLUE);
      GX_End();

      frame(x - 40.0f, 310.0f - size * 0.5f, 80.0f, size);
      GX_Begin(GX_LINESTRIP, GX_VTXFMT0, 3);
      vertex(x - 40.0f, 310.0f, YELLOW);
      vertex(x, 310.0f, YELLOW);
      vertex(x + 40.0f, 310.0f, YELLOW);
      GX_End();

      frame(x - size * 0.5f, 390.0f - size * 0.5f, size, size);
      GX_SetPointSize(pixels[i] * 6, GX_TO_ZERO);
      GX_Begin(GX_POINTS, GX_VTXFMT0, 1);
      vertex(x, 390.0f, GREEN);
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
   GX_SetZMode(GX_DISABLE, GX_ALWAYS, GX_DISABLE);
   GX_SetBlendMode(GX_BM_NONE, GX_BL_ONE, GX_BL_ZERO, GX_LO_CLEAR);
   GX_SetCullMode(GX_CULL_NONE);
   whole_screen();

   guMtxIdentity(view);
   GX_LoadPosMtxImm(view, GX_PNMTX0);
   guOrtho(projection, 0.0f, HEIGHT, 0.0f, WIDTH, 0.0f, 1.0f);
   GX_LoadProjectionMtx(projection, GX_ORTHOGRAPHIC);

   GX_SetNumTexGens(0);
   GX_SetNumChans(1);
   GX_SetNumTevStages(1);
   GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORDNULL, GX_TEXMAP_NULL, GX_COLOR0A0);
   GX_SetTevOp(GX_TEVSTAGE0, GX_PASSCLR);

   GX_ClearVtxDesc();
   GX_SetVtxDesc(GX_VA_POS, GX_DIRECT);
   GX_SetVtxDesc(GX_VA_CLR0, GX_DIRECT);
   GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
   GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);

   draw_scissors();
   draw_sizes();
   GX_CopyDisp(s_xfb, GX_TRUE);
   GX_DrawDone();

   /* The host and Wii U runners end the run at an sc with the exit marker
    * in r0 (WII_SC_EXIT_MARKER, "TUCX"); any other sc is a system call. */
   __asm__ volatile("lis 0, 0x5455\n\tori 0, 0, 0x4358\n\tsc" : : : "r0", "memory");
   for (;;) {
   }
   return 0;
}
