/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief The guest-visible GX device: command capture, pixel engine
 *        interrupts and frame collection.
 *
 * `wii_gpu` ties the gxToGx2 pieces to the VM. It takes the guest's
 * write-gather pipe writes, decodes them (following display lists into guest
 * memory), builds clip-space frames for a GX2 renderer, and models the pixel
 * engine (PE) interrupts libogc and games wait on:
 *
 * - draw done (BP 0x45 bit 1) raises PE finish, PI cause bit 10;
 * - a draw sync token (BP 0x48) latches the token and raises PE token, PI
 *   cause bit 9;
 * - writing bit 3 or bit 2 of the PE interrupt status register acknowledges
 *   finish or token and drops the PI cause.
 *
 * Indexed vertex attributes are resolved from the CP arrays in guest RAM, and
 * every BP load also updates the builder's BP shadow (`builder.bp`), which
 * holds the texture, TEV and blend state of the current draw.
 *
 * A frame ends at a copy to the external framebuffer (BP 0x52 with the
 * copy-to-XFB bit), and not at draw done, which a guest may wait for several
 * times in one picture. A copy with no draws does not produce an empty frame.
 *
 * Decoding can run on a second thread (ADR 0016): wii_gpu_worker_attach()
 * turns that on, the caller's thread then loops on wii_gpu_worker_step().
 * Every function is for the guest's thread (the one that runs the MMIO hook)
 * unless it says otherwise. The worker owns the decoder, the builder, the
 * frames, TMEM and the counts; read them only after wii_gpu_sync(), and only
 * until the guest runs again.
 *
 * Only built together with gxToGx2 (WII_HAVE_GXTOGX2).
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "gx/capture.h"
#include "gx/command_log.h"
#include "gx/draw.h"
#include "gx/ring.h"
#include "wii/irq.h"
#include "wii/memory.h"
#include "wii/pipe.h"

/** PI cause bit for the pixel engine token interrupt. */
#define WII_GPU_PI_PE_TOKEN (1u << 9)
/** PI cause bit for the pixel engine finish interrupt. */
#define WII_GPU_PI_PE_FINISH (1u << 10)

/** Pixel engine register block. */
#define WII_PE_BASE 0xCC001000u
#define WII_PE_SIZE 0x100u
/** PE interrupt status/control: 0 token enable, 1 finish enable,
 *  2 token and 3 finish: write 1 to acknowledge, always read as 0. */
#define WII_PE_INTERRUPT_STATUS 0xCC00100Au
/** PE draw sync token (16 bits). */
#define WII_PE_TOKEN 0xCC00100Eu

/** Command processor registers that say which FIFO the GPU reads. */
#define WII_CP_BASE 0xCC000000u
#define WII_CP_SIZE 0x40u

/** Captured bytes handed to the worker at once, at the latest. */
#define WII_GPU_HANDOFF_BYTES 32768u
/** Services a smaller capture may wait for more before it is handed over. */
#define WII_GPU_HANDOFF_TICKS 32u
/** Most bytes one wii_gpu_worker_step() takes. */
#define WII_GPU_WORKER_CHUNK 16384u

/** How the guest's thread reaches the worker's. Both are called on the
 *  guest's thread only. */
typedef struct wii_gpu_worker_hooks
{
   /** Bytes were handed over: the worker must not sleep on them. */
   void (*wake)(void *user);
   /** Return once the worker may have made progress since the caller last
    *  looked; returning early is allowed. */
   void (*wait)(void *user);
   void *user; /**< Passed to both. */
} wii_gpu_worker_hooks;

