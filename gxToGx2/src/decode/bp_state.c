/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief BP register shadow: write mask, TEV registers and decoders.
 *
 * Field positions are from Dolphin `VideoCommon/BPMemory.h` (GenMode,
 * TevStageCombiner, TwoTevStageOrders, TevKSel, TexMode0/1, TexImage0/3,
 * TexTLUT, BlendMode, ZMode, AlphaTest) and `BPStructs.cpp` (mask and TLUT
 * load handling).
 */

#include "gx/bp_state.h"

#include <string.h>

#define BP_VALUE_MASK 0xFFFFFFu
#define TEV_REGISTER_KONST (1u << 23)
#define TEXMAP_HIGH_OFFSET 0x20u /* maps 4-7 sit 0x20 above maps 0-3 */

static uint32_t
field(uint32_t word, unsigned shift, unsigned width)
{
   return (word >> shift) & ((1u << width) - 1u);
}

/* Sign-extend an 11-bit TEV register component. */
static int16_t
s11(uint32_t value)
{
   value &= 0x7FFu;
   return (int16_t) ((value & 0x400u) ? (int32_t) value - 0x800 : (int32_t) value);
}

/* 0xE0 + 2n holds R (bits 0-10) and A (12-22) of register n; 0xE1 + 2n holds
 * B and G. Bit 23 picks the konst bank over the colour registers. */
static void
store_tev_register(gx_bp_state *state, uint8_t address, uint32_t value)
{
   const unsigned index = (unsigned) (address - GX_BP_TEV_REGISTER0) / 2u;
   const bool ra = ((address - GX_BP_TEV_REGISTER0) & 1u) == 0;
   int16_t *rgba = (value & TEV_REGISTER_KONST) ? state->tev_konst[index]
                                                : state->tev_registers[index];
   if (ra) {
      rgba[0] = s11(value);
      rgba[3] = s11(value >> 12);
   } else {
      rgba[2] = s11(value);
      rgba[1] = s11(value >> 12);
   }
}

void
gx_bp_reset(gx_bp_state *state)
{
   if (state) {
      memset(state, 0, sizeof(*state));
      state->mask = BP_VALUE_MASK;
      state->regs[GX_BP_SCISSOR_TOP_LEFT] = 342u << 12 | 342u;
      state->regs[GX_BP_SCISSOR_BOTTOM_RIGHT] = (342u + GX_BP_EFB_WIDTH - 1u) << 12 |
                                                (342u + GX_BP_EFB_HEIGHT - 1u);
      state->regs[GX_BP_SCISSOR_OFFSET] = (342u / 2u) << 10 | 342u / 2u;
      state->regs[GX_BP_LINE_POINT_SIZE] = GX_SIZE_PIXEL << 8 | GX_SIZE_PIXEL;
   }
}

bool
gx_bp_load(gx_bp_state *state, uint8_t address, uint32_t value)
{
   if (!state) {
      return false;
   }
   value &= BP_VALUE_MASK;
   if (address == GX_BP_MASK) {
      state->regs[address] = value;
      state->mask = value;
      return false;
   }

   /* The mask covers exactly one following load, then resets. */
   const uint32_t merged = (state->regs[address] & ~state->mask) | (value & state->mask);
   state->mask = BP_VALUE_MASK;
   state->regs[address] = merged;

   if (address >= GX_BP_TEV_REGISTER0 && address < GX_BP_TEV_REGISTER0 + 2u * GX_TEV_REGISTERS) {
      store_tev_register(state, address, merged);
   }
   if (address == GX_BP_TLUT_LOAD) {
      if (state->tlut_loads != UINT32_MAX) {
         state->tlut_loads++;
      }
      return true;
   }
   if (address == GX_BP_COPY_EXECUTE) {
      return true;
   }
   return false;
}

