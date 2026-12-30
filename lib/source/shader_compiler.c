/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/shader_compiler.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cafeglsl/CafeGLSLCompiler.h>
#include <coreinit/time.h>
#include <gx2/mem.h>

#include "gx/copy_glsl.h"
#include "gx/shader_store.h"
#include "vm/file.h"
#include "vm/shader_blob.h"

/* Result messages: `message` is the entry, args[0] the blob-built shader or
 * 0, args[1] the time in microseconds, args[2] CafeGLSL's copy for the main
 * thread to free (or 0). The ready report has a NULL entry and carries the
 * init, vertex and store load times.
 *
 * The compile thread makes no GX2 call: GX2 belongs to the main thread
 * (ADR 0007), and some GX2 calls write into the command stream it fills. */

static uint32_t
elapsed_us(OSTime start)
{
   return (uint32_t) OSTicksToMicroseconds(OSGetSystemTime() - start);
}

/* What compiled the stored binaries: the TEV generator and blob layout
 * versions, and CafeGLSL's version. */
static void
store_info(gx_shader_store_info *info)
{
   memset(info, 0, sizeof(*info));
   info->generator_version = (GX_TEV_GLSL_VERSION << 16) | VM_SHADER_BLOB_VERSION;
   snprintf(info->compiler, sizeof(info->compiler), "cafeglsl %s", GetGLSLCompilerVersion());
}

typedef struct load_ctx
{
   vm_shader_compiler *compiler;
   uint32_t capacity;
} load_ctx;

static bool
collect(void *user, const gx_shader_store_record *record)
{
   load_ctx *ctx = user;
   vm_shader_compiler *c = ctx->compiler;
   if (c->loaded_count == ctx->capacity) {
      return false;
   }
   vm_shader_loaded *out = &c->loaded[c->loaded_count++];
   out->id = record->id;
   out->source = record->source;
   out->shader = record->binary_usable
                    ? vm_shader_blob_read(record->binary, record->binary_size)
                    : NULL;
   if (out->shader) {
      c->loaded_ready++;
   }
   return true;
}

/* Open the store for this run: read and rebuild what it holds, then keep it
 * open for appending (cut short to its valid part, or started afresh). */
static void
load_store(vm_shader_compiler *c)
{
   gx_shader_store_info info;
   store_info(&info);
   size_t length = 0;
   uint8_t *data = vm_read_file(c->store_path, &length);
   gx_shader_store_stats stats;
   memset(&stats, 0, sizeof(stats));
   gx_shader_store_status status = GX_SHADER_STORE_BAD_HEADER;
   if (data) {
      c->store_kb = (uint32_t) (length / 1024u);
      status = gx_shader_store_read(data, length, &info, NULL, NULL, &stats);
   }
   const bool readable = data && (status == GX_SHADER_STORE_OK ||
                                  status == GX_SHADER_STORE_TRUNCATED ||
                                  status == GX_SHADER_STORE_CORRUPT);
   if (readable && stats.entries > 0) {
      c->loaded = malloc(stats.entries * sizeof(c->loaded[0]));
      if (c->loaded) {
         load_ctx ctx = { c, stats.entries };
         gx_shader_store_read(data, length, &info, collect, &ctx, NULL);
      }
   }

   /* Binaries from another version: keep the IDs (queued to recompile), and
    * start a fresh file for the new binaries. */
   const bool current = readable && stats.usable == stats.entries;
   if (current && status == GX_SHADER_STORE_OK) {
      c->store = fopen(c->store_path, "ab");
      c->store_status = VM_STORE_LOADED;
   } else if (current) {
      c->store = fopen(c->store_path, "wb");
      if (c->store) {
         fwrite(data, 1, stats.valid_bytes, c->store);
      }
      c->store_status = VM_STORE_REPAIRED;
   } else {
      c->store = fopen(c->store_path, "wb");
      uint8_t header[GX_SHADER_STORE_HEADER_SIZE];
      gx_shader_store_header(header, &info);
      if (c->store) {
         fwrite(header, 1, sizeof(header), c->store);
      }
      c->store_status = readable ? VM_STORE_REPLACED : VM_STORE_NEW;
   }
   if (c->store) {
      fflush(c->store);
   }
   free(data);
}

