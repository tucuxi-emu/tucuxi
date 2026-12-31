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
 * Threads (ADR 0007): the guest runs on its own thread
 * (vm/runner.h) and the presenting thread, which owns GX2 and ProcUI, is the
 * program's main thread. The guest side calls vm_display_run_frame() and
 * vm_display_publish(); the presenting side calls vm_display_present(). A
 * completed frame is put into one of VM_DISPLAY_SLOTS handoff slots, with
 * the textures its draws sample decoded alongside it (gx/frame_textures.h,
 * since the presenting thread must not read guest memory), and passed
 * through an OSMessageQueue, so the two sides share nothing else while
 * running. With both slots waiting, the guest waits too, which keeps
 * it at most one frame per display refresh, as a Wii game waiting for vsync.
 *
 * Textures are decoded once per image, not once per frame: the display keeps
 * a gx_texture_cache (gx/texture_cache.h) listing the images the renderer
 * already holds, and a frame lists only the images that are new; the renderer
 * uploads those and keeps the rest (gx2_renderer_upload()). The guest side
 * drops an image from the cache when its TLUT is reloaded, and
 * vm_display_invalidate_texture() when a program knows it rewrote an image's
 * texels in place.
 *
 * Decoding can run on a thread on another core
 * (vm_display_start_gx_worker(), ADR 0016). The guest's thread then only
 * hands the bytes over, and waits for the worker at retrace, when idle and
 * before publishing a frame.
 *
 * vm_display_run_frame() runs the guest in chunks of VM_CHUNK_STEPS until it
 * completes a frame or VM_SLICE_STEPS pass, so a guest that draws nothing
 * still returns regularly.
 *
 * Part of the optional `tucuxi_vm_gx` library, built only when gxToGx2 is
 * available; it defines WII_HAVE_GXTOGX2 for its users. The host owns the
 * WHBGfx lifetime (WHBGfxInit()/WHBGfxShutdown()).
 *
 * The external framebuffer: a program that draws no GX frame (a libogc
 * console program) shows only what it writes to the XFB, which the VI scans
 * out. When no GX frame has completed for VM_XFB_GX_FIELDS fields and the
 * VI is not showing the last one (wii_gpu_owns_xfb()), vm_display_publish() converts the VI's picture (wii/vi.h's
 * wii_vi_convert, integer YUY2 to RGBA) once per retrace into one of
 * VM_XFB_SLOTS images and hands it over through its own pair of queues;
 * it never waits for one, so a busy presenter costs the guest a skipped
 * picture, not time. The presenting thread places the newest image at the
 * largest whole-number scale that fits each screen (wii_vi_fit), blits it
 * into a linear RGBA surface of the screen's size on the CPU, and copies
 * that into the colour buffer with GX2CopySurface: no shader is involved.
 * A screen whose colour buffer is not single-sampled RGBA8, or whose
 * surface cannot be allocated, falls back to the clear colour.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <coreinit/messagequeue.h>
#include <coreinit/mutex.h>
#include <gx2/surface.h>

#include "gx/frame_textures.h"
#include "gx/gx2_renderer.h"
#include "gx/texture_cache.h"
#include "vm/frame_dump.h"
#include "vm/gx_worker.h"
#include "vm/machine.h"
#include "vm/perf.h"
#include "wii/gpu.h"
#include "wii/vi.h"

/** @brief Instructions per wii_cpu_run() call while pacing. */
#define VM_CHUNK_STEPS 2000u
/** @brief Most instructions run for one display refresh. */
#define VM_SLICE_STEPS 2000000u
/** @brief Bytes of undecoded GX pipe data the capture can hold. */
#define VM_CAPTURE_SIZE (256u * 1024u)
/** @brief Completed frames in flight between the guest and presenting threads. */
#define VM_DISPLAY_SLOTS 2u
/** @brief Most milliseconds to wait for the shaders of a picture that is copied
 *  to a texture: it is drawn once and used from then on. */
#define VM_DISPLAY_COPY_WAIT_MS 5000u
/** @brief With nothing new to show, redraw once in this many refreshes. */
#define VM_DISPLAY_REDRAW_INTERVAL 8u
/** @brief Bytes of decoded RGBA8 texels each handoff slot can carry. */
#define VM_TEXTURE_POOL_SIZE (12u * 1024u * 1024u)
/** @brief Converted XFB pictures in flight to the presenting thread. */
#define VM_XFB_SLOTS 2u
/** @brief Fields without a GX frame before the XFB is shown instead. */
#define VM_XFB_GX_FIELDS 4u