bool
gx_bp_gen_mode(const gx_bp_state *state, gx_gen_mode *out)
{
   if (!state || !out) {
      return false;
   }
   const uint32_t value = state->regs[GX_BP_GEN_MODE];
   out->texgens = (uint8_t) field(value, 0, 4);
   out->color_channels = (uint8_t) field(value, 4, 3);
   out->tev_stages = (uint8_t) (field(value, 10, 4) + 1u);
   out->cull_mode = (uint8_t) field(value, 14, 2);
   out->indirect_stages = (uint8_t) field(value, 16, 3);
   return true;
}

/* The colour and alpha combiners share bias, op, clamp, scale and dest
 * positions; only the input selectors differ. */
static void
decode_combiner_common(uint32_t value, gx_tev_combiner *out)
{
   out->bias = (uint8_t) field(value, 16, 2);
   out->subtract = field(value, 18, 1) != 0;
   out->clamp = field(value, 19, 1) != 0;
   out->scale = (uint8_t) field(value, 20, 2);
   out->dest = (uint8_t) field(value, 22, 2);
}

static void
decode_color_combiner(uint32_t value, gx_tev_combiner *out)
{
   out->d = (uint8_t) field(value, 0, 4);
   out->c = (uint8_t) field(value, 4, 4);
   out->b = (uint8_t) field(value, 8, 4);
   out->a = (uint8_t) field(value, 12, 4);
   decode_combiner_common(value, out);
}

static void
decode_alpha_combiner(uint32_t value, gx_tev_combiner *out)
{
   out->d = (uint8_t) field(value, 4, 3);
   out->c = (uint8_t) field(value, 7, 3);
   out->b = (uint8_t) field(value, 10, 3);
   out->a = (uint8_t) field(value, 13, 3);
   decode_combiner_common(value, out);
}

bool
gx_bp_tev_stage(const gx_bp_state *state, unsigned stage, gx_tev_stage *out)
{
   if (!state || !out || stage >= GX_TEV_STAGES) {
      return false;
   }
   memset(out, 0, sizeof(*out));
   const uint32_t color = state->regs[GX_BP_TEV_COLOR_ENV0 + 2u * stage];
   const uint32_t alpha = state->regs[GX_BP_TEV_ALPHA_ENV0 + 2u * stage];
   decode_color_combiner(color, &out->color);
   decode_alpha_combiner(alpha, &out->alpha);
   out->ras_swap = (uint8_t) field(alpha, 0, 2);
   out->tex_swap = (uint8_t) field(alpha, 2, 2);

   /* Orders and konst selects pack two stages per register. */
   const bool odd = (stage & 1u) != 0;
   const uint32_t order = state->regs[GX_BP_TEV_ORDER0 + stage / 2u];
   const unsigned order_shift = odd ? 12u : 0u;
   out->texmap = (uint8_t) field(order, order_shift + 0u, 3);
   out->texcoord = (uint8_t) field(order, order_shift + 3u, 3);
   out->texture_enabled = field(order, order_shift + 6u, 1) != 0;
   out->channel = (uint8_t) field(order, order_shift + 7u, 3);

   const uint32_t ksel = state->regs[GX_BP_TEV_KSEL0 + stage / 2u];
   const unsigned ksel_shift = odd ? 14u : 4u;
   out->konst_color = (uint8_t) field(ksel, ksel_shift, 5);
   out->konst_alpha = (uint8_t) field(ksel, ksel_shift + 5u, 5);
   return true;
}

bool
gx_bp_swap_table(const gx_bp_state *state, unsigned table, uint8_t out[4])
{
   if (!state || !out || table >= GX_TEV_SWAP_TABLES) {
      return false;
   }
   const uint32_t rg = state->regs[GX_BP_TEV_KSEL0 + 2u * table];
   const uint32_t ba = state->regs[GX_BP_TEV_KSEL0 + 2u * table + 1u];
   out[0] = (uint8_t) field(rg, 0, 2);
   out[1] = (uint8_t) field(rg, 2, 2);
   out[2] = (uint8_t) field(ba, 0, 2);
   out[3] = (uint8_t) field(ba, 2, 2);
   return true;
}