/* Append a compiled shader's blob to the store. */
static void
append_store(vm_shader_compiler *c, const gx_shader_entry *entry, size_t blob_size)
{
   if (!c->store) {
      return;
   }
   const OSTime start = OSGetSystemTime();
   size_t written = 0;
   if (gx_shader_store_entry(c->entry_buffer, sizeof(c->entry_buffer), &entry->id,
                             (gx_shader_source) entry->source, c->blob, (uint32_t) blob_size,
                             &written) &&
       fwrite(c->entry_buffer, 1, written, c->store) == written) {
      c->appended++;
   } else {
      c->append_failed++;
   }
   c->append_us += elapsed_us(start);
}

/* CafeGLSL's shader to a blob-built one, so every shader in the table has
 * one owner; the blob is what the store keeps. CafeGLSL's copy is freed by
 * the main thread (FreePixelShader may release GX2R memory, and only the
 * thread that draws makes GX2 calls). */
static GX2PixelShader *
convert(vm_shader_compiler *c, GX2PixelShader *compiled, size_t *blob_size)
{
   GX2PixelShader *shader = NULL;
   if (vm_shader_blob_write(compiled, c->blob, sizeof(c->blob), blob_size)) {
      shader = vm_shader_blob_read(c->blob, *blob_size);
   }
   return shader;
}

static int
compile_main(int argc, void *argv)
{
   (void) argc;
   vm_shader_compiler *compiler = argv;

   const OSTime init_start = OSGetSystemTime();
   InitGLSLCompiler();
   const uint32_t init_us = elapsed_us(init_start);

   /* The pass-through vertex shaders, before any request. */
   const OSTime vertex_start = OSGetSystemTime();
   for (unsigned n = 0; n < 9u; n++) {
      compiler->vertex[n] = NULL;
      if (gx_tev_vertex_glsl(n, compiler->glsl, sizeof(compiler->glsl), NULL)) {
         GX2VertexShader *shader = NULL;
         if (CompileVertexShader(compiler->glsl, GLSL_COMPILE_BLOCK, &shader, compiler->log,
                                 (int) sizeof(compiler->log),
                                 GLSL_COMPILER_FLAG_NONE) != GLSL_SHADER_MODE_ERROR) {
            compiler->vertex[n] = shader;
         }
      }
   }
   /* And the one for copies of the EFB, which every program can need. */
   if (gx_copy_pixel_glsl(compiler->glsl, sizeof(compiler->glsl), NULL)) {
      GX2PixelShader *shader = NULL;
      if (CompilePixelShader(compiler->glsl, GLSL_COMPILE_BLOCK, &shader, compiler->log,
                             (int) sizeof(compiler->log),
                             GLSL_COMPILER_FLAG_NONE) != GLSL_SHADER_MODE_ERROR) {
         compiler->copy = shader;
      }
   }
   if (compiler->extra_source[0] && compiler->extra_source[1]) {
      GX2VertexShader *vertex = NULL;
      GX2PixelShader *pixel = NULL;
      if (CompileShaderPair(compiler->extra_source[0], compiler->extra_source[1],
                            GLSL_COMPILE_BLOCK, &vertex, &pixel, compiler->log,
                            (int) sizeof(compiler->log),
                            GLSL_COMPILER_FLAG_NONE) != GLSL_SHADER_MODE_ERROR) {
         compiler->extra_vertex = vertex;
         compiler->extra_pixel = pixel;
      }
   }
   const uint32_t vertex_us = elapsed_us(vertex_start);

   const OSTime load_start = OSGetSystemTime();
   if (compiler->store_path) {
      load_store(compiler);
   }
   OSMessage report = {
      .message = NULL, .args = { init_us, vertex_us, elapsed_us(load_start) },
   };
   OSSendMessage(&compiler->results, &report, OS_MESSAGE_FLAGS_BLOCKING);

   for (;;) {
      OSMessage request;
      OSReceiveMessage(&compiler->requests, &request, OS_MESSAGE_FLAGS_BLOCKING);
      gx_shader_entry *entry = request.message;
      if (!entry) {
         break; /* stop */
      }

      const OSTime start = OSGetSystemTime();
      GX2PixelShader *shader = NULL;
      if (compiler->source(compiler->ctx, &entry->id, compiler->glsl,
                           sizeof(compiler->glsl))) {
         char log[VM_SHADER_LOG_SIZE];
         log[0] = '\0';
         if (CompilePixelShader(compiler->glsl, GLSL_COMPILE_BLOCK, &shader, log,
                                (int) sizeof(log),
                                GLSL_COMPILER_FLAG_NONE) == GLSL_SHADER_MODE_ERROR) {
            shader = NULL;
            /* Read by the main thread only after this result arrives. */
            memcpy(compiler->log, log, sizeof(log));
         }
      }
      GX2PixelShader *compiled = shader;
      if (compiled) {
         size_t blob_size = 0;
         shader = convert(compiler, compiled, &blob_size);
         if (shader) {
            append_store(compiler, entry, blob_size);
         } else {
            snprintf(compiler->log, sizeof(compiler->log), "shader blob conversion failed");
         }
      }
      /* Flush the store when nothing else is waiting: fewer, larger writes
       * leave the SD card to the guest's NAND files more often. */
      if (compiler->store && compiler->requests.used == 0) {
         fflush(compiler->store);
      }
      OSMessage result = {
         .message = entry,
         .args = { (uint32_t) (uintptr_t) shader, elapsed_us(start),
                   (uint32_t) (uintptr_t) compiled },
      };
      OSSendMessage(&compiler->results, &result, OS_MESSAGE_FLAGS_BLOCKING);
   }

   if (compiler->store) {
      fclose(compiler->store);
      compiler->store = NULL;
   }
   DestroyGLSLCompiler();
   return 0;
}

