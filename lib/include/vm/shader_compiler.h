/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file shader_compiler.h
 * @brief The shader compile thread (ADR 0004, ADR 0007).
 *
 * CafeGLSL compiles GLSL to GX2 shaders on the console, which is too slow to
 * do while drawing. The compiler runs on its own thread on the main core
 * (core 1), at a lower priority than the main thread, so it uses the time the
 * main thread spends waiting for vsync and is preempted whenever the main
 * thread has work.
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
 * `initialized` is set. Every shader is
 * compiled in uniform block mode, so all of them can be drawn with
 * GX2_SHADER_MODE_UNIFORM_BLOCK.
 *
 * Part of `tucuxi_vm_gx`, built when CafeGLSL is found (VM_HAVE_CAFEGLSL).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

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
#define VM_SHADER_SOURCE_SIZE (16u * 1024u)
/** @brief Bytes kept of the compiler's log for the last failure. */
#define VM_SHADER_LOG_SIZE 1024u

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
   OSMessage result_messages[VM_SHADER_QUEUE + 1u]; /**< + the init report. */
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
   bool initialized;                    /**< The init report arrived (main). */
   bool started;                        /**< The thread was created. */
   char glsl[VM_SHADER_SOURCE_SIZE];    /**< Source being compiled (compile). */
   char log[VM_SHADER_LOG_SIZE];        /**< Log of the last failure (compile, then main). */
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
 *
 * @return false if the thread could not be created.
 */
bool
vm_shader_compiler_start(vm_shader_compiler *compiler, gx_shader_cache *cache,
                         vm_shader_source_fn source, vm_shader_result_fn result, void *ctx,
                         unsigned core, int priority);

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
 * @brief Free every compiled shader in the table (FreePixelShader) and mark
 *        those entries MISSING. Main thread, after vm_shader_compiler_stop().
 */
void
vm_shader_compiler_free_all(gx_shader_cache *cache);

/**
 * @brief Free the vertex shaders. Main thread, after vm_shader_compiler_stop().
 */
void
vm_shader_compiler_free_vertex(vm_shader_compiler *compiler);
