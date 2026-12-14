/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/display.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <coreinit/thread.h>
#include <gx2/event.h>
#include <gx2/state.h>
#include <whb/gfx.h>

#include "vm/file.h"

/* The machine's tick with the GPU serviced between input and vIOS, as a
 * direct call: this runs before every guest instruction. */
static void
display_tick(void *ctx)
{
   vm_display *display = ctx;
   vm_machine_tick_input(display->machine);
   wii_gpu_service(&display->gpu);
   vm_machine_tick_ios(display->machine);
}

bool
vm_display_init(vm_display *display, vm_machine *machine, const char *shader_path)
{
   memset(display, 0, sizeof(*display));
   wii_gpu_init(&display->gpu, &machine->guest, &machine->irq, display->capture,
                sizeof(display->capture), display->frames);
   wii_ios_attach_broadway(&machine->ios, wii_gpu_mmio, &display->gpu);
   display->machine = machine;
   wii_cpu_set_tick(&machine->cpu, display_tick, display);

   OSInitMessageQueue(&display->free_slots, display->free_messages, VM_DISPLAY_SLOTS);
   OSInitMessageQueue(&display->ready_slots, display->ready_messages, VM_DISPLAY_SLOTS);
   for (uint32_t i = 0; i < VM_DISPLAY_SLOTS; i++) {
      OSMessage message = { .message = &display->slots[i] };
      OSSendMessage(&display->free_slots, &message, OS_MESSAGE_FLAGS_NONE);
   }

   size_t gsh_size = 0;
   uint8_t *gsh = vm_read_file(shader_path, &gsh_size);
   display->have_renderer = gsh != NULL && gx2_renderer_init(&display->renderer, gsh);
   free(gsh);
   return display->have_renderer;
}

wii_halt_reason
vm_display_run_frame(vm_display *display, vm_machine *machine, vm_perf *perf)
{
   wii_cpu *cpu = &machine->cpu;
   const uint32_t frames_before = display->gpu.frames_completed;
   wii_halt_reason reason;
   uint32_t slice = 0;
   const OSTime slice_start = OSGetSystemTime();
   do {
      cpu->halt = WII_HALT_NONE;
      reason = vm_machine_run(machine, VM_CHUNK_STEPS);
      slice += VM_CHUNK_STEPS;
   } while (reason == WII_HALT_STEP_LIMIT && slice < VM_SLICE_STEPS &&
            display->gpu.frames_completed == frames_before);
   perf->guest += OSGetSystemTime() - slice_start;
   display->executed += slice;
   return reason;
}

bool
vm_display_publish(vm_display *display, const uint32_t *stop)
{
   const gx_frame *frame = wii_gpu_take_frame(&display->gpu);
   if (!frame) {
      return false;
   }
   OSMessage message;
   const OSTime wait_start = OSGetSystemTime();
   while (!OSReceiveMessage(&display->free_slots, &message, OS_MESSAGE_FLAGS_NONE)) {
      if (__atomic_load_n(stop, __ATOMIC_ACQUIRE)) {
         display->publish_wait += OSGetSystemTime() - wait_start;
         return false;
      }
      OSSleepTicks(OSMillisecondsToTicks(1));
   }
   const OSTime copy_start = OSGetSystemTime();
   display->publish_wait += copy_start - wait_start;
   gx_frame *slot = message.message;
   const uint32_t index = (uint32_t) (slot - display->slots);
   gx_frame_copy(slot, frame);
   const OSTime textures_start = OSGetSystemTime();
   display->publish_copy += textures_start - copy_start;
   /* The texels: the presenting thread must not read guest memory. Only the
    * images the renderer does not hold are decoded (the cache lists them).
    * A palette reloaded since the last frame makes every image that reads it
    * stale (the builder's frame boundary resets XF, not BP, so a TLUT load in
    * any frame counts), and the renderer drops it. */
   if (display->gpu.builder.tlut_copies != display->tlut_loads) {
      display->tlut_loads = display->gpu.builder.tlut_copies;
      gx_texture_cache_invalidate_tlut(&display->texture_cache,
                                       display->gpu.builder.last_tlut_offset);
   }
   gx_frame_textures_build_cached(&display->slot_textures[index], slot, &display->gpu.builder,
                                  display->slot_pools[index], VM_TEXTURE_POOL_SIZE,
                                  &display->texture_cache);
   display->texture_failures += display->slot_textures[index].failed;
   display->texture_hits += display->slot_textures[index].cached;
   display->publish_textures += OSGetSystemTime() - textures_start;
   OSSendMessage(&display->ready_slots, &message, OS_MESSAGE_FLAGS_BLOCKING);
   display->published++;
   return true;
}

