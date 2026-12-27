/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <string.h>

#include "gx/bp_state.h"
#include "gx/texture.h"

/* Register values are what libogc's GX_* calls write (gx.c), worked out by
 * hand from its shifts; field meanings follow Dolphin BPMemory.h. */

GX_TEST(bp_gen_mode_counts_units)
{
   gx_bp_state bp;
   gx_gen_mode mode;

   gx_bp_reset(&bp);
   GX_CHECK(gx_bp_gen_mode(&bp, &mode));
   GX_CHECK(mode.tev_stages == 1u); /* the field holds stages minus one */
   /* 2 texgens, 1 channel, 3 TEV stages, back-face culling, 1 indirect. */
   gx_bp_load(&bp, GX_BP_GEN_MODE, 0x00000012u | (2u << 10) | (2u << 14) | (1u << 16));
   GX_CHECK(gx_bp_gen_mode(&bp, &mode));
   GX_CHECK(mode.texgens == 2u);
   GX_CHECK(mode.color_channels == 1u);
   GX_CHECK(mode.tev_stages == 3u);
   GX_CHECK(mode.cull_mode == 2u);
   GX_CHECK(mode.indirect_stages == 1u);
}

GX_TEST(bp_tev_stage_decodes_gx_replace)
{
   gx_bp_state bp;
   gx_tev_stage stage;

   gx_bp_reset(&bp);
   /* GX_SetTevOp(GX_TEVSTAGE0, GX_REPLACE):
    * colour d = TEXC (8), a = b = c = ZERO (15), clamp, dest PREV;
    * alpha d = TEXA (4), a = b = c = ZERO (7), clamp. */
   gx_bp_load(&bp, 0xC0, 0x0008FFF8u);
   gx_bp_load(&bp, 0xC1, 0x0008FFC0u);
   GX_CHECK(gx_bp_tev_stage(&bp, 0, &stage));
   GX_CHECK(stage.color.a == 15u && stage.color.b == 15u && stage.color.c == 15u);
   GX_CHECK(stage.color.d == 8u);
   GX_CHECK(stage.color.clamp && !stage.color.subtract);
   GX_CHECK(stage.color.bias == 0u && stage.color.scale == 0u && stage.color.dest == 0u);
   GX_CHECK(stage.alpha.a == 7u && stage.alpha.b == 7u && stage.alpha.c == 7u);
   GX_CHECK(stage.alpha.d == 4u);
   GX_CHECK(stage.alpha.clamp);
   GX_CHECK(stage.ras_swap == 0u && stage.tex_swap == 0u);

   /* Stage 15's colour combiner with every field set differently. */
   gx_bp_load(&bp, 0xDE, 0xFu | (0x2u << 4) | (0xAu << 8) | (0x9u << 12) | (1u << 16) |
                            (1u << 18) | (2u << 20) | (3u << 22));
   gx_bp_load(&bp, 0xDF, 0x0000000Bu); /* rswap 3, tswap 2 */
   GX_CHECK(gx_bp_tev_stage(&bp, 15, &stage));
   GX_CHECK(stage.color.a == 0x9u && stage.color.b == 0xAu && stage.color.c == 0x2u);
   GX_CHECK(stage.color.d == 0xFu);
   GX_CHECK(stage.color.bias == 1u && stage.color.subtract && !stage.color.clamp);
   GX_CHECK(stage.color.scale == 2u && stage.color.dest == 3u);
   GX_CHECK(stage.ras_swap == 3u && stage.tex_swap == 2u);
   GX_CHECK(!gx_bp_tev_stage(&bp, GX_TEV_STAGES, &stage));
}

