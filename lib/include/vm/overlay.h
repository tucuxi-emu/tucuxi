/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file overlay.h
 * @brief Numbers over a program's picture, for debugging (`[overlay]` in
 *        wii/config.h).
 *
 * The host takes a sample of its counters now and then; what is shown is what
 * happened between two of them. Portable: the host draws the canvas
 * (vm/canvas_gx2.h), and the tests check it on the development machine.
 *
 * Part of `tucuxi_ui`.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "vm/canvas.h"
#include "wii/config.h"
#include "wii/profile.h"

/** @brief Size of the picture that the overlay is laid out in. */
#define VM_OVERLAY_WIDTH 1280.0f
#define VM_OVERLAY_HEIGHT 720.0f
/** @brief Most lines shown: one for each item, and a second for the time. */
#define VM_OVERLAY_LINES (WII_OVERLAY_ITEMS + 1u)
/** @brief Room for one line's text. */
#define VM_OVERLAY_TEXT 80u
/** @brief Vertices that always fit one overlay. */
#define VM_OVERLAY_VERTICES 6000u

/** @brief The counters at one moment. All but the last three count up from the
 *         start and may wrap. */
typedef struct vm_overlay_sample
{
   uint32_t time_us;   /**< Real time. */
   uint32_t ticks;     /**< Guest timebase (60.75 MHz). */
   uint32_t pictures;  /**< Pictures the guest completed. */
   uint32_t vertices;  /**< Vertices it drew. */
   uint32_t dropped;   /**< Draws left out, over the limit. */
   uint32_t decode_us; /**< Time the graphics core was decoding. */
   uint32_t phases[WII_PROFILE_PHASES]; /**< Samples of the guest's core. */
   uint32_t draws;      /**< In the picture on the screen. */
   uint32_t peak_draws; /**< Most that any picture wanted. */
   uint32_t draw_limit; /**< Most that a picture takes. */
} vm_overlay_sample;

/** @brief Whether any line is on. */
bool
vm_overlay_wanted(const wii_overlay_config *config);

/**
 * @brief Write the lines that are on.
 *
 * @param config     Which.
 * @param before     An earlier sample.
 * @param now        The latest.
 * @param[out] text  Receives the lines.
 *
 * @return How many there are.
 */
unsigned
vm_overlay_text(const wii_overlay_config *config, const vm_overlay_sample *before,
                const vm_overlay_sample *now, char text[VM_OVERLAY_LINES][VM_OVERLAY_TEXT]);

/** @brief Draw lines in a corner of a canvas, begun with VM_OVERLAY_WIDTH x
 *         VM_OVERLAY_HEIGHT units. */
void
vm_overlay_draw(vm_canvas *canvas, wii_overlay_corner corner,
                const char text[VM_OVERLAY_LINES][VM_OVERLAY_TEXT], unsigned lines);