bool
vm_display_set_shaders(vm_display *display, gx_shader_cache *cache,
                       GX2VertexShader *const vertex[GX2_RENDERER_VERTEX_SHADERS])
{
   const OSTime start = OSGetSystemTime();
   const bool ok = display->have_renderer &&
                   gx2_renderer_set_tev(&display->renderer, cache, vertex);
   display->set_shaders_us = (uint32_t) OSTicksToMicroseconds(OSGetSystemTime() - start);
   return ok;
}

void
vm_display_invalidate_texture(vm_display *display, uint32_t address)
{
   if (display) {
      gx_texture_cache_invalidate(&display->texture_cache, address);
   }
}

void
vm_display_present(vm_display *display, const float rgb[3])
{
   OSMessage message;
   if (OSReceiveMessage(&display->ready_slots, &message, OS_MESSAGE_FLAGS_NONE)) {
      if (display->have_renderer) {
         const gx_frame *slot = message.message;
         const uint32_t index = (uint32_t) (slot - display->slots);
         const OSTime start = OSGetSystemTime();
         gx2_renderer_upload(&display->renderer, slot, &display->slot_textures[index]);
         const uint32_t us = (uint32_t) OSTicksToMicroseconds(OSGetSystemTime() - start);
         if (us > display->max_upload_us) {
            display->max_upload_us = us;
         }
      }
      /* The renderer copied what it needs: the slot can be refilled. */
      OSSendMessage(&display->free_slots, &message, OS_MESSAGE_FLAGS_BLOCKING);
   }

   const uint32_t refresh = display->presented + 1u;
   const uint32_t tev_before = display->renderer.tev_draws;
   OSTime marks[5];
   marks[0] = OSGetSystemTime();
   WHBGfxBeginRender();
   WHBGfxBeginRenderTV();
   WHBGfxClearColor(rgb[0], rgb[1], rgb[2], 1.0f);
   if (display->have_renderer) {
      gx2_renderer_draw(&display->renderer, WHBGfxGetTVColourBuffer());
   }
   WHBGfxFinishRenderTV();
   marks[1] = OSGetSystemTime();
   WHBGfxBeginRenderDRC();
   WHBGfxClearColor(rgb[0], rgb[1], rgb[2], 1.0f);
   if (display->have_renderer) {
      gx2_renderer_draw(&display->renderer, WHBGfxGetDRCColourBuffer());
   }
   WHBGfxFinishRenderDRC();
   marks[2] = OSGetSystemTime();
   /* How long the GPU takes to run this refresh's commands. */
   GX2Flush();
   GX2DrawDone();
   marks[3] = OSGetSystemTime();
   WHBGfxFinishRender();
   marks[4] = OSGetSystemTime();
   for (unsigned p = 0; p < 4; p++) {
      const uint32_t us = (uint32_t) OSTicksToMicroseconds(marks[p + 1] - marks[p]);
      if (us > display->phase_max_us[p]) {
         display->phase_max_us[p] = us;
         display->phase_max_at[p] = refresh;
      }
   }
   if (display->first_tev_refresh == 0 && display->renderer.tev_draws > tev_before) {
      display->first_tev_refresh = refresh;
   }
   __atomic_add_fetch(&display->presented, 1u, __ATOMIC_RELEASE);
}

int
vm_display_summary(const vm_display *display, char *out, size_t size)
{
   const gx_trace *c = &display->gpu.counts;
   return snprintf(out, size,
                   "gx primitives=%u vertices=%u lists=%u draw_done=%u frames=%u "
                   "unknown=%u lost=%u\n",
                   c->primitives, c->vertices, c->lists, c->draw_done,
                   display->gpu.frames_completed, c->unknown,
                   display->gpu.capture.lost_bytes);
}

void
vm_display_free(vm_display *display)
{
   if (display->have_renderer) {
      gx2_renderer_free(&display->renderer);
      display->have_renderer = false;
   }
}
