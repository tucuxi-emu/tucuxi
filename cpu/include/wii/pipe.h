/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file pipe.h
 * @brief Direct path for guest writes to the GX write-gather pipe.
 *
 * A game feeds the GPU through one address, so those writes are too frequent
 * to route through MMIO dispatch one by one. The device that owns the capture
 * buffer describes it with a ::wii_pipe and registers that in
 * ::wii_memory.pipe; a pipe write then appends to the buffer from wherever it
 * is recognised (@ref wii_mem_write and the recompiler's store helpers).
 * With none registered, pipe writes go to the MMIO hook as any other.
 *
 * The result must be the same either way: this mirrors what gxToGx2's
 * gx_mmio() does with a pipe write, without cpu/ depending on gxToGx2.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "wii/memory.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Guest address of the write-gather pipe. */
#define WII_PIPE_BASE 0xCC008000u
/** @brief Bytes of address space that all feed the one pipe. */
#define WII_PIPE_SIZE 0x40u

/**
 * @brief Where pipe bytes go: where to write, how much room, how to commit.
 *
 * Every member points into the owner's capture state and is read again on each
 * write, so the owner may drain the buffer, reset it or swap it for another
 * between guest writes. All accesses are from the thread that runs the guest;
 * an owner that hands bytes to another core must order that itself.
 */
typedef struct wii_pipe
{
   uint8_t *const *bytes;    /**< The buffer; NULL in it loses every write. */
   const uint32_t *capacity; /**< Its size in bytes. */
   uint32_t *length;         /**< Bytes used; advancing it commits a write. */
   uint32_t *write_count;    /**< Counts the accepted four-byte writes. */
   uint32_t *lost_bytes;     /**< Counts the bytes that did not fit. */
   uint32_t *slot_mask;      /**< Bit n is set by a write to word n of the pipe. */
   /** Called when a write does not fit, to empty the buffer; may be NULL. If
    *  there is still no room afterwards the write is lost. */
   void (*make_room)(void *user);
   void *user;               /**< Passed to @ref make_room. */
} wii_pipe;

/** @brief Whether a write to @p address goes to a registered pipe. */
static inline bool
wii_pipe_claims(const wii_memory *memory, uint32_t address)
{
   return address - WII_PIPE_BASE < WII_PIPE_SIZE && memory->pipe != NULL;
}

/**
 * @brief Append a guest write to the pipe.
 *
 * The low @p size bytes of @p value are appended, most significant first, at
 * any pipe address. A write that does not fit is dropped whole, counted as
 * lost and still succeeds, so the guest runs on.
 *
 * @param memory  Guest address space.
 * @param address Guest address.
 * @param size    Access size in bytes (1, 2 or 4).
 * @param value   Value in host order.
 *
 * @return false if the write is not the pipe's (another address or size, or no
 *         pipe registered); the caller then handles it as any other write.
 */
static inline bool
wii_pipe_write(const wii_memory *memory, uint32_t address, unsigned size, uint32_t value)
{
   if (!wii_pipe_claims(memory, address) || (size != 1 && size != 2 && size != 4)) {
      return false;
   }
   const wii_pipe *pipe = memory->pipe;

   *pipe->slot_mask |= 1u << ((address - WII_PIPE_BASE) / 4u);
   if (pipe->make_room != NULL && *pipe->capacity - *pipe->length < size) {
      pipe->make_room(pipe->user);
   }
   uint8_t *bytes = *pipe->bytes;
   const uint32_t length = *pipe->length;
   const uint32_t capacity = *pipe->capacity;
   if (bytes == NULL || length > capacity || capacity - length < size) {
      *pipe->lost_bytes += size;
      return true;
   }
   wii_mem_store_be(bytes + length, size, value);
   *pipe->length = length + size;
   if (size == 4) {
      (*pipe->write_count)++;
   }
   return true;
}

#ifdef __cplusplus
}
#endif