bool
gx_bp_texture_map(const gx_bp_state *state, unsigned map, gx_texture_map *out)
{
   if (!state || !out || map >= GX_TEXMAPS) {
      return false;
   }
   const unsigned offset = (map & 3u) + ((map & 4u) ? TEXMAP_HIGH_OFFSET : 0u);
   const uint32_t mode0 = state->regs[GX_BP_TEX_MODE0 + offset];
   const uint32_t mode1 = state->regs[GX_BP_TEX_MODE1 + offset];
   const uint32_t image0 = state->regs[GX_BP_TEX_IMAGE0 + offset];
   const uint32_t image3 = state->regs[GX_BP_TEX_IMAGE3 + offset];
   const uint32_t tlut = state->regs[GX_BP_TEX_TLUT + offset];

   memset(out, 0, sizeof(*out));
   out->address = field(image3, 0, 24) << 5;
   out->width = (uint16_t) (field(image0, 0, 10) + 1u);
   out->height = (uint16_t) (field(image0, 10, 10) + 1u);
   out->format = (uint8_t) field(image0, 20, 4);
   out->wrap_s = (uint8_t) field(mode0, 0, 2);
   out->wrap_t = (uint8_t) field(mode0, 2, 2);
   out->mag_filter = (uint8_t) field(mode0, 4, 1);
   out->min_filter = (uint8_t) field(mode0, 7, 1);
   out->mip_filter = (uint8_t) field(mode0, 5, 2);
   out->min_lod = (uint8_t) field(mode1, 0, 8);
   out->max_lod = (uint8_t) field(mode1, 8, 8);
   out->lod_bias = (int8_t) field(mode0, 9, 8);
   out->anisotropy = (uint8_t) field(mode0, 19, 2);
   out->tlut_offset = field(tlut, 0, 10) << 9;
   out->tlut_format = (uint8_t) field(tlut, 10, 2);
   return true;
}

bool
gx_bp_tlut_load(const gx_bp_state *state, gx_tlut_load *out)
{
   if (!state || !out) {
      return false;
   }
   const uint32_t load = state->regs[GX_BP_TLUT_LOAD];
   out->source = field(state->regs[GX_BP_TLUT_SOURCE], 0, 24) << 5;
   out->tmem_offset = field(load, 0, 10) << 9;
   out->size = field(load, 10, 11) << 5;
   return true;
}

bool
gx_bp_efb_copy(const gx_bp_state *state, gx_efb_copy *out)
{
   if (!state || !out) {
      return false;
   }
   const uint32_t top_left = state->regs[GX_BP_EFB_TOP_LEFT];
   const uint32_t size = state->regs[GX_BP_EFB_SIZE];
   const uint32_t trigger = state->regs[GX_BP_COPY_EXECUTE];

   memset(out, 0, sizeof(*out));
   out->src_x = (uint16_t) field(top_left, 0, 10);
   out->src_y = (uint16_t) field(top_left, 10, 10);
   out->width = (uint16_t) (field(size, 0, 10) + 1u);
   out->height = (uint16_t) (field(size, 10, 10) + 1u);
   out->dest_address = field(state->regs[GX_BP_EFB_DEST], 0, 24) << 5;
   out->dest_stride = field(state->regs[GX_BP_EFB_STRIDE], 0, 24);
   out->clear_ar = state->regs[GX_BP_EFB_CLEAR_AR];
   out->clear_gb = state->regs[GX_BP_EFB_CLEAR_GB];
   out->clear_z = state->regs[GX_BP_EFB_CLEAR_Z];
   out->pixel_format = (uint8_t) field(trigger, 3, 4);
   out->efb_format = (uint8_t) field(state->regs[GX_BP_PE_CONTROL], 0, 3);
   out->gamma = (uint8_t) field(trigger, 7, 2);
   out->half_scale = field(trigger, 9, 1) != 0;
   out->scale_invert = field(trigger, 10, 1) != 0;
   out->clear = field(trigger, 11, 1) != 0;
   out->frame_to_field = (uint8_t) field(trigger, 12, 2);
   out->to_xfb = field(trigger, 14, 1) != 0;
   out->intensity_fmt = field(trigger, 15, 1) != 0;
   out->auto_conv = field(trigger, 16, 1) != 0;
   out->clamp_top = field(trigger, 0, 1) != 0;
   out->clamp_bottom = field(trigger, 1, 1) != 0;
   return true;
}

