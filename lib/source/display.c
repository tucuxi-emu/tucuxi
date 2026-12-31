/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/display.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <coreinit/memdefaultheap.h>
#include <coreinit/thread.h>
#include <gx2/display.h>
#include <gx2/event.h>
#include <gx2/mem.h>
#include <gx2/state.h>
#include <gx2/surface.h>
#include <whb/gfx.h>

#include "vm/file.h"

/* The machine's tick with the GPU serviced between input and vIOS, as a
 * direct call: this runs before every guest instruction. */
static void
display_tick(void *ctx)
{
   vm_display *display = ctx;
   vm_machine_tick_input(display->machine);
   wii_profile_enter(&display->machine->cpu.mark, WII_PROFILE_GX);
   if (wii_gpu_service_due(&display->gpu)) {
      wii_gpu_service(&display->gpu);
   }
   wii_profile_enter(&display->machine->cpu.mark, WII_PROFILE_DEVICES);
   vm_machine_tick_ios(display->machine);
   /* With a GX worker, do not let the guest see a retrace before the work it
    * submitted ahead of it is done (ADR 0016). */
   wii_gpu_retrace(&display->gpu, display->machine->vi.interrupts);
}

/* The idle hook with a GX worker: a guest waiting for the GPU must not have
 * its clock moved past the work, so let the worker finish first. */
static uint64_t
display_idle(void *ctx)
{
   vm_display *display = ctx;
   return wii_gpu_sync(&display->gpu) ? 0 : wii_ios_next_event(&display->machine->ios);
}

bool
vm_display_start_gx_worker(vm_display *display, unsigned core)
{
   if (!vm_gx_worker_start(&display->gx, &display->gpu, &display->machine->cpu.mark, core)) {
      return false;
   }
   wii_cpu_set_idle(&display->machine->cpu, display_idle, display);
   return true;
}

void
vm_display_stop_gx_worker(vm_display *display)
{
   if (!display->gx.started) {
      return;
   }
   vm_gx_worker_stop(&display->gx);
   wii_cpu_set_idle(&display->machine->cpu, wii_ios_next_event, &display->machine->ios);
}

