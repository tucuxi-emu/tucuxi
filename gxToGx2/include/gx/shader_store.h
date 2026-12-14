/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief The shader store: compiled shaders in one shareable file.
 *
 * Latte is the same GPU in every Wii U, so a compiled shader is valid on any
 * console and for any program, as long as the shader ID layout, the shader
 * generator and the compiler are the same versions. The store is one
 * append-only file of entries, each a shader ID, where it came from and its
 * compiled binary, so it can be shared between programs and consoles and
 * filled ahead of time (issue #36).
 *
 * Layout, big-endian:
 *
 *     header  magic 'TXSC', format version, shader ID version, generator
 *             version, compiler tag (16 bytes, NUL-padded)      (32 bytes)
 *     entry   length of the rest of the entry (u32), then: ID hash (u64),
 *             key size (u16), source (u8), zero (u8), binary size (u32),
 *             key, binary, CRC-32 of everything after the length
 *
 * Reading is forgiving, since a write can be cut short (power off, card
 * pulled): it stops at the first truncated or corrupt entry and reports
 * where the valid data ends, so the file can be cut there and appended to.
 * A store from another generator or compiler still yields its shader IDs,
 * to be compiled again, but marks the binaries unusable. A store with
 * another shader ID version, or a bad header, yields nothing: its keys mean
 * something else, and it should be recreated.
 *
 * Nothing here touches files; the caller reads and writes them.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gx/shader_cache.h"
#include "gx/shader_id.h"

/** Magic, 'TXSC'. */
#define GX_SHADER_STORE_MAGIC 0x54585343u
/** Format version. */
#define GX_SHADER_STORE_VERSION 1u
/** Header size in bytes. */
#define GX_SHADER_STORE_HEADER_SIZE 32u
/** Compiler tag size in bytes. */
#define GX_SHADER_STORE_TAG_SIZE 16u
/** Entry bytes besides the key and the binary. */
#define GX_SHADER_STORE_ENTRY_OVERHEAD 24u
/** Largest binary an entry may hold; larger lengths are corruption. */
#define GX_SHADER_STORE_MAX_BINARY (1u << 20)

/** What compiled the binaries: they are usable only if this matches. */
typedef struct gx_shader_store_info
{
   uint32_t generator_version;                /**< TEV shader generator version. */
   char compiler[GX_SHADER_STORE_TAG_SIZE];   /**< Compiler name and version. */
} gx_shader_store_info;

/** One shader read from a store. */
typedef struct gx_shader_store_record
{
   gx_shader_id id;
   uint8_t source;          /**< #gx_shader_source. */
   const uint8_t *binary;   /**< Compiled shader, inside the caller's buffer. */
   uint32_t binary_size;
   bool binary_usable;      /**< Same generator and compiler as the reader's. */
} gx_shader_store_record;

/** Outcome of reading a store. */
typedef enum gx_shader_store_status {
   GX_SHADER_STORE_OK = 0,        /**< Every entry was read. */
   GX_SHADER_STORE_TRUNCATED,     /**< The last entry was cut short; see valid_bytes. */
   GX_SHADER_STORE_CORRUPT,       /**< An entry failed its checks; see valid_bytes. */
   GX_SHADER_STORE_BAD_HEADER,    /**< Not a store, or another format version. */
   GX_SHADER_STORE_OTHER_ID       /**< Another shader ID version: no entries. */
} gx_shader_store_status;

/** Counts from reading a store. */
typedef struct gx_shader_store_stats
{
   uint32_t entries;        /**< Entries read and handed to the callback. */
   uint32_t usable;         /**< Of those, with usable binaries. */
   size_t valid_bytes;      /**< Bytes up to the end of the last good entry. */
} gx_shader_store_stats;

/**
 * Called for each entry read. The record and its binary are valid only
 * during the call.
 *
 * @return false to stop reading.
 */
typedef bool (*gx_shader_store_fn)(void *user, const gx_shader_store_record *record);

/** CRC-32 (IEEE 802.3, reflected, as zlib) of `size` bytes. */
uint32_t
gx_crc32(const uint8_t *bytes, size_t size);

/**
 * Write a store header.
 *
 * @param[out] out #GX_SHADER_STORE_HEADER_SIZE bytes.
 * @param info     Generator and compiler of the binaries that will follow.
 *
 * @return false for NULL arguments.
 */
bool
gx_shader_store_header(uint8_t out[GX_SHADER_STORE_HEADER_SIZE],
                       const gx_shader_store_info *info);

/** Bytes an entry with a `binary_size`-byte binary takes. */
size_t
gx_shader_store_entry_size(uint32_t binary_size);

/**
 * Write one entry, to be appended to a store.
 *
 * @param[out] out    Destination.
 * @param capacity    Bytes available at `out`.
 * @param id          Shader ID.
 * @param source      #gx_shader_source.
 * @param binary      Compiled shader.
 * @param binary_size Its size, 1 to #GX_SHADER_STORE_MAX_BINARY.
 * @param[out] written Bytes written.
 *
 * @return false for invalid arguments or too small a buffer.
 */
bool
gx_shader_store_entry(uint8_t *out, size_t capacity, const gx_shader_id *id,
                      gx_shader_source source, const uint8_t *binary, uint32_t binary_size,
                      size_t *written);

/**
 * Read a whole store from memory.
 *
 * @param data      The file's bytes.
 * @param length    Their count.
 * @param current   The reader's generator and compiler.
 * @param fn        Called for each entry, or NULL to only validate.
 * @param user      Passed to `fn`.
 * @param[out] stats Counts and the valid length; may be NULL.
 *
 * @return A #gx_shader_store_status.
 */
gx_shader_store_status
gx_shader_store_read(const uint8_t *data, size_t length, const gx_shader_store_info *current,
                     gx_shader_store_fn fn, void *user, gx_shader_store_stats *stats);
