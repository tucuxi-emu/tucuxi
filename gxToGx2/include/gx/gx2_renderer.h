/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief GX2 replay of normalized GX frames (Wii U only; needs wut).
 *
 * Draws a ::gx_frame with a fixed position/colour shader: one vertex pool,
 * one GX2 draw per GX primitive, positions already in clip space. Depth test
 * and culling are off, matching the state the first GX fixtures use; TEV,
 * textures and blending come later.
 *
 * The 640x528 EFB is shown 4:3, pillarboxed in the middle of each render
 * target.
 *
 * Use between WHBGfxInit() and WHBGfxShutdown():
 *
 *     gx2_renderer_init(&renderer, gsh_bytes);
 *     gx2_renderer_upload(&renderer, frame);      // when a new frame arrives
 *     WHBGfxBeginRender();
 *     WHBGfxBeginRenderTV();  ... gx2_renderer_draw(&renderer, WHBGfxGetTVColourBuffer()); ...
 *     WHBGfxBeginRenderDRC(); ... gx2_renderer_draw(&renderer, WHBGfxGetDRCColourBuffer()); ...
 *     WHBGfxFinishRender();
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <gx2/surface.h>
#include <gx2r/buffer.h>
#include <whb/gfx.h>

#include "gx/draw.h"

typedef struct gx2_renderer
{
   WHBGfxShaderGroup group;
   GX2RBuffer positions; /**< vec4 clip-space positions. */
   GX2RBuffer colours;   /**< vec4 colours in 0..1. */
   gx_frame_draw draws[GX_FRAME_MAX_DRAWS]; /**< Draws of the uploaded frame. */
   uint32_t draw_count;
   bool ready;
} gx2_renderer;

/**
 * Load the position/colour shader group (a .gsh image) and allocate vertex
 * buffers for GX_FRAME_MAX_VERTICES vertices.
 */
bool
gx2_renderer_init(gx2_renderer *renderer, const void *gsh);

/** Copy a frame's vertices and draws into the renderer. NULL clears it. */
void
gx2_renderer_upload(gx2_renderer *renderer, const gx_frame *frame);

/**
 * Issue the uploaded draws into the current render target. Call between
 * WHBGfxBeginRenderTV/DRC() and the matching finish, after clearing.
 *
 * @param target The colour buffer being drawn, for the 4:3 viewport.
 */
void
gx2_renderer_draw(gx2_renderer *renderer, const GX2ColorBuffer *target);

/** Release the shader group and buffers. */
void
gx2_renderer_free(gx2_renderer *renderer);