GX_TEST(bp_tev_order_and_konst_select_pack_two_stages)
{
   gx_bp_state bp;
   gx_tev_stage stage;

   gx_bp_reset(&bp);
   /* Stage 0: map 1, coord 1, enabled, colour zero (7).
    * Stage 1 (GX_SetTevOrder(1, GX_TEXCOORD0, GX_TEXMAP2, GX_COLOR0A0)):
    * map 2, coord 0, enabled, channel 0. */
   gx_bp_load(&bp, 0x28, 0x000423C9u);
   /* KSEL 0: swap table 0 red <- R, green <- G; stage 0 konst alpha K2_A
    * (0x1E); stage 1 konst colour K1 (0x0D). */
   gx_bp_load(&bp, 0xF6, (0x0Du << 14) | (0x1Eu << 9) | 0x4u);

   GX_CHECK(gx_bp_tev_stage(&bp, 0, &stage));
   GX_CHECK(stage.texmap == 1u && stage.texcoord == 1u && stage.texture_enabled);
   GX_CHECK(stage.channel == 7u);
   GX_CHECK(stage.konst_alpha == 0x1Eu);
   GX_CHECK(gx_bp_tev_stage(&bp, 1, &stage));
   GX_CHECK(stage.texmap == 2u && stage.texcoord == 0u && stage.texture_enabled);
   GX_CHECK(stage.channel == 0u);
   GX_CHECK(stage.konst_color == 0x0Du);
   GX_CHECK(gx_bp_tev_stage(&bp, 2, &stage));
   GX_CHECK(!stage.texture_enabled);
}

GX_TEST(bp_swap_tables_span_two_ksel_registers)
{
   gx_bp_state bp;
   uint8_t swap[4];

   gx_bp_reset(&bp);
   /* GX_SetTevSwapModeTable(GX_TEV_SWAP3, GX_CH_BLUE, GX_CH_GREEN, GX_CH_RED,
    * GX_CH_ALPHA): KSEL 6 holds r and g, KSEL 7 holds b and a. */
   gx_bp_load(&bp, 0xFC, 2u | (1u << 2));
   gx_bp_load(&bp, 0xFD, 0u | (3u << 2));
   GX_CHECK(gx_bp_swap_table(&bp, 3, swap));
   GX_CHECK(swap[0] == 2u && swap[1] == 1u && swap[2] == 0u && swap[3] == 3u);
   GX_CHECK(!gx_bp_swap_table(&bp, 4, swap));
}

GX_TEST(bp_mask_limits_exactly_one_write)
{
   gx_bp_state bp;

   gx_bp_reset(&bp);
   gx_bp_load(&bp, 0xF6, 0x00123456u);
   /* libogc's GX_SetTevSwapMode-style partial update: mask the low nibble. */
   gx_bp_load(&bp, GX_BP_MASK, 0x00000Fu);
   gx_bp_load(&bp, 0xF6, 0x00FFFFFFu);
   GX_CHECK(bp.regs[0xF6] == 0x0012345Fu);
   /* The mask is gone after one write. */
   gx_bp_load(&bp, 0xF6, 0x00ABCDEFu);
   GX_CHECK(bp.regs[0xF6] == 0x00ABCDEFu);
   /* The command byte is not part of the value. */
   gx_bp_load(&bp, 0x40, 0xFF000017u);
   GX_CHECK(bp.regs[0x40] == 0x17u);
}

GX_TEST(bp_tev_registers_split_colour_and_konst_banks)
{
   gx_bp_state bp;

   gx_bp_reset(&bp);
   /* GX_SetTevColorS10(GX_TEVREG0, {-1, 2, 3, 0x3FF}): register 1 at
    * 0xE2 (R, A) and 0xE3 (B, G). */
   gx_bp_load(&bp, 0xE2, 0x7FFu | (0x3FFu << 12));
   gx_bp_load(&bp, 0xE3, 3u | (2u << 12));
   /* GX_SetTevKColor(GX_KCOLOR3, {0x10, 0x20, 0x30, 0x40}): bit 23 set. */
   gx_bp_load(&bp, 0xE6, 0x10u | (0x40u << 12) | (1u << 23));
   gx_bp_load(&bp, 0xE7, 0x30u | (0x20u << 12) | (1u << 23));

   GX_CHECK(bp.tev_registers[1][0] == -1);
   GX_CHECK(bp.tev_registers[1][1] == 2);
   GX_CHECK(bp.tev_registers[1][2] == 3);
   GX_CHECK(bp.tev_registers[1][3] == 0x3FF);
   GX_CHECK(bp.tev_konst[3][0] == 0x10 && bp.tev_konst[3][1] == 0x20);
   GX_CHECK(bp.tev_konst[3][2] == 0x30 && bp.tev_konst[3][3] == 0x40);
   /* The konst write did not touch colour register 3. */
   GX_CHECK(bp.tev_registers[3][0] == 0 && bp.tev_registers[3][3] == 0);
}