/** The hand-over between the two threads. */
typedef struct wii_gpu_worker
{
   bool attached;             /**< Decoding is on another thread. */
   wii_gpu_worker_hooks hooks;
   gx_ring ring;              /**< Bytes on their way to the worker. */
   gx_fifo_capture staging;   /**< Worker: bytes being decoded. */
   /* Written by the worker, read by the guest's thread (atomics). */
   uint32_t finish_events;    /**< Draw-done writes decoded. */
   uint32_t token_events;     /**< Token interrupt writes decoded. */
   uint32_t token;            /**< Last draw sync token decoded. */
   uint32_t status;           /**< ::gx_fifo_status of the last drain. */
   /* The guest's thread's own. */
   uint32_t finish_seen;      /**< finish_events already raised. */
   uint32_t token_seen;       /**< token_events already raised. */
   uint32_t retraces;         /**< Count last given to wii_gpu_retrace(). */
   uint32_t held_services;    /**< Services since bytes were held back. */
   uint64_t bytes;            /**< Bytes handed over. */
   uint32_t services;         /**< wii_gpu_service() calls with a worker. */
   uint32_t hand_overs;       /**< Times bytes were handed over, each a wake. */
   uint32_t room_waits;       /**< Waits for room in the ring. */
   uint32_t sync_waits;       /**< Syncs that found the worker busy. */
} wii_gpu_worker;

/** Display copies remembered: enough for a program that flips three XFBs. */
#define WII_GPU_XFB_COPIES 4u

/** An external framebuffer the GPU copied a picture to. The copy itself is
 *  not done: the memory keeps what the program last wrote there. */
typedef struct wii_gpu_xfb_copy
{
   uint32_t address; /**< Physical address of the first line. */
   uint32_t stride;  /**< Bytes from line to line. */
   uint32_t width;   /**< Bytes used of each line. */
   uint32_t lines;   /**< Lines; 0 for an unused entry. */
   uint32_t check;   /**< Checksum of the memory at the copy. */
} wii_gpu_xfb_copy;

/** Bytes the pipe collects before it writes them to memory. */
#define WII_GPU_BURST 32u

/**
 * The FIFO registers. While the pipe is linked to the GPU, as it nearly always
 * is, its bytes are captured and decoded, and the FIFO in guest memory stays
 * empty. A program that unlinks them writes to a buffer of its own: a display
 * list it records (GXBeginDisplayList, GX_BeginDispList), or a FIFO it gives
 * the GPU later.
 */
typedef struct wii_gpu_fifo
{
   uint32_t base;       /**< PI: first byte of the buffer the pipe writes. */
   uint32_t end;        /**< PI: its last burst. */
   uint32_t write;      /**< PI: where the next burst goes. */
   bool wrapped;        /**< PI: the write pointer went back to the base. */
   bool given;          /**< The program has set a buffer. */
   bool recording;      /**< Pipe bytes go to the buffer, not to the GPU. */
   uint16_t cp[WII_CP_SIZE / 2u]; /**< CP registers as last written. */
   gx_fifo_capture held;          /**< Recorded bytes not yet in memory. */
   uint8_t held_bytes[WII_GPU_BURST * 8u]; /**< Storage of @ref held. */
   uint32_t recorded;   /**< Bytes written to guest memory. */
   uint32_t read_back;  /**< Bytes of it the GPU was given as a FIFO. */
} wii_gpu_fifo;

typedef struct wii_gpu
{
   wii_memory *memory;   /**< Guest memory, for display lists. */
   wii_irq *irq;         /**< PI interrupt controller. */
   gx_fifo_capture capture;
   wii_pipe pipe;        /**< Where pipe writes go, as the direct path sees it. */
   wii_gpu_fifo fifo;
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   gx_trace counts;      /**< Command counts since init. */
   gx_frame *frames[2];  /**< Caller-provided frames: building, completed. */
   unsigned building;    /**< Index of the frame being built. */
   bool frame_ready;     /**< The completed frame has not been taken yet. */
   bool frame_shown;     /**< And it was the last one at a retrace. */
   uint32_t frames_completed;
   uint32_t dropped_draws; /**< gx_frame.dropped_draws of all completed frames. */
   uint32_t frames_published; /**< frames_completed, for wii_gpu_frames(). */
   uint32_t lists_missing; /**< Display lists outside guest memory. */
   wii_gpu_xfb_copy xfb_copies[WII_GPU_XFB_COPIES]; /**< Worker's while it runs. */
   uint32_t xfb_next;    /**< Entry the next new address takes. */
   bool xfb_cleared;     /**< The last display copy cleared the EFB. */
   uint16_t pe_control;  /**< PE interrupt enables (bits 0-1). */
   uint16_t pe_pending;  /**< PE pending interrupts (bits 2-3). */
   uint16_t pe_token;    /**< Last draw sync token. */
   /** The palette half of TMEM: TLUT loads copy guest palettes here, and
    *  colour-indexed textures read them (gx_frame_builder_decode_texture()). */
   uint8_t tmem[GX_TMEM_TLUT_SIZE];
   wii_gpu_worker worker; /**< Unused while decoding is synchronous. */
   /** Two for the frame dump, in step with `frames`, or NULL. */
   gx_command_log *logs;
   uint64_t (*log_clock)(void);
   uint32_t log_wanted;  /**< Log from the next frame on (atomic). */
   bool logging;         /**< Commands are being logged. */
} wii_gpu;

