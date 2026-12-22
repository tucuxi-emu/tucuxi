/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file codegen.h
 * @brief The Wii U codegen area for generated PowerPC code.
 *
 * @defgroup vm_codegen Codegen area
 * @{
 *
 * `codegen_probe` confirmed on retail hardware (2026-12-14) that an Aroma app
 * gets a 32 MiB codegen area at `0x01800000`, owned by the core the app runs
 * on, and that the area executes code after an explicit switch to writable,
 * a copy, a switch back to executable and an instruction-cache invalidate.
 * `OSCodegenCopy` returned false on that console, so this wrapper uses the
 * working path.
 *
 * The area starts before the app's own `.text` at `0x02000000`. Callers pass
 * a `limit` so a code cache cannot grow into it by accident; the probe uses
 * a small block.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Written ranges remembered one by one; more merge into one. */
#define VM_CODEGEN_RANGES 32u

/** @brief A writable-then-executable code area. */
typedef struct vm_codegen
{
   /** Base of the area, or NULL when codegen is unavailable. */
   uint8_t *base;
   /** Usable size in bytes (at most the requested limit). */
   uint32_t size;
   /** Bytes handed out by @ref vm_codegen_alloc. */
   uint32_t used;
   /** True between initialisation and @ref vm_codegen_seal. */
   bool writable;
   /** Ranges (offsets) written since the area was last executable. */
   struct { uint32_t start; uint32_t end; } dirty[VM_CODEGEN_RANGES];
   /** Number of entries in ::dirty. */
   uint32_t dirty_count;
} vm_codegen;

/**
 * @brief Obtain the codegen area and make it writable.
 *
 * @param codegen Object to initialise.
 * @param limit   Maximum bytes this caller will use; the area is capped to it.
 *
 * @return true if an area of at least @p limit is available and writable.
 */
bool
vm_codegen_init(vm_codegen *codegen, uint32_t limit);

/**
 * @brief Allocate aligned space inside the code area.
 *
 * @param codegen   Initialised codegen object.
 * @param bytes     Bytes to allocate.
 * @param alignment Required alignment in bytes; a power of two.
 *
 * @return The allocation, or NULL if the area is sealed full or the request
 *         does not fit.
 */
void *
vm_codegen_alloc(vm_codegen *codegen, size_t bytes, size_t alignment);

/**
 * @brief Note a change to code allocated earlier (a patched branch).
 *
 * @ref vm_codegen_alloc notes what it hands out; anything else written must
 * be noted here, or the CPU may keep running the old instructions.
 *
 * @param codegen Writable codegen object.
 * @param code    First byte changed, inside the area.
 * @param bytes   Number of bytes changed.
 */
void
vm_codegen_dirty(vm_codegen *codegen, const void *code, size_t bytes);

/**
 * @brief Forget every allocation, so the area is reused from its start.
 * The caller must not run code from the area again until it has rewritten
 * it; the next @ref vm_codegen_close flushes and invalidates what was written.
 * @param codegen Initialised codegen object.
 */
void
vm_codegen_reset(vm_codegen *codegen);

/**
 * @brief Switch the area back to writable so another block can be added.
 *
 * The caller must not be executing code from the area at this point; the
 * dispatcher only switches between block calls.
 *
 * @param codegen Initialised codegen object.
 *
 * @return true if the area is writable.
 */
bool
vm_codegen_open(vm_codegen *codegen);

/**
 * @brief Flush the written code and switch the area to executable.
 *
 * Only what was written since the last close is flushed and invalidated: the
 * whole area takes longer with every block compiled, and evicts the code
 * that is running from the caches.
 *
 * @param codegen Initialised codegen object.
 *
 * @return true if the mode switch succeeded.
 */
bool
vm_codegen_close(vm_codegen *codegen);

/**
 * @brief Flush the written code and switch the area to executable.
 *
 * This is @ref vm_codegen_close; it is kept as the one-shot name the probes
 * use.
 *
 * @param codegen Initialised codegen object.
 *
 * @return true if the mode switch succeeded.
 */
bool
vm_codegen_seal(vm_codegen *codegen);

/**
 * @brief Give the area back writable, as the system hands it to the next
 *        program, and forget it.
 *
 * Call once nothing runs from the area any more, from the codegen core (the
 * app's main core). codegen_probe leaves the area writable on purpose;
 * exiting with it executable is the suspect for the console freezing when
 * vm_test exits with the recompiler. Safe on a cleared or failed object.
 *
 * @param codegen Codegen object; cleared afterwards.
 *
 * @return true if the area ended writable, or there was none.
 */
bool
vm_codegen_release(vm_codegen *codegen);

#ifdef __cplusplus
}
#endif

/** @} */