bool
vm_shader_compiler_start(vm_shader_compiler *compiler, gx_shader_cache *cache,
                         vm_shader_source_fn source, vm_shader_result_fn result, void *ctx,
                         unsigned core, int priority, const char *store_path)
{
   if (!compiler || !cache || !source || core > 2u || priority < 0 || priority > 31) {
      return false;
   }
   memset(&compiler->thread, 0, sizeof(compiler->thread));
   OSInitMessageQueue(&compiler->requests, compiler->request_messages, VM_SHADER_QUEUE);
   OSInitMessageQueue(&compiler->results, compiler->result_messages, VM_SHADER_QUEUE + 1);
   compiler->cache = cache;
   compiler->source = source;
   compiler->result = result;
   compiler->ctx = ctx;
   compiler->in_flight = 0;
   compiler->compiled = 0;
   compiler->failed = 0;
   compiler->init_us = 0;
   compiler->vertex_us = 0;
   memset(compiler->vertex, 0, sizeof(compiler->vertex));
   compiler->copy = NULL;
   compiler->extra_vertex = NULL;
   compiler->extra_pixel = NULL;
   compiler->initialized = false;
   compiler->store_path = store_path;
   compiler->store = NULL;
   compiler->store_status = VM_STORE_NONE;
   compiler->store_kb = 0;
   compiler->load_us = 0;
   compiler->loaded = NULL;
   compiler->loaded_count = 0;
   compiler->loaded_ready = 0;
   compiler->appended = 0;
   compiler->append_failed = 0;
   compiler->append_us = 0;
   compiler->log[0] = '\0';
   compiler->started = false;

   if (!OSCreateThread(&compiler->thread, compile_main, 1, compiler,
                       compiler->stack + sizeof(compiler->stack), sizeof(compiler->stack),
                       priority, (OSThreadAttributes) (OS_THREAD_ATTRIB_AFFINITY_CPU0 << core))) {
      return false;
   }
   OSSetThreadName(&compiler->thread, "tucuxi shaders");
   compiler->started = true;
   OSResumeThread(&compiler->thread);
   return true;
}

