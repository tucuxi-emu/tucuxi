/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * libogc GX lighting fixture: eight shapes, one per thing XF's colour
 * channels can do. The README has the expected picture.
 *
 *    register colour | vertex colours  | one white light | red and blue lights
 *    spotlight       | distance falloff | highlight      | alpha apart
 *
 * Like gx_cull it does no VIDEO setup, and only the front half of each ball
 * is drawn, so it needs neither depth nor culling.
 */

#include <math.h>

#include <gccore.h>

#define RINGS 8
#define SEGMENTS 24
#define CELLS 16
#define RADIUS 0.9f
#define DEPTH (-5.0f)

static u8 s_fifo[256 * 1024] __attribute__((aligned(32)));
/* Where the picture is copied; a frame ends there. Nothing scans it out. */
static u8 s_xfb[640 * 528 * 2] __attribute__((aligned(32)));

static const GXColor s_white = { 255, 255, 255, 255 };
static const GXColor s_black = { 0, 0, 0, 255 };

/* Place the next shape: columns 0-3 from the left, rows 0-1 from the top. */
static void
place(int column, int row)
{
   Mtx model;
   guMtxTrans(model, (f32) column * 2.0f - 3.0f, row ? -1.5f : 1.5f, DEPTH);
   GX_LoadPosMtxImm(model, GX_PNMTX0);
   GX_LoadNrmMtxImm(model, GX_PNMTX0);
}

/* A point of the front half of a ball, `ring` from the middle outwards. */
static void
ball_vertex(int ring, int segment)
{
   const f32 out = (f32) ring / RINGS * (f32) M_PI * 0.5f;
   const f32 around = (f32) segment / SEGMENTS * (f32) M_PI * 2.0f;
   const f32 x = sinf(out) * cosf(around);
   const f32 y = sinf(out) * sinf(around);
   GX_Position3f32(x * RADIUS, y * RADIUS, cosf(out) * RADIUS);
   GX_Normal3f32(x, y, cosf(out));
   /* Red on the left, green on the right. */
   GX_Color4u8((u8) (127.5f - 127.0f * x), (u8) (127.5f + 127.0f * x), 0, 255);
}

static void
draw_ball(void)
{
   for (int ring = 0; ring < RINGS; ring++) {
      GX_Begin(GX_TRIANGLESTRIP, GX_VTXFMT0, (SEGMENTS + 1) * 2);
      for (int segment = 0; segment <= SEGMENTS; segment++) {
         ball_vertex(ring, segment);
         ball_vertex(ring + 1, segment);
      }
      GX_End();
   }
}

/* A flat square facing the viewer, in small cells because XF lights corners
 * only. Its vertex alpha rises from the left to the right. */
static void
draw_plate(void)
{
   for (int y = 0; y < CELLS; y++) {
      GX_Begin(GX_TRIANGLESTRIP, GX_VTXFMT0, (CELLS + 1) * 2);
      for (int x = 0; x <= CELLS; x++) {
         for (int below = 0; below < 2; below++) {
            GX_Position3f32(((f32) x / CELLS * 2.0f - 1.0f) * RADIUS,
                            (1.0f - (f32) (y + below) / CELLS * 2.0f) * RADIUS, 0.0f);
            GX_Normal3f32(0.0f, 0.0f, 1.0f);
            GX_Color4u8(255, 255, 255, (u8) (x * 255 / CELLS));
         }
      }
      GX_End();
   }
}

/* A light so far away that it shines on everything from one direction. */
static void
far_light(u8 id, f32 x, f32 y, f32 z, GXColor color)
{
   GXLightObj light;
   GX_InitLightPos(&light, x * 10000.0f, y * 10000.0f, z * 10000.0f);
   GX_InitLightColor(&light, color);
   GX_InitLightAttn(&light, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f);
   GX_LoadLightObj(&light, id);
}

static void
material(s32 channel, u8 r, u8 g, u8 b)
{
   const GXColor color = { r, g, b, 255 };
   GX_SetChanMatColor(channel, color);
}

