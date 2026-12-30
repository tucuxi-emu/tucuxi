/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file shader_compiler.h
 * @brief The shader compile thread (ADR 0004, ADR 0007).
 *
 * CafeGLSL compiles GLSL to GX2 shaders on the console, which is too slow to
 * do while drawing. The compiler runs on its own thread. With the
 * interpreter that is on the main core (core 1), at a lower priority than the
 * main thread, so it uses the time the main thread spends waiting for vsync and
 * is preempted whenever the main thread has work. With the recompiler the guest
 * takes that core, and the compiler runs on core 2 (ADR 0009).
 *
 * The main thread owns the shader table (gx_shader_cache). Once per refresh
 * it calls vm_shader_compiler_pump(), which flushes each finished shader's
 * program from the CPU caches for the GPU (GX2Invalidate), records it in the
 * table and hands newly queued requests to the compile thread, at most
 * VM_SHADER_QUEUE in flight. Requests and results travel through two
 * OSMessageQueues; the compile thread never touches the table except to
 * read the shader ID of an entry it was given, which does not change once
 * the entry exists.
 *
 * The GLSL source is written on the compile thread by a callback, from the
 * shader ID, so generating it costs the main thread nothing. Before its first
 * request, the thread also compiles the pass-through vertex shaders for 0-8
 * texture coordinates (gx_tev_vertex_glsl()); they are in `vertex` once
 * `initialized` is set. Every shader is compiled in uniform block mode, so
 * all of them can be drawn with GX2_SHADER_MODE_UNIFORM_BLOCK.
 *
 * The shader store (gx/shader_store.h) on the SD card keeps compiled shaders
 * across runs. Before reporting ready, the compile thread reads it and
 * rebuilds every usable shader (vm/shader_blob.h); the main thread inserts
 * them into the table when the report arrives, and only then hands requests
 * over, so nothing stored is compiled again. Each shader compiled afterwards
 * is appended to the store by the compile thread (flushed whenever no other
 * request is waiting). The main thread never touches the file, and the
 * compile thread never calls GX2: the main thread flushes programs for the
 * GPU and frees CafeGLSL's copies. A store from another generator, blob or compiler version
 * is replaced, its shader IDs queued for compiling; a cut-short tail is cut
 * off. Every shader in the table is a blob-built shader
 * (vm_shader_blob_read()), whether it was stored or just compiled.
 *
 * Part of `tucuxi_vm_gx`, built when CafeGLSL is found (VM_HAVE_CAFEGLSL).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <stdio.h>

#include <coreinit/messagequeue.h>
#include <coreinit/thread.h>
#include <gx2/shaders.h>

#include "gx/shader_cache.h"
#include "gx/tev_glsl.h"

/** @brief Compile requests and results in flight at once. */
#define VM_SHADER_QUEUE 16u
/** @brief Bytes of stack for the compile thread (Mesa recurses). */
#define VM_SHADER_STACK_SIZE (1024u * 1024u)
/** @brief Bytes for one shader's GLSL source. */
#define VM_SHADER_SOURCE_SIZE (24u * 1024u)
/** @brief Bytes kept of the compiler's log for the last failure. */
#define VM_SHADER_LOG_SIZE 1024u
/** @brief Bytes for one shader's blob, and for its store entry. */
#define VM_SHADER_BLOB_SIZE (128u * 1024u)

/** @brief Store state after loading (vm_shader_compiler.store_status). */
enum {
   VM_STORE_NONE = 0,     /**< No store path given. */
   VM_STORE_NEW = 1,      /**< No usable file: a fresh one was started. */
   VM_STORE_LOADED = 2,   /**< Read in full and appended to. */
   VM_STORE_REPAIRED = 3, /**< A cut-short or corrupt tail was cut off. */
   VM_STORE_REPLACED = 4  /**< Another version: replaced, its IDs recompiled. */
};

/** @brief A shader read from the store, handed to the main thread. */
typedef struct vm_shader_loaded
{
   gx_shader_id id;
   uint8_t source;          /**< #gx_shader_source. */
   GX2PixelShader *shader;  /**< Rebuilt shader, or NULL to compile again. */
} vm_shader_loaded;

/**
 * @brief Write the pixel shader GLSL for a shader ID. Called on the compile
 *        thread, so it must not touch anything the main thread changes.
 *
 * @param ctx    The context given to vm_shader_compiler_start().
 * @param id     The shader to write.
 * @param[out] source Receives NUL-terminated GLSL.
 * @param size   Bytes available at `source`.
 *
 * @return false if the shader cannot be written; it is then marked failed.
 */
typedef bool (*vm_shader_source_fn)(void *ctx, const gx_shader_id *id, char *source,
                                    size_t size);

/**
 * @brief Called on the main thread for each finished compile, from
 *        vm_shader_compiler_pump(), after the table is updated.
 *
 * @param ctx        The context given to vm_shader_compiler_start().
 * @param entry      The table entry (READY or FAILED).
 * @param compile_us Time spent generating and compiling it.
 */
typedef void (*vm_shader_result_fn)(void *ctx, const gx_shader_entry *entry,
                                    uint32_t compile_us);

/**
 * @brief The compile thread, its queues and its counters.
 *
 * @note Large (its stack is inside): give it static storage. Fields marked
 *       "main" belong to the main thread, "compile" to the compile thread.
 */