GX_TEST(bp_texture_maps_low_and_high_banks)
{
   gx_bp_state bp;
   gx_texture_map map;

   gx_bp_reset(&bp);
   /* Map 1: 640x480 RGB565 at physical 0x00500000, clamp/clamp, near. */
   gx_bp_load(&bp, 0x89, 639u | (479u << 10) | (GX_TEXFMT_RGB565 << 20));
   gx_bp_load(&bp, 0x95, 0x00500000u >> 5);
   /* Map 5: 64x32 C8 at MEM2 0x10123460, repeat/mirror, linear mag, min
    * filter 5, LOD 0..10, TLUT at TMEM offset 3 * 512 in RGB5A3. */
   gx_bp_load(&bp, 0xA9, 63u | (31u << 10) | (GX_TEXFMT_C8 << 20));
   gx_bp_load(&bp, 0xB5, 0x10123460u >> 5);
   gx_bp_load(&bp, 0xA1, 1u | (2u << 2) | (1u << 4) | (5u << 5));
   gx_bp_load(&bp, 0xA5, 0u | (0xA0u << 8));
   gx_bp_load(&bp, 0xB9, 3u | (GX_TLUT_RGB5A3 << 10));

   GX_CHECK(gx_bp_texture_map(&bp, 1, &map));
   GX_CHECK(map.width == 640u && map.height == 480u);
   GX_CHECK(map.format == GX_TEXFMT_RGB565);
   GX_CHECK(map.address == 0x00500000u);
   GX_CHECK(map.wrap_s == 0u && map.mag_filter == 0u);

   GX_CHECK(gx_bp_texture_map(&bp, 5, &map));
   GX_CHECK(map.width == 64u && map.height == 32u);
   GX_CHECK(map.format == GX_TEXFMT_C8);
   GX_CHECK(map.address == 0x10123460u);
   GX_CHECK(map.wrap_s == 1u && map.wrap_t == 2u);
   GX_CHECK(map.mag_filter == 1u && map.min_filter == 1u && map.mip_filter == 1u);
   GX_CHECK(map.min_lod == 0u && map.max_lod == 0xA0u);
   GX_CHECK(map.tlut_offset == 0x600u);
   GX_CHECK(map.tlut_format == GX_TLUT_RGB5A3);
   GX_CHECK(!gx_bp_texture_map(&bp, GX_TEXMAPS, &map));
}

GX_TEST(bp_tlut_load_reports_source_destination_and_size)
{
   gx_bp_state bp;
   gx_tlut_load load;

   gx_bp_reset(&bp);
   GX_CHECK(!gx_bp_load(&bp, GX_BP_TLUT_SOURCE, 0x00080000u >> 5));
   /* 16 units of 32 bytes (256 RGB565 entries) to TMEM offset 0x10 * 512. */
   GX_CHECK(gx_bp_load(&bp, GX_BP_TLUT_LOAD, 0x10u | (16u << 10)));
   GX_CHECK(bp.tlut_loads == 1u);
   GX_CHECK(gx_bp_tlut_load(&bp, &load));
   GX_CHECK(load.source == 0x00080000u);
   GX_CHECK(load.tmem_offset == 0x2000u);
   GX_CHECK(load.size == 512u);
}

