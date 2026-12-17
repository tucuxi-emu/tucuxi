/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file vi.h
 * @brief Video interface: retrace interrupts and the external framebuffer.
 *
 * @defgroup wii_vi Video interface
 * @{
 *
 * The VI scans the external framebuffer (XFB, YUY2 in guest memory) out to
 * the TV and raises display interrupts at programmed beam positions. libogc
 * waits for those interrupts in `VIDEO_WaitVSync`, and programs that print
 * through its console draw only into the XFB, so both are needed before
 * simple homebrew shows anything.
 *
 * Registers are 16 bits wide at 0xCC002000 (32-bit accesses cover two).
 * The beam position follows the timebase: a frame is two fields at 60 Hz,
 * or 50 Hz when the vertical timing describes a 625-line picture, and its
 * length in half-lines comes from the guest's VTR, VTO and VTE registers as
 * on hardware. Unset or implausible timing falls back to NTSC. Display
 * interrupt n fires when the vertical position reaches its VCT (the
 * horizontal count is not modelled) and stays pending, as PI cause bit 8,
 * until the guest clears it.
 *
 * @ref wii_vi_picture describes what the VI would scan out. It refuses
 * configurations this model does not handle (3D, an empty or oversized
 * picture), so the presenter can keep its last good image; that is the
 * fallback, not a partial decode.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "wii/irq.h"
#include "wii/memory.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief First VI register. */
#define WII_VI_BASE 0xCC002000u
/** @brief Bytes of VI register space. */
#define WII_VI_SIZE 0x100u
/** @brief PI cause bit for VI display interrupts. */
#define WII_IRQ_PI_VI (1u << 8)
/** @brief Timebase ticks per second (the CPU's TB runs at bus clock / 4). */
#define WII_VI_TB_HZ 60750000u
/** @brief Widest picture @ref wii_vi_picture accepts. */
#define WII_VI_MAX_WIDTH 720u
/** @brief Tallest picture @ref wii_vi_picture accepts. */
#define WII_VI_MAX_HEIGHT 576u

/** @brief Video interface state. */
typedef struct wii_vi
{
   /** Register file, indexed by (offset / 2). */
   uint16_t regs[WII_VI_SIZE / 2u];
   /** Hollywood GPIO registers at 0xCD8000C0 (32-bit). */
   uint32_t gpio[16];
   /** Interrupt controller; not owned. */
   wii_irq *irq;
   /** The CPU's timebase; not owned. */
   const uint64_t *tb;
   /** Timebase at the start of frame 0 of the current timing. */
   uint64_t anchor;
   /** Timebase ticks per frame (two fields). */
   uint64_t frame_ticks;
   /** Half-lines per frame. */
   uint32_t halflines;
   /** Display interrupts before this timebase have been raised. */
   uint64_t cursor;
   /** Timebase of the next display interrupt; nothing to do before it. */
   uint64_t next_event;
   /** Display interrupts raised (all four lines). */
   uint32_t interrupts;
   /** Frames started since the VI was enabled (DI-independent). */
   uint32_t frames;
} wii_vi;

/** @brief A picture the VI scans out, in guest terms. */
typedef struct wii_vi_picture
{
   /** Guest address of the first line of the top field. */
   uint32_t top;
   /** Guest address of the first line of the bottom field. */
   uint32_t bottom;
   /** Bytes from one line of a field to its next line. */
   uint32_t stride;
   /** Pixels skipped at the start of each line (XOF). */
   uint32_t x_offset;
   /** Frame width in pixels (even). */
   uint32_t width;
   /** Frame height in lines. */
   uint32_t height;
   /** Lines alternate between the fields (top, bottom, top, ...). */
   bool interlaced;
   /** 50 Hz timing. */
   bool pal;
} wii_vi_picture;

/** @brief Where a picture lands on a target, from @ref wii_vi_fit. */
typedef struct wii_vi_rect
{
   uint32_t x;
   uint32_t y;
   uint32_t width;
   uint32_t height;
   /** Whole-number scale factor; 0 when the picture had to shrink. */
   uint32_t scale;
} wii_vi_rect;

/**
 * @brief Reset the VI.
 *
 * @param vi  VI to initialise.
 * @param irq Interrupt controller for PI cause bit 8; may be NULL.
 * @param tb  The CPU's timebase (`&cpu->tb`); must outlive the VI.
 */
void
wii_vi_init(wii_vi *vi, wii_irq *irq, const uint64_t *tb);

/**
 * @brief Raise the display interrupts the beam has reached.
 *
 * Cheap when nothing is due (one compare), so it can run every instruction.
 */
void
wii_vi_tick(wii_vi *vi);

/**
 * @brief The timebase of the next display interrupt, for idle skipping.
 *
 * Shaped as the idle hook of wii_cpu_set_idle() (pass the VI as context).
 * Returns UINT64_MAX when the VI is disabled or has no interrupt line set,
 * and a value at or before the current timebase when wii_vi_tick() has yet
 * to recompute it (after a register write), so nothing is skipped then.
 *
 * @param ctx The ::wii_vi.
 */
uint64_t
wii_vi_next_event(void *ctx);

/**
 * @brief MMIO hook for 0xCC002000-0xCC0020FF (`wii_mmio_fn` signature).
 *
 * @return true for an address in the VI range with a 2- or 4-byte access.
 */
bool
wii_vi_mmio(void *ctx, uint32_t address, unsigned size, bool write,
            uint32_t *value);

/**
 * @brief Describe the picture the VI is scanning out.
 *
 * @return false when the VI is disabled or the configuration is not
 *         handled (3D, empty, larger than WII_VI_MAX_WIDTH x
 *         WII_VI_MAX_HEIGHT); the caller keeps its previous image.
 */
bool
wii_vi_picture_get(const wii_vi *vi, wii_vi_picture *picture);

/**
 * @brief Convert a picture's YUY2 pixels to RGBA8 (bytes R, G, B, A).
 *
 * Integer BT.601 (limited range) through lookup tables; each pair of pixels
 * shares its U and V. Lines that are not mapped in guest memory are black.
 *
 * @param memory  Guest memory.
 * @param picture From @ref wii_vi_picture_get.
 * @param[out] rgba Receives `picture->height` lines of `picture->width`
 *                  pixels.
 * @param pitch   Bytes from one output line to the next.
 */
void
wii_vi_convert(wii_memory *memory, const wii_vi_picture *picture,
               uint8_t *rgba, size_t pitch);

/**
 * @brief Place a picture on a target at the largest whole-number scale.
 *
 * Centred. When the picture is larger than the target, the fallback is an
 * aspect-preserving shrink (::wii_vi_rect.scale is 0).
 *
 * @return false for an empty picture or target.
 */
bool
wii_vi_fit(uint32_t src_width, uint32_t src_height, uint32_t dst_width,
           uint32_t dst_height, wii_vi_rect *rect);

/**
 * @brief Copy an RGBA8 picture into @p rect of an RGBA8 target.
 *
 * Integer scales repeat pixels and lines; a shrink samples the nearest
 * pixel with 16.16 fixed-point steps. Only the rectangle is written.
 */
void
wii_vi_blit(const uint8_t *src, uint32_t src_width, uint32_t src_height,
            size_t src_pitch, uint8_t *dst, size_t dst_pitch,
            const wii_vi_rect *rect);

#ifdef __cplusplus
}
#endif

/** @} */