typedef struct vm_shader_compiler
{
   OSThread thread;                     /**< The compile thread. */
   OSMessageQueue requests;             /**< Main -> compile: entries to build. */
   OSMessageQueue results;              /**< Compile -> main: finished entries. */
   OSMessage request_messages[VM_SHADER_QUEUE];
   OSMessage result_messages[VM_SHADER_QUEUE + 1u]; /**< + the ready report. */
   gx_shader_cache *cache;              /**< The table (main). */
   vm_shader_source_fn source;          /**< GLSL writer (compile). */
   vm_shader_result_fn result;          /**< Result callback (main), or NULL. */
   void *ctx;                           /**< Argument for both callbacks. */
   uint32_t in_flight;                  /**< Requests not yet returned (main). */
   uint32_t compiled;                   /**< Shaders built (main). */
   uint32_t failed;                     /**< Shaders rejected (main). */
   uint32_t init_us;                    /**< InitGLSLCompiler time, once known (main). */
   uint32_t vertex_us;                  /**< Time to compile the vertex shaders (main). */
   /** Pass-through vertex shaders by coordinate count; NULL if one failed.
    *  Written by the compile thread before the init report, read by the main
    *  thread after it. */
   GX2VertexShader *vertex[9];
   GX2PixelShader *copy; /**< The shader for EFB copies (gx/copy_glsl.h); with `vertex`. */
   /** A pair of the caller's, compiled with `vertex`: set both sources
    *  before the start, or leave them NULL. */
   const char *extra_source[2];
   GX2VertexShader *extra_vertex; /**< NULL if it failed; the caller may take the pair, */
   GX2PixelShader *extra_pixel;   /**< by setting both to NULL (main, once initialized). */
   bool initialized;                    /**< The ready report arrived (main). */
   /* The store. Written by the compile thread before the ready report and
    * read by the main thread after it, except the append counters, which
    * the main thread reads after vm_shader_compiler_stop(). */
   const char *store_path;              /**< File path, or NULL for no store. */
   FILE *store;                         /**< Open for appending (compile). */
   uint32_t store_status;               /**< VM_STORE_*. */
   uint32_t store_kb;                   /**< File size when loaded. */
   uint32_t load_us;                    /**< Time to read and rebuild it. */
   vm_shader_loaded *loaded;            /**< Shaders read (freed by stop). */
   uint32_t loaded_count;
   uint32_t loaded_ready;               /**< Of those, rebuilt (not recompiled). */
   uint32_t appended;                   /**< Entries written this run. */
   uint32_t append_failed;              /**< Entries that could not be written. */
   uint32_t append_us;                  /**< Time spent writing them. */
   bool started;                        /**< The thread was created. */
   char glsl[VM_SHADER_SOURCE_SIZE];    /**< Source being compiled (compile). */
   char log[VM_SHADER_LOG_SIZE];        /**< Log of the last failure (compile, then main). */
   uint8_t blob[VM_SHADER_BLOB_SIZE];   /**< Blob being converted (compile). */
   uint8_t entry_buffer[VM_SHADER_BLOB_SIZE + 1024u]; /**< Store entry (compile). */
   uint8_t stack[VM_SHADER_STACK_SIZE] __attribute__((aligned(16)));
} vm_shader_compiler;

/**
 * @brief Start the compile thread.
 *
 * @param[out] compiler Compiler to set up; must not move until stopped.
 * @param cache    The shader table its results go to.
 * @param source   GLSL writer, called on the compile thread.
 * @param result   Result callback on the main thread, or NULL.
 * @param ctx      Argument for both callbacks.
 * @param core     CPU core, normally 1 (ADR 0007).
 * @param priority Thread priority, 0 (highest) to 31; use one lower (a larger
 *                 number) than the main thread's.
 * @param store_path Shader store file (its directory must exist, the SD card
 *                 mounted while the compiler runs), or NULL for none.
 *
 * @return false if the thread could not be created.
 */
bool
vm_shader_compiler_start(vm_shader_compiler *compiler, gx_shader_cache *cache,
                         vm_shader_source_fn source, vm_shader_result_fn result, void *ctx,
                         unsigned core, int priority, const char *store_path);

/**
 * @brief Main thread, once per refresh: record finished shaders, then hand
 *        queued requests to the compile thread.
 */
void
vm_shader_compiler_pump(vm_shader_compiler *compiler);

/**
 * @brief Whether every request handed over so far has come back.
 */
bool
vm_shader_compiler_idle(const vm_shader_compiler *compiler);

/**
 * @brief Stop the compile thread after its current shader and wait for it.
 *
 * Main thread. Requests still queued are abandoned (their entries stay
 * PENDING). Safe if the thread never started.
 */
void
vm_shader_compiler_stop(vm_shader_compiler *compiler);

/**
 * @brief Free every shader in the table (vm_shader_blob_free()) and mark
 *        those entries MISSING. Main thread, after vm_shader_compiler_stop().
 */
void
vm_shader_compiler_free_all(gx_shader_cache *cache);

/**
 * @brief Free the vertex shaders and the copy shader. Main thread, after vm_shader_compiler_stop().
 */
void
vm_shader_compiler_free_vertex(vm_shader_compiler *compiler);