/** @brief One converted XFB picture. */
typedef struct vm_xfb_image
{
   uint32_t width;  /**< Pixels per line. */
   uint32_t height; /**< Lines. */
   uint8_t pixels[WII_VI_MAX_WIDTH * WII_VI_MAX_HEIGHT * 4u]; /**< RGBA8. */
} vm_xfb_image;

/** @brief A screen's linear copy source for XFB pictures (presenting thread). */
typedef struct vm_xfb_target
{
   GX2Surface surface; /**< Linear RGBA8, the colour buffer's size. */
   void *memory;       /**< Its image, from the default heap. */
   uint32_t shown;     /**< XFB generation blitted into it. */
   uint32_t width;     /**< Picture size it was last cleared for. */
   uint32_t height;
   bool failed;        /**< Not usable: the screen shows the clear colour. */
} vm_xfb_target;

/** @brief Something the program draws over the picture. */
typedef struct vm_display_layer
{
   /** Called before each picture is drawn, while the GPU is idle. */
   void (*describe)(void *ctx);
   /** Called to draw it on the TV or the GamePad; NULL for no layer. */
   void (*draw)(void *ctx, bool tv);
   void *ctx;    /**< Argument for both. */
   bool changed; /**< Draw again even if the guest's picture did not change. */
} vm_display_layer;

/** @brief A screen's buffers, and where the guest's picture goes in them. */
typedef struct vm_display_target
{
   const GX2ColorBuffer *color;
   const GX2DepthBuffer *depth;
   gx_screen_view view;
} vm_display_target;

/** A completed frame on its way to the presenting thread. */
typedef struct vm_display_slot
{
   gx_frame *frame;            /**< One of the display's; it changes owner. */
   gx_frame_textures textures; /**< Its decoded textures. */
   uint8_t pool[VM_TEXTURE_POOL_SIZE]; /**< Their texels. */
   bool dump;                  /**< The frame dump takes it (vm/frame_dump.h). */
} vm_display_slot;

/**
 * @brief GX device, renderer and pacing state.
 *
 * @note Large (it holds the capture buffer, four frames and the GX worker):
 *       give it static storage. The machine's tick points at `gpu`, so it must not move
 *       after vm_display_init(). Fields up to `executed` belong to the guest
 *       thread, the renderer to the presenting thread; the slots change hands
 *       only through the two queues.
 */
