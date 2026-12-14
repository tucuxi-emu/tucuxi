/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file display.h
 * @brief The guest's GX output on the Wii U screens, paced like vsync.
 *
 * Connects a vm_machine to the GX path: the wii_gpu device (pipe capture,
 * decoding, PE interrupts, frame building in clip space) on the machine's
 * Broadway MMIO and tick, and a gxToGx2 renderer that draws each completed
 * guest frame with GX2 on the TV and the GamePad.
 *
 * Pacing: each display refresh runs the guest until it completes one frame,
 * like a Wii game waiting for vsync, in chunks of VM_CHUNK_STEPS and at most
 * VM_SLICE_STEPS, so a guest that draws nothing still makes progress.
 *
 * Part of the optional `tucuxi_vm_gx` library, built only when gxToGx2 is
 * available; it defines WII_HAVE_GXTOGX2 for its users. The host owns the
 * WHBGfx lifetime (WHBGfxInit()/WHBGfxShutdown()).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gx/gx2_renderer.h"
#include "vm/machine.h"
#include "vm/perf.h"
#include "wii/gpu.h"

/** @brief Instructions per wii_cpu_run() call while pacing. */
#define VM_CHUNK_STEPS 2000u
/** @brief Most instructions run for one display refresh. */
#define VM_SLICE_STEPS 2000000u
/** @brief Bytes of undecoded GX pipe data the capture can hold. */
#define VM_CAPTURE_SIZE (256u * 1024u)

/**
 * @brief GX device, renderer and pacing state.
 *
 * @note Large (it holds the capture buffer and two frames): give it static
 *       storage. The machine's tick points at `gpu`, so it must not move
 *       after vm_display_init().
 */
typedef struct vm_display
{
   uint8_t capture[VM_CAPTURE_SIZE]; /**< Storage for undecoded pipe bytes. */
   gx_frame frames[2];               /**< Frame being built, frame completed. */
   wii_gpu gpu;                      /**< The guest GX device. */
   gx2_renderer renderer;            /**< Draws frames, if `have_renderer`. */
   bool have_renderer;               /**< false: run the guest, show no picture. */
   vm_machine *machine;              /**< The machine whose tick this display drives. */
   uint64_t executed;                /**< Instructions run by vm_display_run_frame(). */
} vm_display;

/**
 * @brief Attach the GX device to the machine and set up the renderer.
 *
 * The device is always attached (MMIO and tick), so the guest's GX calls and
 * PE interrupts work even without a picture. The display replaces the CPU's
 * tick with one that services the GPU between the machine's input and vIOS
 * steps, calling it directly: the tick runs before every guest instruction.
 *
 * @param[out] display Display to set up. Cleared first.
 * @param machine      Machine after vm_machine_start(), which would otherwise
 *                     reinstall its own tick.
 * @param shader_path  The position/colour GFD shader (.gsh), e.g.
 *                     "/vol/content/pos_col_shader.gsh".
 *
 * @return true if the renderer is ready; false if the shader is missing or
 *         GX2 refused it (the guest still runs, nothing is drawn).
 */
bool
vm_display_init(vm_display *display, vm_machine *machine, const char *shader_path);

/**
 * @brief Run the guest for one display refresh.
 *
 * Runs chunks until the guest completes a frame, stops, or VM_SLICE_STEPS
 * pass. Adds the time to `perf->guest`, counts the refresh, and adds the
 * instructions to `display->executed`.
 *
 * @param display Display from vm_display_init().
 * @param machine Started machine (vm_machine_start()).
 * @param perf    Counters from vm_perf_start().
 *
 * @return The halt reason of the last chunk: WII_HALT_STEP_LIMIT while the
 *         guest keeps running, anything else once it stopped.
 */
wii_halt_reason
vm_display_run_frame(vm_display *display, vm_machine *machine, vm_perf *perf);

/**
 * @brief Draw the latest guest frame over a clear colour on the TV and GamePad.
 *
 * Uploads a newly completed frame if there is one and redraws the last one
 * otherwise. Waits for vsync through WHBGfxFinishRender().
 *
 * @param display Display from vm_display_init().
 * @param rgb     Clear colour, each component 0..1.
 */
void
vm_display_present(vm_display *display, const float rgb[3]);

/**
 * @brief Summarize the GX traffic in one line ending in a newline.
 *
 * `gx primitives=... vertices=... lists=... draw_done=... frames=...
 * unknown=... lost=...`, for the result file and the log.
 *
 * @param display  Display from vm_display_init().
 * @param[out] out Receives the line, truncated to `size`.
 * @param size     Size of `out`.
 *
 * @return The length snprintf() reports (may exceed `size`).
 */
int
vm_display_summary(const vm_display *display, char *out, size_t size);

/**
 * @brief Free the renderer's GX2 resources.
 *
 * @param display Display from vm_display_init().
 */
void
vm_display_free(vm_display *display);
