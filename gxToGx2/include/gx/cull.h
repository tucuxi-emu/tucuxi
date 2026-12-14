/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Turning GX's cull mode into a front face and GX2's cull settings.
 *
 * GX and GX2 name the faces the same way but cull different ones: GX's
 * GEN_MODE cull mode says which face GX culls, GX2's GX2SetCullOnlyControl()
 * takes which face it draws. A GX "cull back" draw is therefore drawn with
 * GX2's front-face culling, and the other way round.
 *
 * Which winding is "front" depends on how GX's clip space maps onto GX2's,
 * and the sign is fixed by a hardware test (the `gx_cull` fixture, whose
 * expected picture is recorded in docs/hardware-testing.md), not guessed:
 * #GX_CULL_FRONT_FACE is the GX2 front face the current translation produces.
 * Until that test has run on a console, the renderer keeps culling off
 * (#GX_CULL_NOT_VERIFIED); turning it on is a one-line change here once the
 * fixture shows the right picture.
 *
 * The functions are pure, so the policy is host-testable.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <gx2/enum.h>

/** GX cull modes, as GEN_MODE encodes them (BP 0x00, bits 14-15). */
enum {
   GX_CULL_MODE_NONE = 0,  /**< GX_CULL_NONE: both faces drawn. */
   GX_CULL_MODE_BACK = 1,  /**< GX_CULL_BACK: cull front (GX winding). */
   GX_CULL_MODE_FRONT = 2, /**< GX_CULL_FRONT: cull back. */
   GX_CULL_MODE_ALL = 3    /**< GX_CULL_ALL: nothing drawn. */
};

/**
 * Whether the face direction below has been checked on a Wii U.
 *
 * false until the `gx_cull` fixture is run: see gx_cull_rules_for().
 */
#define GX_CULL_VERIFIED 0

/** GX2 front face the current translation produces (see the file comment). */
#define GX_CULL_FRONT_FACE GX2_FRONT_FACE_CCW

/** What GX2's rasterizer controls should be for a draw. */
typedef struct gx_cull_rules
{
   GX2FrontFace face; /**< GX2FrontFace the draw's triangles are wound with. */
   /** GX2 culls counter-clockwise triangles (GX2_FRONT_FACE_CCW is the
    *  front): pass to GX2SetCullOnlyControl() as cullFront. */
   bool cull_front;
   /** GX2 culls clockwise triangles: pass as cullBack. */
   bool cull_back;
} gx_cull_rules;

/**
 * GX2's rasterizer state for a GX cull mode.
 *
 * With the faces unverified (GX_CULL_VERIFIED 0) culling is always off, so
 * a wrong guess cannot hide geometry: every face is drawn.
 *
 * @param cull_mode GX GEN_MODE cull mode (0-3).
 * @param[out] out  Receives the state.
 *
 * @return false for NULL arguments; @p out then asks for no culling.
 */
bool
gx_cull_rules_for(uint8_t cull_mode, gx_cull_rules *out);