/**
 * Initialize the device.
 *
 * @param gpu              Device state.
 * @param memory           Guest memory (display lists are read from it).
 * @param irq              PI interrupt controller.
 * @param capture_buffer   Storage for undecoded pipe bytes.
 * @param capture_capacity Size of @p capture_buffer.
 * @param frames           Two frames: one being built, one completed.
 *
 * @return false for NULL arguments.
 */
bool
wii_gpu_init(wii_gpu *gpu, wii_memory *memory, wii_irq *irq,
             uint8_t *capture_buffer, uint32_t capture_capacity, gx_frame frames[2]);

/**
 * Let pipe writes append to the capture directly (wii/pipe.h), skipping MMIO
 * dispatch. Call it where wii_gpu_mmio() is attached as the Broadway hook;
 * the result of every write is the same.
 *
 * @param gpu Initialized device; it must outlive its guest memory's use.
 */
void
wii_gpu_attach_pipe(wii_gpu *gpu);

/**
 * Whether the picture the VI scans out is one the GPU drew. Such a picture is
 * only in the frame, never in guest memory, so a host must keep showing the
 * frame. False once the program has written to that memory after the copy (a
 * console printing over it), or if the last copy there was of an empty screen.
 *
 * Waits for an attached worker; call it on the guest's thread.
 *
 * @param gpu     Device state.
 * @param address Guest address of the picture's first line (either field).
 */
bool
wii_gpu_owns_xfb(wii_gpu *gpu, uint32_t address);

/**
 * Broadway MMIO hook for the write-gather pipe, its FIFO registers, the
 * command processor and the pixel engine. Matches ::wii_mmio_fn; returns false for other addresses.
 */
bool
wii_gpu_mmio(void *ctx, uint32_t address, unsigned size, bool write, uint32_t *value);

/**
 * Decode everything captured so far and deliver the resulting interrupts.
 * Call it regularly from the VM tick.
 *
 * With a worker attached, this instead hands over the captured bytes once
 * there are enough of them or they have waited, and raises the interrupts
 * the worker has reported so far.
 *
 * @return The decode status of this drain (the worker's latest).
 */
gx_fifo_status
wii_gpu_service(wii_gpu *gpu);

/**
 * Whether wii_gpu_service() has anything to do: captured bytes, or an
 * interrupt the worker has reported since. For a tick that runs very often.
 */
static inline bool
wii_gpu_service_due(const wii_gpu *gpu)
{
   const wii_gpu_worker *worker = &gpu->worker;

   return gpu->capture.length != 0 ||
          (worker->attached &&
           (__atomic_load_n(&worker->finish_events, __ATOMIC_RELAXED) !=
               worker->finish_seen ||
            __atomic_load_n(&worker->token_events, __ATOMIC_RELAXED) !=
               worker->token_seen));
}

/**
 * Move decoding to another thread. Call before that thread starts.
 *
 * @param gpu          Initialized device with no worker.
 * @param ring         Storage for bytes on their way to the worker.
 * @param ring_size    Its size, a power of two.
 * @param staging      Storage for bytes being decoded; make it at least the
 *                     capture's size, which bounds the longest command.
 * @param staging_size Its size.
 * @param hooks        How to wake and wait for the worker; both set.
 *
 * @return false for invalid arguments; decoding then stays synchronous.
 */
bool
wii_gpu_worker_attach(wii_gpu *gpu, uint8_t *ring, uint32_t ring_size, uint8_t *staging,
                      uint32_t staging_size, const wii_gpu_worker_hooks *hooks);