static void
draw_top_row(void)
{
   const GXColor dim = { 40, 40, 40, 255 };
   const GXColor red = { 255, 0, 0, 255 };
   const GXColor blue = { 0, 0, 255, 255 };

   /* 1: orange from the material register. */
   place(0, 0);
   material(GX_COLOR0A0, 255, 128, 0);
   GX_SetChanCtrl(GX_COLOR0A0, GX_DISABLE, GX_SRC_REG, GX_SRC_REG, GX_LIGHTNULL,
                  GX_DF_NONE, GX_AF_NONE);
   draw_ball();

   /* 2: the vertices' own colours. */
   place(1, 0);
   GX_SetChanCtrl(GX_COLOR0A0, GX_DISABLE, GX_SRC_REG, GX_SRC_VTX, GX_LIGHTNULL,
                  GX_DF_NONE, GX_AF_NONE);
   draw_ball();

   /* 3: a white light from the upper left, and a little ambient. */
   place(2, 0);
   material(GX_COLOR0A0, 255, 255, 255);
   GX_SetChanAmbColor(GX_COLOR0A0, dim);
   far_light(GX_LIGHT0, -1.0f, 1.0f, 1.0f, s_white);
   GX_SetChanCtrl(GX_COLOR0A0, GX_ENABLE, GX_SRC_REG, GX_SRC_REG, GX_LIGHT0, GX_DF_CLAMP,
                  GX_AF_NONE);
   draw_ball();

   /* 4: red from the left and blue from the right, in the first and the last
    * light. */
   place(3, 0);
   GX_SetChanAmbColor(GX_COLOR0A0, s_black);
   far_light(GX_LIGHT0, -1.0f, 0.0f, 0.5f, red);
   far_light(GX_LIGHT7, 1.0f, 0.0f, 0.5f, blue);
   GX_SetChanCtrl(GX_COLOR0A0, GX_ENABLE, GX_SRC_REG, GX_SRC_REG, GX_LIGHT0 | GX_LIGHT7,
                  GX_DF_CLAMP, GX_AF_NONE);
   draw_ball();
}

static void
draw_bottom_row(void)
{
   const GXColor yellow = { 255, 255, 0, 255 };
   const GXColor navy = { 0, 0, 160, 255 };
   GXLightObj light;

   /* 5: a yellow spotlight straight at the middle of a plate. */
   place(0, 1);
   GX_InitLightPos(&light, -3.0f, -1.5f, DEPTH + 2.0f);
   GX_InitLightDir(&light, 0.0f, 0.0f, -1.0f);
   GX_InitLightColor(&light, yellow);
   GX_InitLightSpot(&light, 20.0f, GX_SP_COS);
   GX_InitLightDistAttn(&light, 1.0f, 1.0f, GX_DA_OFF);
   GX_LoadLightObj(&light, GX_LIGHT0);
   GX_SetChanCtrl(GX_COLOR0A0, GX_ENABLE, GX_SRC_REG, GX_SRC_REG, GX_LIGHT0, GX_DF_CLAMP,
                  GX_AF_SPOT);
   draw_plate();

   /* 6: a lamp close to the left edge, weaker with distance only. */
   place(1, 1);
   GX_InitLightPos(&light, -1.0f - RADIUS, -1.5f, DEPTH + 0.3f);
   GX_InitLightDir(&light, 0.0f, 0.0f, -1.0f);
   GX_InitLightColor(&light, s_white);
   GX_InitLightAttn(&light, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 2.0f);
   GX_LoadLightObj(&light, GX_LIGHT0);
   GX_SetChanCtrl(GX_COLOR0A0, GX_ENABLE, GX_SRC_REG, GX_SRC_REG, GX_LIGHT0, GX_DF_NONE,
                  GX_AF_SPOT);
   draw_plate();

   /* 7: navy in channel 0, a white highlight in channel 1, added by the TEV. */
   place(2, 1);
   GX_SetChanMatColor(GX_COLOR0A0, navy);
   GX_SetChanCtrl(GX_COLOR0A0, GX_DISABLE, GX_SRC_REG, GX_SRC_REG, GX_LIGHTNULL,
                  GX_DF_NONE, GX_AF_NONE);
   GX_InitSpecularDir(&light, 0.5f, -0.5f, -0.70710678f);
   GX_InitLightColor(&light, s_white);
   GX_InitLightShininess(&light, 32.0f);
   GX_LoadLightObj(&light, GX_LIGHT1);
   GX_SetChanMatColor(GX_COLOR1A1, s_white);
   GX_SetChanAmbColor(GX_COLOR1A1, s_black);
   GX_SetChanCtrl(GX_COLOR1A1, GX_ENABLE, GX_SRC_REG, GX_SRC_REG, GX_LIGHT1, GX_DF_NONE,
                  GX_AF_SPEC);
   GX_SetNumChans(2);
   GX_SetNumTevStages(2);
   GX_SetTevOrder(GX_TEVSTAGE1, GX_TEXCOORDNULL, GX_TEXMAP_NULL, GX_COLOR1A1);
   GX_SetTevColorIn(GX_TEVSTAGE1, GX_CC_RASC, GX_CC_ZERO, GX_CC_ZERO, GX_CC_CPREV);
   GX_SetTevColorOp(GX_TEVSTAGE1, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE,
                    GX_TEVPREV);
   GX_SetTevAlphaIn(GX_TEVSTAGE1, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO, GX_CA_APREV);
   GX_SetTevAlphaOp(GX_TEVSTAGE1, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE,
                    GX_TEVPREV);
   draw_ball();
   GX_SetNumChans(1);
   GX_SetNumTevStages(1);

   /* 8: a white plate, then green over it with the vertices' alpha. */
   place(3, 1);
   material(GX_COLOR0A0, 255, 255, 255);
   draw_plate();
   material(GX_COLOR0A0, 0, 160, 0);
   GX_SetChanCtrl(GX_ALPHA0, GX_DISABLE, GX_SRC_REG, GX_SRC_VTX, GX_LIGHTNULL, GX_DF_NONE,
                  GX_AF_NONE);
   GX_SetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA, GX_LO_CLEAR);
   draw_plate();
}