/* Record every finished compile in the table. */
static void
take_results(vm_shader_compiler *compiler)
{
   OSMessage result;
   while (OSReceiveMessage(&compiler->results, &result, OS_MESSAGE_FLAGS_NONE)) {
      gx_shader_entry *entry = result.message;
      if (!entry) {
         compiler->init_us = result.args[0];
         compiler->vertex_us = result.args[1];
         compiler->load_us = result.args[2];
         /* Stored shaders go into the table before any request is handed
          * over, so none is compiled again. IDs whose binaries were stale
          * are queued instead. */
         for (uint32_t i = 0; i < compiler->loaded_count; i++) {
            vm_shader_loaded *loaded = &compiler->loaded[i];
            if (loaded->shader) {
               GX2Invalidate(GX2_INVALIDATE_MODE_CPU_SHADER, loaded->shader->program,
                             loaded->shader->size);
               if (!gx_shader_cache_add(compiler->cache, &loaded->id,
                                        (gx_shader_source) loaded->source, loaded->shader)) {
                  vm_shader_blob_free(loaded->shader);
               }
            } else {
               gx_shader_cache_request(compiler->cache, &loaded->id,
                                       (gx_shader_source) loaded->source);
            }
         }
         /* Make the programs visible to the GPU: written by the CPU on the
          * compile thread, they may still be in the data cache. */
         for (unsigned n = 0; n < 9u; n++) {
            GX2VertexShader *vertex = compiler->vertex[n];
            if (vertex && vertex->program) {
               GX2Invalidate(GX2_INVALIDATE_MODE_CPU_SHADER, vertex->program, vertex->size);
            }
         }
         if (compiler->copy && compiler->copy->program) {
            GX2Invalidate(GX2_INVALIDATE_MODE_CPU_SHADER, compiler->copy->program,
                          compiler->copy->size);
         }
         compiler->initialized = true;
         continue;
      }
      void *shader = (void *) (uintptr_t) result.args[0];
      /* CafeGLSL's own copy, converted to a blob-built shader: free it here,
       * on the thread that makes GX2 calls. */
      FreePixelShader((GX2PixelShader *) (uintptr_t) result.args[2]);
      if (shader) {
         GX2PixelShader *pixel = shader;
         if (pixel->program) {
            GX2Invalidate(GX2_INVALIDATE_MODE_CPU_SHADER, pixel->program, pixel->size);
         }
      }
      gx_shader_cache_complete(compiler->cache, entry, shader);
      compiler->in_flight--;
      if (shader) {
         compiler->compiled++;
      } else {
         compiler->failed++;
      }
      if (compiler->result) {
         compiler->result(compiler->ctx, entry, result.args[1]);
      }
   }
}

void
vm_shader_compiler_pump(vm_shader_compiler *compiler)
{
   if (!compiler->started) {
      return;
   }
   take_results(compiler);
   while (compiler->initialized && compiler->in_flight < VM_SHADER_QUEUE) {
      gx_shader_entry *entry = gx_shader_cache_next(compiler->cache);
      if (!entry) {
         break;
      }
      OSMessage request = { .message = entry };
      OSSendMessage(&compiler->requests, &request, OS_MESSAGE_FLAGS_BLOCKING);
      compiler->in_flight++;
   }
}

bool
vm_shader_compiler_idle(const vm_shader_compiler *compiler)
{
   return compiler->in_flight == 0 && compiler->cache->queue_count == 0;
}

void
vm_shader_compiler_stop(vm_shader_compiler *compiler)
{
   if (!compiler || !compiler->started) {
      return;
   }
   /* Drop queued requests so the stop message gets through promptly. */
   OSMessage drop;
   while (OSReceiveMessage(&compiler->requests, &drop, OS_MESSAGE_FLAGS_NONE)) {
      compiler->in_flight--;
   }
   OSMessage stop = { .message = NULL };
   OSSendMessage(&compiler->requests, &stop, OS_MESSAGE_FLAGS_BLOCKING);
   /* The results queue holds every request in flight plus the init report,
    * so the thread never blocks sending one: joining cannot deadlock. */
   int status = 0;
   OSJoinThread(&compiler->thread, &status);
   take_results(compiler);
   free(compiler->loaded);
   compiler->loaded = NULL;
   compiler->started = false;
}

void
vm_shader_compiler_free_all(gx_shader_cache *cache)
{
   for (uint32_t i = 0; i < cache->capacity; i++) {
      gx_shader_entry *entry = &cache->entries[i];
      if (entry->status == GX_SHADER_READY && entry->shader) {
         vm_shader_blob_free(entry->shader);
         entry->shader = NULL;
         entry->status = GX_SHADER_MISSING;
      }
   }
}

void
vm_shader_compiler_free_vertex(vm_shader_compiler *compiler)
{
   for (unsigned n = 0; n < 9u; n++) {
      FreeVertexShader(compiler->vertex[n]);
      compiler->vertex[n] = NULL;
   }
   FreePixelShader(compiler->copy);
   compiler->copy = NULL;
   if (compiler->extra_vertex && compiler->extra_pixel) {
      FreeShaders(compiler->extra_vertex, compiler->extra_pixel);
   }
   compiler->extra_vertex = NULL;
   compiler->extra_pixel = NULL;
}
