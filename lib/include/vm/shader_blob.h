/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file shader_blob.h
 * @brief A compiled pixel shader as bytes, for the shader store.
 *
 * A GX2PixelShader is registers plus pointers: the program, and tables of
 * uniform blocks, uniform variables, initial values, loop variables and
 * sampler variables with their names. A blob flattens all of it so the
 * shader store (gx/shader_store.h) can keep it on the SD card, and
 * vm_shader_blob_read() rebuilds a shader from it.
 *
 * Every shader the compile thread produces goes through a blob (CafeGLSL's
 * shader is written, freed, and read back), so all shaders in the table
 * have one owner and one free function, and what the store holds is
 * exactly what draws.
 *
 * Layout (big-endian, the Wii U's order; written and read on the console):
 * magic 'TXPS', VM_SHADER_BLOB_VERSION, the register block, the shader mode,
 * the program size and the five table counts; the program; then each table's
 * entries, names as a u16 length and the bytes (no NUL), every field 4-byte
 * aligned.
 *
 * Part of `tucuxi_vm_gx`.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <gx2/shaders.h>

/** Blob layout version; part of the shader store's generator version. */
#define VM_SHADER_BLOB_VERSION 1u

/**
 * @brief Bytes the blob of `shader` takes.
 */
size_t
vm_shader_blob_size(const GX2PixelShader *shader);

/**
 * @brief Flatten a pixel shader.
 *
 * @param shader      Shader to write.
 * @param[out] out    Destination.
 * @param capacity    Bytes available at `out`.
 * @param[out] written Bytes written.
 *
 * @return false for NULL arguments or too small a buffer.
 */
bool
vm_shader_blob_write(const GX2PixelShader *shader, uint8_t *out, size_t capacity,
                     size_t *written);

/**
 * @brief Rebuild a pixel shader from a blob.
 *
 * Allocates the shader with its tables and names in one block, and the
 * program separately at GX2_SHADER_PROGRAM_ALIGNMENT, flushed from the CPU
 * data cache (DCFlushRange). It makes no GX2 call, so any thread may use
 * it; the thread that draws must still GX2Invalidate(CPU_SHADER) the program
 * before its first use. Every length is checked against the blob first.
 *
 * @return The shader, to free with vm_shader_blob_free(), or NULL for a
 *         malformed blob, another version or no memory.
 */
GX2PixelShader *
vm_shader_blob_read(const uint8_t *blob, size_t size);

/** @brief Free a shader from vm_shader_blob_read(). NULL is ignored. */
void
vm_shader_blob_free(GX2PixelShader *shader);