uint8_t
gx_efb_copy_texture_format(const gx_efb_copy *copy)
{
   return (uint8_t) ((copy->pixel_format >> 1) | ((copy->pixel_format & 1u) << 3));
}

bool
gx_bp_blend_mode(const gx_bp_state *state, gx_blend_mode *out)
{
   if (!state || !out) {
      return false;
   }
   const uint32_t value = state->regs[GX_BP_BLEND_MODE];
   out->blend = field(value, 0, 1) != 0;
   out->logic_op = field(value, 1, 1) != 0;
   out->color_update = field(value, 3, 1) != 0;
   out->alpha_update = field(value, 4, 1) != 0;
   out->destination = (uint8_t) field(value, 5, 3);
   out->source = (uint8_t) field(value, 8, 3);
   out->subtract = field(value, 11, 1) != 0;
   out->logic = (uint8_t) field(value, 12, 4);
   return true;
}

/* GX counts screen coordinates from here, so that they are never negative. */
#define SCREEN_BIAS 342

bool
gx_bp_scissor_offset(const gx_bp_state *state, int *x, int *y)
{
   if (!state || !x || !y) {
      return false;
   }
   const uint32_t value = state->regs[GX_BP_SCISSOR_OFFSET];
   *x = (int) field(value, 0, 10) * 2 - SCREEN_BIAS;
   *y = (int) field(value, 10, 10) * 2 - SCREEN_BIAS;
   return true;
}

/* The pixels `first` to `last` of one axis, cut to 0..size. */
static void
scissor_axis(int first, int last, int size, uint16_t *start, uint16_t *length)
{
   const int from = first < 0 ? 0 : first;
   const int to = last >= size ? size : last + 1;
   *start = (uint16_t) (from < to ? from : 0);
   *length = (uint16_t) (from < to ? to - from : 0);
}

bool
gx_bp_scissor(const gx_bp_state *state, gx_scissor *out)
{
   int x, y;
   if (!out || !gx_bp_scissor_offset(state, &x, &y)) {
      return false;
   }
   const uint32_t top_left = state->regs[GX_BP_SCISSOR_TOP_LEFT];
   const uint32_t bottom_right = state->regs[GX_BP_SCISSOR_BOTTOM_RIGHT];
   x += SCREEN_BIAS;
   y += SCREEN_BIAS;
   scissor_axis((int) field(top_left, 12, 11) - x, (int) field(bottom_right, 12, 11) - x,
                GX_BP_EFB_WIDTH, &out->x, &out->width);
   scissor_axis((int) field(top_left, 0, 11) - y, (int) field(bottom_right, 0, 11) - y,
                GX_BP_EFB_HEIGHT, &out->y, &out->height);
   return true;
}

bool
gx_bp_sizes(const gx_bp_state *state, gx_sizes *out)
{
   if (!state || !out) {
      return false;
   }
   const uint32_t value = state->regs[GX_BP_LINE_POINT_SIZE];
   out->line = (uint8_t) field(value, 0, 8);
   out->point = (uint8_t) field(value, 8, 8);
   return true;
}

unsigned
gx_fog_type(const gx_fog *fog)
{
   return field(fog->c, 21, 3);
}

