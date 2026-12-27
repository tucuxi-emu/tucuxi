/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief How a draw's pixels are mixed into the target: blending, logic
 *        operations and the fixed destination alpha.
 *
 * GX can blend with a pixel's own alpha and store another, fixed one
 * (GX_SetDstAlpha). GX2 stores the alpha it blends with, so such a draw is
 * made twice: once for the colour and once for the alpha.
 *
 * The rules follow Dolphin's Source/Core/VideoCommon/RenderState.cpp
 * (GPL-2.0-or-later). The functions are pure, so they are host-testable.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "gx/draw.h"

/** GX2LogicOp for "store the source" (GX2_LOGIC_OP_COPY). */
#define GX_BLEND_COPY 0xCCu

/** One pass over a draw's triangles. */
typedef struct gx_blend_pass
{
   uint8_t logic;       /**< GX2LogicOp value; #GX_BLEND_COPY for none. */
   bool blend;          /**< source * its factor + destination * its factor. */
   bool subtract;       /**< Destination - source instead. */
   uint8_t source;      /**< GX_BL_* factors, when blending. */
   uint8_t destination;
   bool replace_alpha;  /**< Store the alpha as it is while the colour blends. */
   bool color;          /**< Colour is written. */
   bool alpha;          /**< Alpha is written. */
   bool depth;          /**< Depth is written. */
   bool fixed_alpha;    /**< The shader gives the fixed alpha, not the pixel's. */
} gx_blend_pass;

/**
 * GX2's logic operation for a GX one (GX_LO_*).
 */
uint8_t
gx_blend_logic(uint8_t logic);

/**
 * The passes a draw takes.
 *
 * @param state     Its state, from gx_frame_builder_state().
 * @param[out] out  Receives them, in order.
 * @return 1 or 2.
 */
unsigned
gx_blend_passes(const gx_draw_state *state, gx_blend_pass out[2]);