typedef struct vm_display
{
   uint8_t capture[VM_CAPTURE_SIZE]; /**< Storage for undecoded pipe bytes. */
   /** Two for the GX device (being built, completed) and one for each slot. */
   gx_frame frames[2 + VM_DISPLAY_SLOTS];
   wii_gpu gpu;                      /**< The guest GX device. */
   gx2_renderer renderer;            /**< Draws frames, if `have_renderer`. */
   bool have_renderer;               /**< false: run the guest, show no picture. */
   vm_machine *machine;              /**< The machine whose tick this display drives. */
   uint64_t executed;                /**< Instructions run by vm_display_run_frame(). */
   /** Images the renderer already holds: the guest side skips decoding
    * them, and the renderer confirms each when it takes a frame. */
   gx_texture_cache texture_cache;
   OSMutex texture_lock;             /**< Serializes the cache between the
                                      *   guest's frame build and the renderer. */
   vm_display_slot slots[VM_DISPLAY_SLOTS]; /**< Completed frames being handed over. */
   OSMessageQueue free_slots;        /**< Slots the guest may fill. */
   OSMessageQueue ready_slots;       /**< Filled slots, oldest first. */
   OSMessage free_messages[VM_DISPLAY_SLOTS];
   OSMessage ready_messages[VM_DISPLAY_SLOTS];
   uint32_t published;               /**< Frames handed over (guest thread). */
   /** Pictures handed over, drawn by GX or read from the XFB: what a frame
    *  rate counts. A frame that only makes a texture, or that another replaces
    *  before a retrace, is not one. The guest thread writes it, others read. */
   uint32_t pictures;
   OSTime publish_wait;              /**< Time waiting for a free slot (guest thread). */
   OSTime publish_copy;              /**< Time exchanging frames (guest thread). */
   OSTime publish_textures;          /**< Time decoding their textures (guest thread). */
   uint32_t texture_failures;        /**< Images not decoded (guest thread). */
   uint32_t texture_hits;            /**< Images already held, not decoded (guest thread). */
   uint32_t presented;               /**< Refreshes passed (presenting thread; atomic). */
   uint32_t redraws_skipped;         /**< Refreshes that kept the last picture. */
   uint32_t unchanged;               /**< Refreshes skipped since the last redraw. */
   volatile uint32_t drawing;        /**< 1 while the presenting thread draws (vm/profiler.h). */
   float shown_rgb[3];               /**< Background colour last drawn. */
   uint32_t max_upload_us;           /**< Longest frame upload (presenting thread). */
   uint32_t set_shaders_us;          /**< vm_display_set_shaders time (presenting thread). */
   /** Longest time in each phase of a refresh and the refresh it happened in
    *  (presenting thread): begin + TV, DRC, waiting for the GPU to finish the
    *  frame's commands (GX2DrawDone), and WHBGfxFinishRender. */
   uint32_t phase_max_us[4];
   OSTime draw_time;                 /**< Time drawing, waits excluded (presenting thread). */
   uint32_t phase_max_at[4];
   volatile uint32_t gpu_us;         /**< Waiting for the GPU, all refreshes together. */
   volatile uint32_t drawn;          /**< Refreshes something was drawn in. */
   OSTime copy_start;                /**< When the frame that copies the EFB arrived. */
   uint32_t copy_wait_ms;            /**< Waiting for shaders before copying the EFB. */
   uint32_t first_tev_refresh;       /**< Refresh of the first TEV draw, or 0. */
   /* The XFB path. Guest thread: */
   vm_xfb_image xfb_images[VM_XFB_SLOTS]; /**< Converted pictures being handed over. */
   OSMessageQueue xfb_free;          /**< Images the guest may fill. */
   OSMessageQueue xfb_ready;         /**< Filled images, oldest first. */
   OSMessage xfb_free_messages[VM_XFB_SLOTS];
   OSMessage xfb_ready_messages[VM_XFB_SLOTS];
   uint32_t xfb_fields;              /**< VI interrupts seen at the last conversion. */
   uint32_t xfb_gx_frames;           /**< GX frames seen at the last check. */
   uint32_t xfb_gx_fields;           /**< VI interrupts at the last GX frame. */
   uint32_t xfb_published;           /**< Pictures handed over. */
   uint32_t xfb_skipped;             /**< Retraces with no free image. */
   uint32_t xfb_held;                /**< Retraces that kept the last GX frame. */
   uint32_t xfb_unsupported;         /**< Retraces whose VI mode was refused. */
   /* Presenting thread: */
   vm_xfb_image *xfb_current;        /**< Newest picture, held until replaced. */
   uint32_t xfb_generation;          /**< Pictures received. */
   bool xfb_mode;                    /**< The last thing received was a picture. */
   vm_xfb_target xfb_targets[2];     /**< TV, GamePad. */
   uint32_t xfb_presented;           /**< Refreshes that showed a picture. */
   vm_rect efb_shown;                /**< Part of the EFB the guest last copied to
                                      *   its XFB: what a Wii would show. */
   uint32_t gx_frames_taken;         /**< With a GX worker: frames seen (guest thread). */
   vm_gx_worker gx;                  /**< The optional decoding thread. */
   vm_display_layer layer;           /**< Set by the presenting thread. */
   vm_frame_dump dump;               /**< See vm_display_enable_dump(). */
} vm_display;

/**
 * @brief Decode the guest's GX commands on @p core from now on.
 *
 * Call after vm_display_init() and before the guest thread starts.
 *
 * @return false if the thread did not start; decoding stays on the guest's.
 */
bool
vm_display_start_gx_worker(vm_display *display, unsigned core);

/**
 * @brief Finish the worker's decoding and end it.
 *
 * Guest thread, or any thread once the guest's has ended. Safe if it never
 * started. Call it before vm_display_summary().
 */
void
vm_display_stop_gx_worker(vm_display *display);

