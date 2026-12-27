/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Where the guest's picture goes on a screen.
 *
 * A program draws into the 640x528 EFB and copies a part of it, usually
 * 640x480, to the XFB. A Wii set to 4:3 shows that part on a whole 4:3
 * screen, whatever its size in pixels. So the part, not the EFB, has to fill
 * a 4:3 rectangle, and the rest of the EFB must not show.
 *
 * The function is pure, so the placement is host-testable.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "gx/bp_state.h"

/** The EFB, which the guest's coordinates refer to. */
#define GX_SCREEN_EFB_WIDTH 640.0f
#define GX_SCREEN_EFB_HEIGHT 528.0f

/** A rectangle in pixels. */
typedef struct gx_screen_rect {
   float x, y, width, height;
} gx_screen_rect;

/** Where to draw on a render target. */
typedef struct gx_screen_view {
   gx_screen_rect picture;  /**< The guest's screen; whole pixels, for the scissor. */
   gx_screen_rect viewport; /**< The whole EFB; may reach outside the target. */
   float pixel_width;       /**< Size of one EFB pixel on the target, which */
   float pixel_height;      /**< points and lines have to grow with. */
} gx_screen_view;

/**
 * Place the shown part of the EFB as a centred 4:3 picture.
 *
 * @param width  Render target width in pixels.
 * @param height Render target height in pixels.
 * @param aspect Width by height of the screen it ends up on, which need not
 *               be that of the target: a TV may be 4:3 with a 1280x720 target.
 * @param shown  Part of the EFB copied to the XFB; NULL or empty stands for
 *               the usual 640x480.
 * @param view   Receives the placement.
 *
 * @return false for an empty target or screen.
 */
bool
gx_screen_place(uint32_t width, uint32_t height, float aspect, const gx_screen_rect *shown,
                gx_screen_view *view);

/**
 * Where a scissor box falls on a render target, cut to the picture. Edges go
 * to the nearest pixel, so boxes that touch in the EFB touch on the target.
 *
 * @param view    Where the EFB goes, from gx_screen_place().
 * @param scissor The box, in EFB pixels.
 * @param out     Receives whole pixels.
 *
 * @return false if nothing of it is left.
 */
bool
gx_screen_scissor(const gx_screen_view *view, const gx_scissor *scissor, gx_screen_rect *out);