bool
vm_display_init(vm_display *display, vm_machine *machine, const char *shader_path)
{
   memset(display, 0, sizeof(*display));
   OSInitMutex(&display->texture_lock);
   wii_gpu_init(&display->gpu, &machine->guest, &machine->irq, display->capture,
                sizeof(display->capture), display->frames);
   wii_ios_attach_broadway(&machine->ios, wii_gpu_mmio, &display->gpu);
   wii_gpu_attach_pipe(&display->gpu);
   display->machine = machine;
   wii_cpu_set_tick(&machine->cpu, display_tick, display);

   OSInitMessageQueue(&display->free_slots, display->free_messages, VM_DISPLAY_SLOTS);
   OSInitMessageQueue(&display->ready_slots, display->ready_messages, VM_DISPLAY_SLOTS);
   for (uint32_t i = 0; i < VM_DISPLAY_SLOTS; i++) {
      display->slots[i].frame = &display->frames[2u + i];
      OSMessage message = { .message = &display->slots[i] };
      OSSendMessage(&display->free_slots, &message, OS_MESSAGE_FLAGS_NONE);
   }
   OSInitMessageQueue(&display->xfb_free, display->xfb_free_messages, VM_XFB_SLOTS);
   OSInitMessageQueue(&display->xfb_ready, display->xfb_ready_messages, VM_XFB_SLOTS);
   for (uint32_t i = 0; i < VM_XFB_SLOTS; i++) {
      OSMessage message = { .message = &display->xfb_images[i] };
      OSSendMessage(&display->xfb_free, &message, OS_MESSAGE_FLAGS_NONE);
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
   const uint32_t frames_before = wii_gpu_frames(&display->gpu);
   const uint32_t fields_before = machine->vi.interrupts;
   wii_halt_reason reason;
   uint32_t slice = 0;
   const OSTime slice_start = OSGetSystemTime();
   do {
      cpu->halt = WII_HALT_NONE;
      reason = vm_machine_run(machine, VM_CHUNK_STEPS);
      slice += VM_CHUNK_STEPS;
   } while (reason == WII_HALT_STEP_LIMIT && slice < VM_SLICE_STEPS &&
            wii_gpu_frames(&display->gpu) == frames_before &&
            machine->vi.interrupts == fields_before);
   perf->guest += OSGetSystemTime() - slice_start;
   display->executed += slice;
   return reason;
}

/* Only the guest thread writes the count; the overlay and the profiler read it. */
static void
count_picture(vm_display *display)
{
   __atomic_store_n(&display->pictures, display->pictures + 1u, __ATOMIC_RELEASE);
}

/* Hand the VI's picture over when the guest draws no GX frames: once per
 * retrace, never waiting for a free image. */
static bool
publish_xfb(vm_display *display)
{
   wii_vi *vi = &display->machine->vi;
   const uint32_t fields = vi->interrupts;
   wii_vi_picture picture;
   OSMessage message;

   const uint32_t gx_frames = wii_gpu_frames(&display->gpu);
   if (gx_frames != display->xfb_gx_frames) {
      display->xfb_gx_frames = gx_frames;
      display->xfb_gx_fields = fields;
   }
   if (fields == display->xfb_fields ||
       fields - display->xfb_gx_fields < VM_XFB_GX_FIELDS) {
      return false;
   }
   display->xfb_fields = fields;
   if (!wii_vi_picture_get(vi, &picture)) {
      display->xfb_unsupported++;
      return false;
   }
   /* The last frame is still on show: its copy never reached the XFB. */
   if (gx_frames != 0 && wii_gpu_owns_xfb(&display->gpu, picture.top)) {
      display->xfb_held++;
      return false;
   }
   if (!OSReceiveMessage(&display->xfb_free, &message, OS_MESSAGE_FLAGS_NONE)) {
      display->xfb_skipped++;
      return false;
   }
   vm_xfb_image *image = message.message;
   image->width = picture.width;
   image->height = picture.height;
   wii_vi_convert(&display->machine->guest, &picture, image->pixels,
                  (size_t) picture.width * 4u);
   OSSendMessage(&display->xfb_ready, &message, OS_MESSAGE_FLAGS_BLOCKING);
   display->xfb_published++;
   count_picture(display);
   return true;
}

bool
vm_display_publish(vm_display *display, const uint32_t *stop)
{
   if (display->gpu.worker.attached) {
      if (wii_gpu_frames(&display->gpu) == display->gx_frames_taken) {
         return publish_xfb(display);
      }
      /* The frame, TMEM and the builder are the worker's until it is idle;
       * it stays idle while this thread is here. */
      wii_gpu_sync(&display->gpu);
   }
   /* Held until a retrace: a picture replaced before one is never seen. */
   const gx_frame *frame = wii_gpu_take_shown_frame(
      &display->gpu, wii_vi_next_event(&display->machine->vi) != UINT64_MAX);
   if (!frame) {
      return publish_xfb(display);
   }
   display->gx_frames_taken = wii_gpu_frames(&display->gpu);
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
   vm_display_slot *slot = message.message;
   slot->dump = vm_frame_dump_take(&display->dump, &display->gpu);
   slot->frame = wii_gpu_exchange_frame(&display->gpu, slot->frame);
   const OSTime textures_start = OSGetSystemTime();
   display->publish_copy += textures_start - copy_start;
   /* The texels: the presenting thread must not read guest memory. Only the
    * images the renderer does not hold are decoded (the cache lists them). */
   OSLockMutex(&display->texture_lock);
   gx_frame_textures_build_cached(&slot->textures, slot->frame, &display->gpu.builder,
                                  slot->pool, VM_TEXTURE_POOL_SIZE,
                                  &display->texture_cache);
   display->texture_failures += slot->textures.failed;
   display->texture_hits += slot->textures.cached;
   const OSTime textures_end = OSGetSystemTime();
   display->publish_textures += textures_end - textures_start;
   OSUnlockMutex(&display->texture_lock);
   if (slot->dump) {
      display->dump.wait_ticks = copy_start - wait_start;
      display->dump.exchange_ticks = textures_start - copy_start;
      display->dump.texture_ticks = textures_end - textures_start;
      vm_frame_dump_collect(&display->dump, &slot->textures, &display->gpu.builder);
   }
   OSSendMessage(&display->ready_slots, &message, OS_MESSAGE_FLAGS_BLOCKING);
   display->published++;
   count_picture(display);
   return true;
}

bool
vm_display_set_shaders(vm_display *display, gx_shader_cache *cache,
                       GX2VertexShader *const vertex[GX2_RENDERER_VERTEX_SHADERS],
                       const GX2PixelShader *copy)
{
   const OSTime start = OSGetSystemTime();
   const bool ok = display->have_renderer &&
                   gx2_renderer_set_tev(&display->renderer, cache, vertex, copy);
   display->set_shaders_us = (uint32_t) OSTicksToMicroseconds(OSGetSystemTime() - start);
   return ok;
}

void
vm_display_invalidate_texture(vm_display *display, uint32_t address)
{
   if (display) {
      OSLockMutex(&display->texture_lock);
      gx_texture_cache_invalidate(&display->texture_cache, address);
      OSUnlockMutex(&display->texture_lock);
   }
}

/* Prepare @p target (once) as a linear copy of @p buffer's size and format;
 * false means the screen falls back to the clear colour. */
static bool
xfb_target_ready(vm_xfb_target *target, const GX2ColorBuffer *buffer)
{
   const GX2Surface *dst = &buffer->surface;

   if (target->failed) {
      return false;
   }
   if (target->memory) {
      return true;
   }
   if (dst->format != GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8 || dst->aa != GX2_AA_MODE1X ||
       dst->width == 0 || dst->height == 0) {
      target->failed = true;
      return false;
   }
   memset(&target->surface, 0, sizeof(target->surface));
   target->surface.dim = GX2_SURFACE_DIM_TEXTURE_2D;
   target->surface.width = dst->width;
   target->surface.height = dst->height;
   target->surface.depth = 1;
   target->surface.mipLevels = 1;
   target->surface.format = GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8;
   target->surface.aa = GX2_AA_MODE1X;
   target->surface.use = GX2_SURFACE_USE_TEXTURE;
   target->surface.tileMode = GX2_TILE_MODE_LINEAR_ALIGNED;
   GX2CalcSurfaceSizeAndAlignment(&target->surface);
   target->memory = MEMAllocFromDefaultHeapEx(target->surface.imageSize,
                                              (int32_t) target->surface.alignment);
   if (!target->memory) {
      target->failed = true;
      return false;
   }
   target->surface.image = target->memory;
   target->shown = 0;
   return true;
}

/* Show the current XFB picture on one screen. */
static bool
present_xfb(vm_display *display, vm_xfb_target *target, GX2ColorBuffer *buffer)
{
   const vm_xfb_image *image = display->xfb_current;

   if (!image || !xfb_target_ready(target, buffer)) {
      return false;
   }
   if (target->shown != display->xfb_generation) {
      const size_t pitch = (size_t) target->surface.pitch * 4u;
      uint32_t *pixels = target->memory;
      wii_vi_rect rect;

      /* Opaque black around the picture, when its size changes. */
      if (target->width != image->width || target->height != image->height) {
         for (size_t i = 0; i < (size_t) target->surface.pitch * target->surface.height; i++) {
            pixels[i] = 0x000000FFu;
         }
         target->width = image->width;
         target->height = image->height;
      }
      if (wii_vi_fit(image->width, image->height, target->surface.width,
                     target->surface.height, &rect)) {
         wii_vi_blit(image->pixels, image->width, image->height,
                     (size_t) image->width * 4u, target->memory, pitch, &rect);
      }
      GX2Invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE, target->memory,
                    target->surface.imageSize);
      target->shown = display->xfb_generation;
   }
   GX2CopySurface(&target->surface, 0, 0, &buffer->surface, 0, 0);
   return true;
}

