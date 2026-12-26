/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Turning GX's cull mode into a front face and GX2's cull settings.
 *
 * GX's GEN_MODE cull mode and GX2's GX2SetCullOnlyControl() both say which
 * face is culled, so a GX "cull back" draw sets GX2's cullBack and a "cull
 * front" one its cullFront.
 *
 * Which winding is "front" depends on how GX's clip space maps onto GX2's.
 * GX's front faces are the clockwise ones as seen by the viewer (libogc's
 * gx.h), and the translation keeps the winding: the `gx_cull` fixture showed
 * that on a Wii U (2026-12-26, docs/hardware-testing.md).
 *
 * The functions are pure, so the policy is host-testable.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <gx2/enum.h>

/** GX cull modes, as GEN_MODE encodes them (BP 0x00, bits 14-15). libogc's
 *  GX_CULL_FRONT and GX_CULL_BACK have the values 1 and 2, the other way
 *  round; GX_SetCullMode() swaps them. */
enum {
   GX_CULL_MODE_NONE = 0,  /**< GX_CULL_NONE: both faces drawn. */
   GX_CULL_MODE_BACK = 1,  /**< GX_CULL_BACK: back faces culled. */
   GX_CULL_MODE_FRONT = 2, /**< GX_CULL_FRONT: front faces culled. */
   GX_CULL_MODE_ALL = 3    /**< GX_CULL_ALL: nothing drawn. */
};

/** The winding of GX's front faces, in GX2's terms (see the file comment). */
#define GX_CULL_FRONT_FACE GX2_FRONT_FACE_CW

/** What GX2's rasterizer controls should be for a draw. */
typedef struct gx_cull_rules
{
   GX2FrontFace face; /**< The winding GX2 takes for the front. */
   /** Cull triangles wound as `face`: pass to GX2SetCullOnlyControl() as
    *  cullFront. */
   bool cull_front;
   /** Cull triangles wound the other way: pass as cullBack. */
   bool cull_back;
} gx_cull_rules;

/**
 * GX2's rasterizer state for a GX cull mode.
 *
 * @param cull_mode GX GEN_MODE cull mode (0-3).
 * @param[out] out  Receives the state.
 *
 * @return false for NULL arguments; @p out then asks for no culling.
 */
bool
gx_cull_rules_for(uint8_t cull_mode, gx_cull_rules *out);