GX_TEST(bp_efb_copy_decodes_source_destination_and_format)
{
   gx_bp_state bp;
   gx_efb_copy copy;

   gx_bp_reset(&bp);
   gx_bp_load(&bp, GX_BP_EFB_TOP_LEFT, 10u | (20u << 10));
   gx_bp_load(&bp, GX_BP_EFB_SIZE, 319u | (239u << 10));
   gx_bp_load(&bp, GX_BP_EFB_DEST, 0x12345000u >> 5);
   gx_bp_load(&bp, GX_BP_EFB_STRIDE, 1280u);
   gx_bp_load(&bp, GX_BP_EFB_CLEAR_AR, 0x112233u);
   gx_bp_load(&bp, GX_BP_EFB_CLEAR_GB, 0x445566u);
   gx_bp_load(&bp, GX_BP_EFB_CLEAR_Z, 0x00FFFFFFu);
   /* clamp top/bottom, format 6, gamma 2, half scale, vertical scale,
    * clear, progressive, XFB copy, intensity, automatic conversion. */
   const uint32_t trigger = 0x3u | (6u << 3) | (2u << 7) | (1u << 9) | (1u << 10) |
                            (1u << 11) | (1u << 14) | (1u << 15) | (1u << 16);
   GX_CHECK(gx_bp_load(&bp, GX_BP_COPY_EXECUTE, trigger));

   GX_CHECK(gx_bp_efb_copy(&bp, &copy));
   GX_CHECK(copy.src_x == 10u && copy.src_y == 20u);
   GX_CHECK(copy.width == 320u && copy.height == 240u);
   GX_CHECK(copy.dest_address == 0x12345000u);
   GX_CHECK(copy.dest_stride == 1280u);
   GX_CHECK(copy.pixel_format == 6u && copy.gamma == 2u);
   GX_CHECK(copy.clamp_top && copy.clamp_bottom && copy.half_scale && copy.scale_invert);
   GX_CHECK(copy.clear && copy.to_xfb && copy.intensity_fmt && copy.auto_conv);
   GX_CHECK(copy.clear_ar == 0x112233u && copy.clear_gb == 0x445566u);
   GX_CHECK(copy.clear_z == 0x00FFFFFFu);
   GX_CHECK(copy.draw_index == 0u);
   GX_CHECK(!gx_bp_efb_copy(NULL, &copy) && !gx_bp_efb_copy(&bp, NULL));
}

GX_TEST(bp_blend_z_and_alpha_test)
{
   gx_bp_state bp;
   gx_blend_mode blend;
   gx_z_mode z;
   gx_alpha_compare alpha;

   gx_bp_reset(&bp);
   /* GX_SetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA, ...)
    * with colour and alpha updates on. */
   gx_bp_load(&bp, GX_BP_BLEND_MODE, 0x4B9u);
   /* GX_SetZMode(GX_TRUE, GX_LEQUAL, GX_TRUE). */
   gx_bp_load(&bp, GX_BP_Z_MODE, 0x17u);
   /* GX_SetAlphaCompare(GX_GREATER, 0x80, GX_AOP_AND, GX_ALWAYS, 0). */
   gx_bp_load(&bp, GX_BP_ALPHA_COMPARE, 0x3C0080u);

   GX_CHECK(gx_bp_blend_mode(&bp, &blend));
   GX_CHECK(blend.blend && !blend.logic_op && !blend.subtract);
   GX_CHECK(blend.color_update && blend.alpha_update);
   GX_CHECK(blend.source == 4u && blend.destination == 5u);
   GX_CHECK(gx_bp_z_mode(&bp, &z));
   GX_CHECK(z.test && z.func == 3u && z.update);
   GX_CHECK(gx_bp_alpha_compare(&bp, &alpha));
   GX_CHECK(alpha.ref0 == 0x80u && alpha.ref1 == 0u);
   GX_CHECK(alpha.comp0 == 4u && alpha.comp1 == 7u && alpha.logic == 0u);
   GX_CHECK(!gx_bp_blend_mode(NULL, &blend) && !gx_bp_z_mode(&bp, NULL));
}

/* GX_SetScissor(): the corners, 342 added, y in bits 0-10 and x in 12-22; the
 * second is the last pixel inside. */
static void
set_scissor(gx_bp_state *bp, uint32_t x, uint32_t y, uint32_t width, uint32_t height)
{
   gx_bp_load(bp, 0x20, (x + 342u) << 12 | (y + 342u));
   gx_bp_load(bp, 0x21, (x + 342u + width - 1u) << 12 | (y + 342u + height - 1u));
}

/* GX_SetScissorBoxOffset(): 342 added and halved, x in bits 0-9, y in 10-19. */
static void
set_scissor_offset(gx_bp_state *bp, int x, int y)
{
   gx_bp_load(bp, 0x59, (uint32_t) (y + 342) / 2u << 10 | (uint32_t) (x + 342) / 2u);
}

static bool
scissor_is(const gx_bp_state *bp, unsigned x, unsigned y, unsigned width, unsigned height)
{
   gx_scissor box;
   return gx_bp_scissor(bp, &box) && box.x == x && box.y == y && box.width == width &&
          box.height == height;
}

