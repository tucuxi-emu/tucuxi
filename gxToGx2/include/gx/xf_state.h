/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Shadow of the GX transform unit (XF) state that positions depend on.
 *
 * XF is GX's vertex transform engine. Software loads it with 0x10 FIFO
 * commands: addresses 0x0000-0x00FF hold the position/texture matrices, and
 * the registers at 0x1000-0x1057 hold, among others, the viewport and the
 * projection. This module keeps the parts needed to take a vertex position to
 * clip space the way the hardware would.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

/** Words of XF matrix memory tracked (position/texture matrices). */
#define GX_XF_MATRIX_WORDS 0x100u
/** First XF register address. */
#define GX_XF_REGISTER_BASE 0x1000u
/** Number of XF registers tracked (0x1000-0x1057). */
#define GX_XF_REGISTER_COUNT 0x58u

/** XF register: default matrix indices (position index in bits 0-5). */
#define GX_XF_MATINDEX_A 0x1018u
/** XF registers: viewport scale x/y/z, then offset x/y/z (floats). */
#define GX_XF_VIEWPORT 0x101Au
/** XF registers: six projection parameters, then the projection type. */
#define GX_XF_PROJECTION 0x1020u
/** XF register: projection type, 0 perspective, 1 orthographic. */
#define GX_XF_PROJECTION_TYPE 0x1026u

/** Hardware adds this to viewport origins (and scissor coordinates). */
#define GX_XF_VIEWPORT_BIAS 342.0f
/** Embedded framebuffer size the current renderer assumes. */
#define GX_EFB_WIDTH 640.0f
#define GX_EFB_HEIGHT 528.0f

typedef struct gx_xf_state {
   uint32_t matrices[GX_XF_MATRIX_WORDS];       /**< Raw matrix words. */
   uint32_t registers[GX_XF_REGISTER_COUNT];    /**< Raw register words. */
   bool projection_loaded; /**< Set once any projection register is written. */
   bool viewport_loaded;   /**< Set once any viewport register is written. */
} gx_xf_state;

/** Zero all state, as after reset. */
void
gx_xf_reset(gx_xf_state *state);

/**
 * Apply an XF load. `values` holds `count` big-endian words for consecutive
 * addresses from `address`, exactly as they follow a 0x10 command. Addresses
 * outside the tracked ranges are ignored.
 */
void
gx_xf_load(gx_xf_state *state, uint16_t address, const uint8_t *values, unsigned count);

/** Read a tracked word as a float; 0 for untracked addresses. */
float
gx_xf_float(const gx_xf_state *state, uint32_t address);

/**
 * Transform an object-space position to the renderer's clip space.
 *
 * The position goes through the 3x4 position matrix at `matrix_index` (a row
 * index, as in MATINDEX: matrix n starts at XF address n*4), then the loaded
 * projection. The viewport is then expressed relative to the
 * GX_EFB_WIDTH x GX_EFB_HEIGHT framebuffer, so a full-EFB viewport is the
 * identity. GX's clip-space depth range [-w, 0] (near to far) is remapped to
 * the [-w, w] range GX2 uses.
 *
 * @param state        XF shadow.
 * @param matrix_index Position matrix row index (0-63).
 * @param position     Object-space x, y, z.
 * @param clip         Output x, y, z, w.
 *
 * @return false if no projection has been loaded yet; `clip` is then the
 *         untransformed position with w = 1.
 */
bool
gx_xf_transform_position(const gx_xf_state *state,
                         uint32_t matrix_index,
                         const float position[3],
                         float clip[4]);