/* Remember which part of the EFB the frame's last copy to the XFB took. */
static void
note_shown_efb(vm_display *display, const gx_frame *frame)
{
   for (uint32_t i = frame->copy_count; i-- > 0;) {
      const gx_efb_copy *copy = &frame->copies[i];
      if (copy->to_xfb) {
         display->efb_shown = (vm_rect) { (float) copy->src_x, (float) copy->src_y,
                                          (float) copy->width, (float) copy->height };
         return;
      }
   }
}

/* Place the shown part of the EFB on a screen (gx/screen.h). */
static bool
place_efb(const vm_display *display, uint32_t width, uint32_t height, float aspect,
          gx_screen_view *view)
{
   const gx_screen_rect shown = { display->efb_shown.x, display->efb_shown.y,
                                  display->efb_shown.width, display->efb_shown.height };
   return gx_screen_place(width, height, aspect, &shown, view);
}

bool
vm_display_screen(const vm_display *display, bool tv, vm_display_target *target)
{
   /* The console's setting: a 4:3 TV gets the same wide buffer. */
   const float aspect = !tv ? 854.0f / 480.0f
                        : GX2GetSystemTVAspectRatio() == GX2_ASPECT_RATIO_16_9 ? 16.0f / 9.0f
                                                                              : 4.0f / 3.0f;
   target->color = tv ? WHBGfxGetTVColourBuffer() : WHBGfxGetDRCColourBuffer();
   target->depth = tv ? WHBGfxGetTVDepthBuffer() : WHBGfxGetDRCDepthBuffer();
   return place_efb(display, target->color->surface.width, target->color->surface.height,
                    aspect, &target->view);
}