GX_TEST(bp_scissor_box_and_offset)
{
   gx_bp_state bp;
   int x, y;
   gx_bp_reset(&bp);
   /* Never set: the whole EFB. */
   GX_CHECK(scissor_is(&bp, 0, 0, 640, 528));
   GX_CHECK(gx_bp_scissor_offset(&bp, &x, &y) && x == 0 && y == 0);

   set_scissor(&bp, 100, 50, 200, 120);
   GX_CHECK(scissor_is(&bp, 100, 50, 200, 120));
   set_scissor(&bp, 0, 0, 1, 1);
   GX_CHECK(scissor_is(&bp, 0, 0, 1, 1));
   /* Cut to the EFB. */
   set_scissor(&bp, 600, 500, 100, 100);
   GX_CHECK(scissor_is(&bp, 600, 500, 40, 28));
   set_scissor(&bp, 640, 0, 10, 10);
   GX_CHECK(gx_bp_scissor(&bp, &(gx_scissor){ 0 }) && scissor_is(&bp, 0, 0, 0, 10));

   /* The offset moves the box left and up, and off the EFB's edge. */
   set_scissor(&bp, 100, 50, 200, 120);
   set_scissor_offset(&bp, 40, 20);
   GX_CHECK(scissor_is(&bp, 60, 30, 200, 120));
   GX_CHECK(gx_bp_scissor_offset(&bp, &x, &y) && x == 40 && y == 20);
   set_scissor_offset(&bp, 150, -30);
   GX_CHECK(scissor_is(&bp, 0, 80, 150, 120));
   /* The register's 0 is an offset too, the lowest. */
   gx_bp_load(&bp, 0x59, 0);
   GX_CHECK(gx_bp_scissor_offset(&bp, &x, &y) && x == -342 && y == -342);
   GX_CHECK(!gx_bp_scissor(NULL, &(gx_scissor){ 0 }) && !gx_bp_scissor(&bp, NULL));
}

GX_TEST(bp_line_and_point_sizes)
{
   gx_bp_state bp;
   gx_sizes sizes;
   gx_bp_reset(&bp);
   GX_CHECK(gx_bp_sizes(&bp, &sizes) && sizes.line == 6u && sizes.point == 6u);
   /* GX_SetLineWidth(12, GX_TO_ONE), GX_SetPointSize(255, GX_TO_ZERO). */
   gx_bp_load(&bp, 0x22, 5u << 16 | 255u << 8 | 12u);
   GX_CHECK(gx_bp_sizes(&bp, &sizes) && sizes.line == 12u && sizes.point == 255u);
}

GX_TEST(bp_texture_filters_follow_the_hardware_layout)
{
   /* libogc's _gx2HWFiltConv: what GX_NEAR, GX_LINEAR, GX_NEAR_MIP_NEAR,
    * GX_LIN_MIP_NEAR, GX_NEAR_MIP_LIN and GX_LIN_MIP_LIN put in bits 5-7. */
   static const struct
   {
      uint32_t hardware;
      uint8_t min, mip;
   } filters[6] = { { 0, 0, 0 }, { 4, 1, 0 }, { 1, 0, 1 }, { 5, 1, 1 }, { 2, 0, 2 }, { 6, 1, 2 } };
   for (unsigned i = 0; i < 6; i++) {
      gx_bp_state bp;
      gx_texture_map map;
      gx_bp_reset(&bp);
      gx_bp_load(&bp, GX_BP_TEX_MODE0, filters[i].hardware << 5);
      GX_CHECK(gx_bp_texture_map(&bp, 0, &map));
      GX_CHECK(map.min_filter == filters[i].min && map.mip_filter == filters[i].mip);
      GX_CHECK(map.mag_filter == 0u);
   }
}

GX_TEST(bp_texture_lod_bias_and_anisotropy)
{
   gx_bp_state bp;
   gx_texture_map map;
   gx_bp_reset(&bp);
   /* GX_InitTexObjLOD(): a bias of -1.5 in 1/32, GX_ANISO_4. */
   gx_bp_load(&bp, GX_BP_TEX_MODE0, (uint32_t) (-48 & 0xFF) << 9 | 2u << 19);
   GX_CHECK(gx_bp_texture_map(&bp, 0, &map));
   GX_CHECK(map.lod_bias == -48 && map.anisotropy == 2u);
   gx_bp_load(&bp, GX_BP_TEX_MODE0, 127u << 9);
   GX_CHECK(gx_bp_texture_map(&bp, 0, &map) && map.lod_bias == 127 && map.anisotropy == 0u);
}

