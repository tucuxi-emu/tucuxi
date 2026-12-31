/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file frame_dump.h
 * @brief How one frame is drawn, step by step, in a file on the SD card.
 *
 * For finding out why a picture is wrong or slow. Asked for once, it takes the
 * next frame that the guest draws from its first command on:
 *
 * - the guest's side keeps the GX commands with the time each draw took to
 *   decode (gx/command_log.h), and decodes every texture again, timed;
 * - the presenting side uploads the frame as usual, then draws it whole, three
 *   times, for the true times, and then one draw at a time: into the offscreen
 *   EFB for copies to textures, on the GamePad and on the TV. After each step
 *   it waits for the graphics chip and keeps what changed in the picture.
 *
 * Nothing of this is shown: the screens keep the picture before it. The file is
 * a gx/dump.h one, `frame-NN.tfd` in the session's folder (vm/session.h).
 * `tools/frame_dump.py` turns it into a page to look at.
 *
 * The drawing is split over many calls of vm_display_present(), so the HOME
 * Menu works meanwhile. It takes the screens' buffers away, so every part
 * starts by drawing what came before it again. The guest waits, since the frame
 * keeps its slot.
 *
 * Until a frame is asked for the only cost is the memory of the logs, and only
 * with the setting on.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include <coreinit/messagequeue.h>
#include <coreinit/time.h>
#include <gx2/surface.h>

#include "gx/command_log.h"
#include "gx/dump.h"
#include "gx/frame_textures.h"
#include "wii/gpu.h"

/** @brief Bytes of GX commands a dump can hold. */
#define VM_FRAME_DUMP_COMMANDS (4u * 1024u * 1024u)
/** @brief Draws and lists it can hold the time of. */
#define VM_FRAME_DUMP_TIMES 65536u
/** @brief Most bytes of one file; then pictures are left out. */
#define VM_FRAME_DUMP_LIMIT (192ull * 1024u * 1024u)
/** @brief Milliseconds of work in one call of vm_display_present(). */
#define VM_FRAME_DUMP_SLICE_MS 250u
/** @brief Most milliseconds to wait for the frame's shaders. */
#define VM_FRAME_DUMP_SHADER_WAIT_MS 5000u

struct vm_display;
struct vm_display_slot;

/** @brief A texture as the guest has it. */
typedef struct vm_frame_dump_texture
{
   uint8_t *texels; /**< RGBA8, all levels, or NULL. */
   OSTime ticks;    /**< Time to decode it. */
} vm_frame_dump_texture;

/** @brief Copies of a surface of the graphics chip that the CPU can read. */
typedef struct vm_frame_dump_readback
{
   GX2Surface surface;
   uint8_t *memory[2]; /**< The last copy and the one before it. */
   unsigned now;       /**< Index of the last. */
} vm_frame_dump_readback;

/** @brief The dump. All zero until vm_frame_dump_init(). */
typedef struct vm_frame_dump
{
   bool ready;       /**< vm_frame_dump_init() worked. */
   uint32_t state;   /**< Who has it (atomic); see frame_dump.c. */
   gx_command_log logs[2];
   /* The guest's thread, until the frame is handed over: */
   const gx_command_log *log;
   vm_frame_dump_texture textures[GX_FRAME_MAX_TEXTURES];
   OSTime wait_ticks;     /**< Waiting for a free slot. */
   OSTime exchange_ticks; /**< Handing the frame over. */
   OSTime texture_ticks;  /**< The usual texture work. */
   /* The presenting thread: */
   bool busy;             /**< A frame is being dumped. */
   unsigned stage;        /**< What it is at; see frame_dump.c. */
   OSMessage message;     /**< The frame's slot, held. */
   float rgb[3];          /**< Background colour. */
   FILE *file;
   char name[32];         /**< Name of the last file, "" if none. */
   uint32_t finished;     /**< Files completed. */
   void *file_buffer;
   gx_dump dump;
   void *packer;          /**< zlib's state, or NULL. */
   uint32_t *rows;        /**< The part of a picture being written. */
   vm_frame_dump_readback readback;
   OSTime started;
   OSTime step_start;
   uint32_t step;         /**< Step of the screen being drawn. */
   uint32_t steps;        /**< Of all of them. */
   uint32_t next_draw;    /**< Next draw of the screen being drawn. */
} vm_frame_dump;

/**
 * @brief Reserve the logs and connect them to the GX device.
 *
 * Before the guest's thread and the GX worker start.
 *
 * @return false without memory: no frame can be dumped.
 */
bool
vm_frame_dump_init(vm_frame_dump *dump, wii_gpu *gpu);

/**
 * @brief Dump the next frame. Presenting thread.
 *
 * @return false if it cannot, or is at one already.
 */
bool
vm_frame_dump_request(vm_frame_dump *dump, wii_gpu *gpu);

/**
 * @brief Take the frame just published if it is the one to dump.
 *
 * Guest thread, with the GX worker idle and before the frame is exchanged
 * (vm_display_publish()).
 *
 * @return true if it is: call vm_frame_dump_collect() when its textures are
 *         built, and mark its slot.
 */
bool
vm_frame_dump_take(vm_frame_dump *dump, wii_gpu *gpu);

/** @brief Decode the frame's textures for the dump. Guest thread. */
void
vm_frame_dump_collect(vm_frame_dump *dump, const gx_frame_textures *textures,
                      const gx_frame_builder *builder);

/**
 * @brief Begin with a frame that was uploaded, but not drawn yet.
 *
 * @param display      The display; its slot stays with the dump.
 * @param message      The slot's message, sent back when the dump is complete.
 * @param upload_ticks Time gx2_renderer_upload() took.
 */
void
vm_frame_dump_begin(struct vm_display *display, const OSMessage *message, const float rgb[3],
                    OSTime upload_ticks);

/** @brief Dump a program's own picture (the XFB), if a dump is wanted. */
void
vm_frame_dump_xfb(struct vm_display *display, const uint8_t *pixels, uint32_t width,
                  uint32_t height);

/** @brief Do the next part, while `busy`. Presenting thread. */
void
vm_frame_dump_continue(struct vm_display *display);

/** @brief Close the file and free everything. The guest's thread has ended. */
void
vm_frame_dump_free(vm_frame_dump *dump);