/* Draw the guest's frame on one screen. */
static void
draw_efb(vm_display *display, bool tv)
{
   vm_display_target target;
   if (vm_display_screen(display, tv, &target)) {
      gx2_renderer_draw(&display->renderer, target.color, target.depth, &target.view);
   }
}

bool
vm_display_enable_dump(vm_display *display)
{
   return display->have_renderer && vm_frame_dump_init(&display->dump, &display->gpu);
}

bool
vm_display_dump_frame(vm_display *display)
{
   return vm_frame_dump_request(&display->dump, &display->gpu);
}

bool
vm_display_gamepad_picture(const vm_display *display, vm_rect *picture)
{
   const float width = 854.0f;
   const float height = 480.0f;

   if (display->xfb_mode && display->xfb_current) {
      wii_vi_rect rect;
      if (!wii_vi_fit(display->xfb_current->width, display->xfb_current->height,
                      (uint32_t) width, (uint32_t) height, &rect)) {
         return false;
      }
      *picture = (vm_rect) { (float) rect.x, (float) rect.y, (float) rect.width,
                             (float) rect.height };
      return true;
   }
   if (display->efb_shown.width <= 0.0f) {
      return false;
   }
   gx_screen_view view;
   if (!place_efb(display, (uint32_t) width, (uint32_t) height, width / height, &view)) {
      return false;
   }
   *picture = (vm_rect) { view.picture.x, view.picture.y, view.picture.width,
                          view.picture.height };
   return true;
}

/* Make the textures the frame copies from the EFB, once its shaders are ready:
 * one that is still being compiled would leave its fallback in them for good.
 * This thread is the one that takes in finished shaders, so it cannot block
 * here; false means to keep the frame and ask again at the next refresh. */
static bool
make_copies(vm_display *display)
{
   gx2_renderer *renderer = &display->renderer;
   if (!display->have_renderer || !gx2_renderer_copies_due(renderer)) {
      return true;
   }
   const OSTime waited = OSGetSystemTime() - display->copy_start;
   if (!gx2_renderer_copies_ready(renderer) &&
       waited < OSMillisecondsToTicks(VM_DISPLAY_COPY_WAIT_MS)) {
      return false;
   }
   display->copy_wait_ms += (uint32_t) OSTicksToMilliseconds(waited);
   display->drawing = 1;
   gx2_renderer_make_copies(renderer);
   display->drawing = 0;
   return true;
}

