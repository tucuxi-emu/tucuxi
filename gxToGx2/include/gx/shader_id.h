/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Shader IDs: the part of a draw's state that decides its pixel
 *        shader's code, as a canonical key and a 64-bit hash.
 *
 * Two draws that need the same shader must get the same ID, and two that
 * need different shaders must not, so the key holds exactly what a TEV shader
 * generator reads (Dolphin's `PixelShaderUid` plays the same role):
 *
 * - the active TEV stage count, generated texture coordinates and colour
 *   channels;
 * - per active stage: both combiners (inputs, bias, op, clamp, scale,
 *   destination), and the texture, raster colour and konst selections;
 * - the alpha test comparisons and their logic;
 * - the kind of fog, of depth texture and whether the alpha is a fixed one.
 *
 * Values a shader reads at run time are left out: TEV register and konst
 * colour values, alpha test reference values, texture addresses, sizes and
 * samplers, and blend, depth and cull state (GX2 state, not shader code).
 *
 * The key is normalized so equivalent setups share an ID: stages past the
 * active count are zero; each stage's swap-table indices are replaced by the
 * tables' contents; a stage's texture selection (map, coordinate, swap),
 * raster selection (channel, swap) and konst selections are zeroed when none
 * of its combiner inputs reads them; and texture maps are renumbered as
 * sampler slots in order of first use (gx_shader_texmap_slots()), so a stage
 * sampling map 1 and one sampling map 0 share a shader. The renderer binds
 * each map to the slot that function gives.
 *
 * The key layout has a version (#GX_SHADER_ID_VERSION). Bump it whenever the
 * layout or the normalization changes, so stored shaders are recompiled.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "gx/draw.h"

/** Version of the key layout and normalization; stored with every shader. */
#define GX_SHADER_ID_VERSION 1u
/** Key bytes: an 8-byte header and 32 bytes per TEV stage. */
#define GX_SHADER_KEY_SIZE (8u + 32u * GX_TEV_STAGES)

/** Bits of the header's last byte. */
#define GX_SHADER_FOG_TYPE 0x07u    /**< Fog type (gx_fog_type()). */
#define GX_SHADER_FOG_ORTHO 0x08u   /**< Its depth is linear. */
#define GX_SHADER_FOG_RANGE 0x10u   /**< Adjusted to the sides of the picture. */
#define GX_SHADER_Z_TEXTURE_ADD 0x20u     /**< The texture's depth is added ... */
#define GX_SHADER_Z_TEXTURE_REPLACE 0x40u /**< ... or used instead. */
#define GX_SHADER_FIXED_ALPHA 0x80u /**< The alpha is the fixed one (gx_dst_alpha). */

/** Bit of the alpha logic byte: the depth texture sets the pixel's depth. */
#define GX_SHADER_WRITES_DEPTH 0x80u

/** Colour combiner inputs (libogc GX_CC_*) the normalization looks for. */
enum {
   GX_CC_TEXC = 8,
   GX_CC_TEXA = 9,
   GX_CC_RASC = 10,
   GX_CC_RASA = 11,
   GX_CC_KONST = 14
};

/** Alpha combiner inputs (libogc GX_CA_*) the normalization looks for. */
enum {
   GX_CA_TEXA = 4,
   GX_CA_RASA = 5,
   GX_CA_KONST = 6
};

/** A shader ID: the canonical key and its hash. */
typedef struct gx_shader_id
{
   uint64_t hash;                       /**< FNV-1a 64 of `key`. */
   uint8_t key[GX_SHADER_KEY_SIZE];     /**< Canonical key; see the file comment. */
} gx_shader_id;

/**
 * Derive the shader ID of a draw state.
 *
 * Key layout: version, TEV stages, texture coordinates, colour channels,
 * alpha test comp0, comp1, logic, GX_SHADER_* bits; then 16 stages of: colour combiner
 * a, b, c, d, bias, subtract, clamp, scale, dest (9 bytes); the alpha
 * combiner likewise (9); sampler slot, texture coordinate, texture enabled,
 * channel, konst colour, konst alpha (6); raster swap R, G, B, A sources
 * (4); texture swap R, G, B, A sources (4).
 *
 * @param state    Draw state, e.g. from a gx_frame.
 * @param[out] out Receives the ID.
 *
 * @return false for NULL arguments.
 */
bool
gx_shader_id_from_state(const gx_draw_state *state, gx_shader_id *out);

/**
 * Sampler slots for a draw state's texture maps: each map a stage samples
 * (an active stage whose combiners read the texture, with texturing
 * enabled) gets the next slot in stage order, the first time it is used.
 *
 * @param state      Draw state.
 * @param[out] slots Slot of each texture map, or 0xFF for maps not sampled.
 *
 * @return Number of slots used, 0-8.
 */
unsigned
gx_shader_texmap_slots(const gx_draw_state *state, uint8_t slots[GX_TEXMAPS]);

/** Whether two IDs are the same shader (equal keys, not just hashes). */
bool
gx_shader_id_equal(const gx_shader_id *a, const gx_shader_id *b);

/** FNV-1a 64 of `size` bytes. */
uint64_t
gx_shader_hash(const uint8_t *bytes, uint32_t size);
