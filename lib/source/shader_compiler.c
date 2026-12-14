/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/shader_compiler.h"

#include <string.h>

#include <cafeglsl/CafeGLSLCompiler.h>
#include <coreinit/time.h>
#include <gx2/mem.h>

/* Result messages: `message` is the entry (NULL for the init report),
 * args[0] the compiled shader or 0, args[1] the time in microseconds. */

static uint32_t
elapsed_us(OSTime start)
{
   return (uint32_t) OSTicksToMicroseconds(OSGetSystemTime() - start);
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
   OSMessage report = {
      .message = NULL, .args = { 0, init_us, elapsed_us(vertex_start) },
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
      OSMessage result = {
         .message = entry,
         .args = { (uint32_t) (uintptr_t) shader, elapsed_us(start), 0 },
      };
      OSSendMessage(&compiler->results, &result, OS_MESSAGE_FLAGS_BLOCKING);
   }

   DestroyGLSLCompiler();
   return 0;
}

bool
vm_shader_compiler_start(vm_shader_compiler *compiler, gx_shader_cache *cache,
                         vm_shader_source_fn source, vm_shader_result_fn result, void *ctx,
                         unsigned core, int priority)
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
   compiler->initialized = false;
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
         compiler->init_us = result.args[1];
         compiler->vertex_us = result.args[2];
         /* Make the programs visible to the GPU: written by the CPU on the
          * compile thread, they may still be in the data cache. */
         for (unsigned n = 0; n < 9u; n++) {
            GX2VertexShader *vertex = compiler->vertex[n];
            if (vertex && vertex->program) {
               GX2Invalidate(GX2_INVALIDATE_MODE_CPU_SHADER, vertex->program, vertex->size);
            }
         }
         compiler->initialized = true;
         continue;
      }
      void *shader = (void *) (uintptr_t) result.args[0];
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
   while (compiler->in_flight < VM_SHADER_QUEUE) {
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
   compiler->started = false;
}

void
vm_shader_compiler_free_all(gx_shader_cache *cache)
{
   for (uint32_t i = 0; i < cache->capacity; i++) {
      gx_shader_entry *entry = &cache->entries[i];
      if (entry->status == GX_SHADER_READY && entry->shader) {
         FreePixelShader(entry->shader);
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
}