/**
 * @brief Attach the GX device to the machine and set up the renderer.
 *
 * The device is always attached (MMIO and tick), so the guest's GX calls and
 * PE interrupts work even without a picture. The display replaces the CPU's
 * tick with one that services the GPU between the machine's input and vIOS
 * steps, calling it directly: the tick runs before every guest instruction.
 *
 * Call it on the presenting thread (it sets up the GX2 renderer) before the
 * guest thread starts.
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
 * @brief Make frame dumps possible (vm/frame_dump.h).
 *
 * After vm_display_init(), before the guest thread and the GX worker start.
 *
 * @return false without a picture or without memory.
 */
bool
vm_display_enable_dump(vm_display *display);

/**
 * @brief Save how the next frame is drawn to the SD card. Presenting thread.
 *
 * @return false if it cannot, or is at one already.
 */
bool
vm_display_dump_frame(vm_display *display);

/**
 * @brief The buffers of the TV or the GamePad. Presenting thread.
 *
 * @param[out] target Receives them; the view only if there is a picture.
 * @return false if the guest has no picture to place.
 */
bool
vm_display_screen(const vm_display *display, bool tv, vm_display_target *target);

/**
 * @brief Draw with TEV shaders from now on (gx2_renderer_set_tev()).
 *
 * Presenting thread, once the compile thread has the vertex shaders.
 *
 * @return false if the renderer is unavailable or a vertex shader is missing.
 */
bool
vm_display_set_shaders(vm_display *display, gx_shader_cache *cache,
                       GX2VertexShader *const vertex[GX2_RENDERER_VERTEX_SHADERS],
                       const GX2PixelShader *copy);

/**
 * @brief Tell the display an image's texels were rewritten in place.
 *
 * Guest thread. The renderer drops the image and decodes it again next time
 * a frame samples it. Call it when the guest writes an image that is already
 * loaded and drawn with; reloading a texture object (GX_LoadTexObj to a new
 * address) needs nothing, since a new address is a new image.
 *
 * @param display Display from vm_display_init().
 * @param address Physical guest address of the image's level 0.
 */
void
vm_display_invalidate_texture(vm_display *display, uint32_t address);

/**
 * @brief Run the guest for one display refresh.
 *
 * Guest thread. Runs chunks until the guest completes a frame, stops, or
 * VM_SLICE_STEPS pass. Adds the time to `perf->guest` and the instructions
 * to `display->executed`.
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
 * @brief Hand a frame the guest just completed to the presenting thread.
 *
 * Guest thread. Does nothing if no frame completed since the last call.
 * Otherwise waits for a free slot, polling every millisecond so that
 * `*stop` can end the wait, puts the frame into it in
 * exchange for the one it held (wii_gpu_exchange_frame()),
 * decodes the images it samples that the renderer does not hold yet
 * (gx_frame_textures_build_cached()), then queues it.
 *
 * @param display Display from vm_display_init().
 * @param stop    Set (non-zero) by another thread to give up waiting.
 *
 * @return true if a frame was handed over; false if none was ready or the
 *         wait was stopped.
 */
bool
vm_display_publish(vm_display *display, const uint32_t *stop);

/**
 * @brief Draw the next guest frame over a clear colour on the TV and GamePad.
 *
 * Presenting thread. Takes the oldest handed-over frame, if any, uploads it
 * and returns its slot. With no new frame, picture or colour the screens keep
 * the last drawing, renewed every ::VM_DISPLAY_REDRAW_INTERVAL refreshes: the
 * guest runs on the same core and needs the time. Uploading keeps the
 * textures the renderer already holds and uploads the new ones into the
 * free space the replaced images leave. Waits for vsync through
 * WHBGfxFinishRender() or, with nothing drawn, GX2WaitForVsync(), and counts
 * the refresh in `presented`.
 *
 * @param display Display from vm_display_init().
 * @param rgb     Clear colour, each component 0..1.
 */
void
vm_display_present(vm_display *display, const float rgb[3]);

/**
 * @brief Where the guest's screen is on the GamePad, in its 854x480 pixels.
 *
 * Presenting thread. The screen is what a Wii would show, without the rows
 * of the EFB the guest does not copy to its XFB.
 *
 * @param display      Display from vm_display_init().
 * @param[out] picture Receives the rectangle.
 *
 * @return false when nothing has been shown yet.
 */
bool
vm_display_gamepad_picture(const vm_display *display, vm_rect *picture);

/**
 * @brief Summarize the GX traffic in one line ending in a newline.
 *
 * Guest thread (it reads the device's counters).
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