int
main(void)
{
   Mtx44 projection;

   GX_Init(s_fifo, sizeof(s_fifo));
   GX_SetDispCopySrc(0, 0, 640, 528);
   GX_SetDispCopyDst(640, 528);
   GX_SetViewport(0.0f, 0.0f, 640.0f, 528.0f, 0.0f, 1.0f);
   GX_SetScissor(0, 0, 640, 528);
   GX_SetZMode(GX_DISABLE, GX_ALWAYS, GX_DISABLE);
   GX_SetBlendMode(GX_BM_NONE, GX_BL_ONE, GX_BL_ZERO, GX_LO_CLEAR);
   GX_SetCullMode(GX_CULL_NONE);
   guOrtho(projection, 3.3f, -3.3f, -4.0f, 4.0f, 1.0f, 20.0f);
   GX_LoadProjectionMtx(projection, GX_ORTHOGRAPHIC);

   GX_SetNumTexGens(0);
   GX_SetNumChans(1);
   GX_SetNumTevStages(1);
   GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORDNULL, GX_TEXMAP_NULL, GX_COLOR0A0);
   GX_SetTevOp(GX_TEVSTAGE0, GX_PASSCLR);

   GX_ClearVtxDesc();
   GX_SetVtxDesc(GX_VA_POS, GX_DIRECT);
   GX_SetVtxDesc(GX_VA_NRM, GX_DIRECT);
   GX_SetVtxDesc(GX_VA_CLR0, GX_DIRECT);
   GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
   GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_NRM, GX_NRM_XYZ, GX_F32, 0);
   GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);

   draw_top_row();
   draw_bottom_row();
   GX_CopyDisp(s_xfb, GX_TRUE);
   GX_DrawDone();

   /* The host and Wii U runners end the run at an sc with the exit marker
    * in r0 (WII_SC_EXIT_MARKER, "TUCX"); any other sc is a system call. */
   __asm__ volatile("lis 0, 0x5455\n\tori 0, 0, 0x4358\n\tsc" : : : "r0", "memory");
   for (;;) {
   }
   return 0;
}