/**
 * Worker thread: decode what has arrived, at most ::WII_GPU_WORKER_CHUNK
 * bytes of it.
 *
 * @return false when there was nothing to do: the thread may sleep until
 *         woken. After true it must signal whatever wakes the wait hook.
 */
bool
wii_gpu_worker_step(wii_gpu *gpu);

/**
 * Go back to synchronous decoding. Call after the worker thread has finished
 * (been joined). Decodes what it left and keeps a partial command for
 * wii_gpu_service().
 */
void
wii_gpu_worker_detach(wii_gpu *gpu);

/**
 * Hand over everything captured, wait until the worker has decoded it and
 * raise its interrupts. Afterwards the worker is idle until the guest writes
 * again. Without a worker it is wii_gpu_service().
 *
 * @return true if a worker reported a pixel engine event this call raised.
 */
bool
wii_gpu_sync(wii_gpu *gpu);

/**
 * Note the VI's retrace interrupt count, and sync when it has moved: a guest
 * may reuse vertex memory after waiting for the retrace. The frame completed
 * last is then the one on the screen (wii_gpu_take_shown_frame()).
 */
void
wii_gpu_retrace(wii_gpu *gpu, uint32_t retraces);

/** frames_completed, safe to read while the worker runs. */
uint32_t
wii_gpu_frames(const wii_gpu *gpu);

/** Pipe bytes refused or dropped. Sync first with a worker attached. */
uint32_t
wii_gpu_lost_bytes(const wii_gpu *gpu);

/**
 * Give the device room to log the commands of a frame (gx/command_log.h).
 * Call it before the guest and a worker run.
 *
 * @param logs  Two initialized logs, which must outlive the device's use.
 * @param clock Any clock that only goes up.
 */
void
wii_gpu_set_logs(wii_gpu *gpu, gx_command_log logs[2], uint64_t (*clock)(void));

/** Log commands from the start of the next frame, until a logged frame is
 *  taken. Any thread. Does nothing without wii_gpu_set_logs(). */
void
wii_gpu_want_log(wii_gpu *gpu);

/**
 * The log of the frame just taken, if it has all of it. Logging then ends, and
 * the log stays as it is until wii_gpu_want_log(). The guest's thread, with
 * the worker idle, before wii_gpu_exchange_frame().
 *
 * @return NULL if the frame began before the log did, or none was wanted.
 */
const gx_command_log *
wii_gpu_take_log(wii_gpu *gpu);

/**
 * Take the most recently completed frame, if there is one not taken yet.
 * The frame stays valid until the next frame completes.
 */
const gx_frame *
wii_gpu_take_frame(wii_gpu *gpu);

/**
 * Take the completed frame if the screen gets to show it.
 *
 * A picture replaced before the next retrace is never seen on a Wii. GRRLIB
 * relies on that: it copies an off-screen picture to the XFB only to clear
 * the EFB, and copies the real one over it. So a frame is held until
 * wii_gpu_retrace() has seen a retrace with no later frame.
 *
 * @param gpu      GPU; with a worker, after wii_gpu_sync().
 * @param retraces Whether retraces are reported; if not, nothing is held.
 *
 * @return as wii_gpu_take_frame(), and NULL for a frame still held.
 */
const gx_frame *
wii_gpu_take_shown_frame(wii_gpu *gpu, bool retraces);

/**
 * Keep the frame just taken, giving another one in its place: how a frame is
 * handed to another thread without a copy.
 *
 * @param gpu   GPU whose completed frame was taken and with no frame completed
 *              since; with a worker, after wii_gpu_sync().
 * @param empty Frame nobody uses any more. It is cleared.
 *
 * @return the taken frame, now the caller's.
 */
gx_frame *
wii_gpu_exchange_frame(wii_gpu *gpu, gx_frame *empty);

/** The most recently completed frame, taken or not; NULL before the first.
 *  Empty after wii_gpu_exchange_frame(). */
const gx_frame *
wii_gpu_last_frame(const wii_gpu *gpu);

/** The frame still being built (draws since the last boundary). */
const gx_frame *
wii_gpu_pending_frame(const wii_gpu *gpu);
