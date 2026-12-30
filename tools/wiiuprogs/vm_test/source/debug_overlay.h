/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file debug_overlay.h
 * @brief The numbers over the picture (`[overlay]` in config.ini, vm/overlay.h).
 *
 * All calls belong to the presenting thread. With every line off nothing is
 * compiled, allocated or drawn.
 */
#pragma once

#include "vm/display.h"
#include "vm/profiler.h"
#include "vm/shader_compiler.h"
#include "wii/config.h"

/** @brief Before the shader compiler starts: ask it for the overlay's shaders. */
void
debug_overlay_request(vm_shader_compiler *compiler, const wii_overlay_config *config);

/** @brief Once the compiler is initialized: begin to draw. */
void
debug_overlay_start(vm_shader_compiler *compiler, vm_display *display,
                    const vm_profiler *profiler);

/** @brief Before each refresh: new numbers twice a second. */
void
debug_overlay_update(void);

/** @brief After vm_display_free(). */
void
debug_overlay_free(void);