GX_TEST(bp_efb_without_alpha_stores_none_and_blends_with_one)
{
   gx_bp_state bp;
   gx_blend_mode blend;
   gx_dst_alpha alpha;
   gx_bp_reset(&bp);
   /* Blend on, colour and alpha written, INVDSTALPHA and DSTALPHA. */
   gx_bp_load(&bp, GX_BP_BLEND_MODE, 1u | 1u << 3 | 1u << 4 | 6u << 5 | 7u << 8);
   gx_bp_load(&bp, GX_BP_DST_ALPHA, 1u << 8 | 0x5Au);
   gx_bp_load(&bp, GX_BP_PE_CONTROL, 1); /* RGBA6_Z24 */
   GX_CHECK(gx_bp_pixel_output(&bp, &blend, &alpha));
   GX_CHECK(blend.alpha_update && blend.source == 7u && blend.destination == 6u);
   GX_CHECK(alpha.enable && alpha.value == 0x5Au);
   gx_bp_load(&bp, GX_BP_PE_CONTROL, 0); /* RGB8_Z24 */
   GX_CHECK(gx_bp_pixel_output(&bp, &blend, &alpha));
   GX_CHECK(!blend.alpha_update && blend.source == 0u && blend.destination == 1u);
   GX_CHECK(!alpha.enable && alpha.value == 0u);
}

GX_TEST(bp_fog_registers_are_zero_without_fog)
{
   gx_bp_state bp;
   gx_fog fog;
   gx_bp_reset(&bp);
   gx_bp_load(&bp, GX_BP_FOG_A, 0x12345);
   gx_bp_load(&bp, GX_BP_FOG_COLOR, 0xABCDEF);
   gx_bp_load(&bp, GX_BP_FOG_RANGE, 1u << 10 | 662u);
   gx_bp_load(&bp, GX_BP_FOG_RANGE + 1, 0x101100);
   gx_bp_load(&bp, GX_BP_FOG_C, 0x3F000);
   GX_CHECK(gx_bp_fog(&bp, &fog));
   GX_CHECK(gx_fog_type(&fog) == 0u && fog.a == 0 && fog.c == 0 && fog.color == 0);
   gx_bp_load(&bp, GX_BP_FOG_C, 2u << 21 | 0x3F000);
   GX_CHECK(gx_bp_fog(&bp, &fog));
   GX_CHECK(gx_fog_type(&fog) == 2u && fog.a == 0x12345u && fog.color == 0xABCDEFu);
   GX_CHECK(fog.range[0] == (1u << 10 | 662u) && fog.range[1] == 0x101100u);
   gx_bp_load(&bp, GX_BP_FOG_RANGE, 662u); /* the adjustment off */
   GX_CHECK(gx_bp_fog(&bp, &fog));
   GX_CHECK(fog.range[0] == 0 && fog.range[1] == 0);
}

GX_TEST(bp_depth_texture_needs_a_late_depth_test_or_fog)
{
   gx_bp_state bp;
   gx_z_texture z;
   gx_bp_reset(&bp);
   gx_bp_load(&bp, GX_BP_Z_TEXTURE_BIAS, 0x123456);
   gx_bp_load(&bp, GX_BP_Z_TEXTURE, 2u << 2 | 1u); /* replace, 16 bits */
   gx_bp_load(&bp, GX_BP_Z_MODE, 1u);
   GX_CHECK(gx_bp_z_texture(&bp, &z));
   GX_CHECK(z.op == 2u && z.type == 1u && z.depth && z.bias == 0x123456u);
   gx_bp_load(&bp, GX_BP_PE_CONTROL, 1u << 6); /* depth before texturing */
   GX_CHECK(gx_bp_z_texture(&bp, &z));
   GX_CHECK(z.op == 0u && z.bias == 0u);
   gx_bp_load(&bp, GX_BP_FOG_C, 2u << 21);
   GX_CHECK(gx_bp_z_texture(&bp, &z));
   GX_CHECK(z.op == 2u && !z.depth);
}