bool
gx_bp_fog(const gx_bp_state *state, gx_fog *out)
{
   if (!state || !out) {
      return false;
   }
   memset(out, 0, sizeof(*out));
   out->c = state->regs[GX_BP_FOG_C];
   if (gx_fog_type(out) == 0) {
      out->c = 0;
      return true;
   }
   out->a = state->regs[GX_BP_FOG_A];
   out->b_magnitude = state->regs[GX_BP_FOG_B_MAGNITUDE];
   out->b_shift = state->regs[GX_BP_FOG_B_SHIFT] & 0x1Fu;
   out->color = state->regs[GX_BP_FOG_COLOR];
   if (field(state->regs[GX_BP_FOG_RANGE], 10, 1)) {
      memcpy(out->range, &state->regs[GX_BP_FOG_RANGE], sizeof(out->range));
   }
   return true;
}

bool
gx_bp_z_texture(const gx_bp_state *state, gx_z_texture *out)
{
   if (!state || !out) {
      return false;
   }
   memset(out, 0, sizeof(*out));
   const uint32_t value = state->regs[GX_BP_Z_TEXTURE];
   const bool early = field(state->regs[GX_BP_PE_CONTROL], 6, 1) != 0;
   const bool test = field(state->regs[GX_BP_Z_MODE], 0, 1) != 0;
   const bool fog = field(state->regs[GX_BP_FOG_C], 21, 3) != 0;
   const uint8_t op = (uint8_t) field(value, 2, 2);
   if (op != 1u && op != 2u) {
      return true;
   }
   if ((early || !test) && !fog) {
      return true;
   }
   out->op = op;
   out->type = (uint8_t) field(value, 0, 2);
   out->depth = test && !early;
   out->bias = state->regs[GX_BP_Z_TEXTURE_BIAS];
   return true;
}

bool
gx_bp_efb_has_alpha(const gx_bp_state *state)
{
   return field(state->regs[GX_BP_PE_CONTROL], 0, 3) == 1u;
}

/* A blend factor for an EFB whose alpha is always 1. */
static uint8_t
opaque_factor(uint8_t factor)
{
   return factor == 6u ? 1u /* GX_BL_DSTALPHA */ : factor == 7u ? 0u /* INVDSTALPHA */ : factor;
}

bool
gx_bp_pixel_output(const gx_bp_state *state, gx_blend_mode *blend, gx_dst_alpha *dst_alpha)
{
   if (!dst_alpha || !gx_bp_blend_mode(state, blend)) {
      return false;
   }
   if (!gx_bp_efb_has_alpha(state)) {
      blend->alpha_update = false;
      blend->source = opaque_factor(blend->source);
      blend->destination = opaque_factor(blend->destination);
   }
   const uint32_t value = state->regs[GX_BP_DST_ALPHA];
   dst_alpha->enable = blend->alpha_update && field(value, 8, 1) != 0;
   dst_alpha->value = dst_alpha->enable ? (uint8_t) field(value, 0, 8) : 0u;
   return true;
}

bool
gx_bp_z_mode(const gx_bp_state *state, gx_z_mode *out)
{
   if (!state || !out) {
      return false;
   }
   const uint32_t value = state->regs[GX_BP_Z_MODE];
   out->test = field(value, 0, 1) != 0;
   out->func = (uint8_t) field(value, 1, 3);
   out->update = field(value, 4, 1) != 0;
   return true;
}

bool
gx_bp_alpha_compare(const gx_bp_state *state, gx_alpha_compare *out)
{
   if (!state || !out) {
      return false;
   }
   const uint32_t value = state->regs[GX_BP_ALPHA_COMPARE];
   out->ref0 = (uint8_t) field(value, 0, 8);
   out->ref1 = (uint8_t) field(value, 8, 8);
   out->comp0 = (uint8_t) field(value, 16, 3);
   out->comp1 = (uint8_t) field(value, 19, 3);
   out->logic = (uint8_t) field(value, 22, 2);
   return true;
}