void
vm_display_present(vm_display *display, const float rgb[3])
{
   OSMessage message;
   if (display->dump.busy) {
      vm_frame_dump_continue(display);
      __atomic_add_fetch(&display->presented, 1u, __ATOMIC_RELEASE);
      return;
   }
   bool changed = display->layer.changed ||
                  memcmp(display->shown_rgb, rgb, sizeof(display->shown_rgb)) != 0;
   /* The next frame waits while this one's copies are still to be made. */
   if (make_copies(display) &&
       OSReceiveMessage(&display->ready_slots, &message, OS_MESSAGE_FLAGS_NONE)) {
      if (display->have_renderer) {
         const vm_display_slot *slot = message.message;
         note_shown_efb(display, slot->frame);
         const OSTime start = OSGetSystemTime();
         OSLockMutex(&display->texture_lock);
         display->drawing = 1;
         gx2_renderer_upload(&display->renderer, slot->frame, &slot->textures,
                             &display->texture_cache);
         display->drawing = 0;
         OSUnlockMutex(&display->texture_lock);
         const OSTime taken = OSGetSystemTime() - start;
         const uint32_t us = (uint32_t) OSTicksToMicroseconds(taken);
         if (us > display->max_upload_us) {
            display->max_upload_us = us;
         }
         if (slot->dump) {
            vm_frame_dump_begin(display, &message, rgb, taken);
            return;
         }
      }
      /* The renderer copied what it needs: the slot can be refilled. */
      OSSendMessage(&display->free_slots, &message, OS_MESSAGE_FLAGS_BLOCKING);
      display->copy_start = OSGetSystemTime();
      make_copies(display);
      display->xfb_mode = false;
      changed = true;
   }
   /* The newest XFB picture replaces the one held; the older goes back. */
   while (OSReceiveMessage(&display->xfb_ready, &message, OS_MESSAGE_FLAGS_NONE)) {
      if (display->xfb_current) {
         OSMessage back = { .message = display->xfb_current };
         OSSendMessage(&display->xfb_free, &back, OS_MESSAGE_FLAGS_BLOCKING);
      }
      display->xfb_current = message.message;
      display->xfb_generation++;
      display->xfb_mode = true;
      changed = true;
      vm_frame_dump_xfb(display, display->xfb_current->pixels, display->xfb_current->width,
                        display->xfb_current->height);
   }
   /* Drawing takes time from the guest, which shares this core. With nothing
    * new the last picture stays up; an occasional redraw shows a shader that
    * finished compiling, and repairs the screen after the HOME Menu. */
   if (!changed && display->unchanged < VM_DISPLAY_REDRAW_INTERVAL - 1u) {
      display->unchanged++;
      display->redraws_skipped++;
      GX2WaitForVsync();
      __atomic_add_fetch(&display->presented, 1u, __ATOMIC_RELEASE);
      return;
   }
   display->unchanged = 0;
   display->layer.changed = false;
   if (display->layer.draw) {
      display->layer.describe(display->layer.ctx);
   }
   memcpy(display->shown_rgb, rgb, sizeof(display->shown_rgb));
   const bool show_xfb = display->xfb_mode && display->xfb_current;
   bool shown = false;

   const uint32_t refresh = display->presented + 1u;
   const uint32_t tev_before = display->renderer.tev_draws;
   OSTime marks[5];
   marks[0] = OSGetSystemTime();
   WHBGfxBeginRender(); /* may wait for the last swap */
   const OSTime draw_start = OSGetSystemTime();
   display->drawing = 1;
   WHBGfxBeginRenderDRC();
   WHBGfxClearColor(rgb[0], rgb[1], rgb[2], 1.0f);
   if (show_xfb) {
      shown |= present_xfb(display, &display->xfb_targets[1], WHBGfxGetDRCColourBuffer());
   } else if (display->have_renderer) {
      draw_efb(display, false);
   }
   if (display->layer.draw) {
      WHBGfxBeginRenderDRC(); /* the GPU state again: copying an XFB changes it */
      display->layer.draw(display->layer.ctx, false);
   }
   WHBGfxFinishRenderDRC();
   marks[1] = OSGetSystemTime();
   WHBGfxBeginRenderTV();
   WHBGfxClearColor(rgb[0], rgb[1], rgb[2], 1.0f);
   if (show_xfb) {
      shown |= present_xfb(display, &display->xfb_targets[0], WHBGfxGetTVColourBuffer());
   } else if (display->have_renderer) {
      draw_efb(display, true);
   }
   if (display->layer.draw) {
      WHBGfxBeginRenderTV();
      display->layer.draw(display->layer.ctx, true);
   }
   WHBGfxFinishRenderTV();
   marks[2] = OSGetSystemTime();
   display->drawing = 0;
   display->draw_time += marks[2] - draw_start;
   /* How long the GPU takes to run this refresh's commands. */
   GX2Flush();
   GX2DrawDone();
   marks[3] = OSGetSystemTime();
   WHBGfxFinishRender();
   marks[4] = OSGetSystemTime();
   display->gpu_us += (uint32_t) OSTicksToMicroseconds(marks[3] - marks[2]);
   display->drawn++;
   for (unsigned p = 0; p < 4; p++) {
      const uint32_t us = (uint32_t) OSTicksToMicroseconds(marks[p + 1] - marks[p]);
      if (us > display->phase_max_us[p]) {
         display->phase_max_us[p] = us;
         display->phase_max_at[p] = refresh;
      }
   }
   if (shown) {
      display->xfb_presented++;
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
   const wii_vi *vi = &display->machine->vi;
   const int used = snprintf(out, size,
                   "gx primitives=%u vertices=%u lists=%u draw_done=%u frames=%u "
                   "unknown=%u lost=%u dropped_draws=%u\n"
                   "gx_draws limit=%u peak=%u general_vertices=%llu\n"
                   "vi interrupts=%u xfb_published=%u xfb_skipped=%u "
                   "xfb_unsupported=%u xfb_held=%u xfb_presented=%u xfb_fallback=%u%u\n",
                   c->primitives, c->vertices, c->lists, c->draw_done,
                   display->gpu.frames_completed, c->unknown,
                   display->gpu.capture.lost_bytes, display->gpu.dropped_draws,
                   (unsigned) display->gpu.builder.draw_limit,
                   (unsigned) display->gpu.builder.peak_draws,
                   (unsigned long long) display->gpu.builder.general_vertices, vi->interrupts,
                   display->xfb_published, display->xfb_skipped,
                   display->xfb_unsupported, display->xfb_held,
                   __atomic_load_n(&display->xfb_presented, __ATOMIC_ACQUIRE),
                   display->xfb_targets[0].failed ? 1u : 0u,
                   display->xfb_targets[1].failed ? 1u : 0u);
   if (!display->gx.ran || used < 0 || (size_t) used >= size) {
      return used;
   }
   const int more = snprintf(
      out + used, size - (size_t) used,
      "gx_thread core=%u bytes=%llu services=%u hand_overs=%u wake_us=%llu room_waits=%u "
      "sync_waits=%u busy_ms=%llu\n",
      display->gx.core, (unsigned long long) display->gpu.worker.bytes,
      display->gpu.worker.services, display->gpu.worker.hand_overs,
      (unsigned long long) OSTicksToMicroseconds(display->gx.waking),
      display->gpu.worker.room_waits,
      display->gpu.worker.sync_waits,
      (unsigned long long) OSTicksToMilliseconds(display->gx.busy));
   return more < 0 ? used : used + more;
}

void
vm_display_free(vm_display *display)
{
   vm_display_stop_gx_worker(display);
   for (unsigned i = 0; i < 2; i++) {
      if (display->xfb_targets[i].memory) {
         MEMFreeToDefaultHeap(display->xfb_targets[i].memory);
         display->xfb_targets[i].memory = NULL;
      }
   }
   vm_frame_dump_free(&display->dump);
   if (display->have_renderer) {
      gx2_renderer_free(&display->renderer);
      display->have_renderer = false;
   }
}
