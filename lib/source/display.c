/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/display.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
      reason = wii_cpu_run(cpu, VM_CHUNK_STEPS);
      slice += VM_CHUNK_STEPS;
   } while (reason == WII_HALT_STEP_LIMIT && slice < VM_SLICE_STEPS &&
            display->gpu.frames_completed == frames_before);
   perf->guest += OSGetSystemTime() - slice_start;
   perf->refreshes++;
   display->executed += slice;
   return reason;
}

void
vm_display_present(vm_display *display, const float rgb[3])
{
   const gx_frame *frame = wii_gpu_take_frame(&display->gpu);
   if (frame && display->have_renderer) {
      gx2_renderer_upload(&display->renderer, frame);
   }

   WHBGfxBeginRender();
   WHBGfxBeginRenderTV();
   WHBGfxClearColor(rgb[0], rgb[1], rgb[2], 1.0f);
   if (display->have_renderer) {
      gx2_renderer_draw(&display->renderer, WHBGfxGetTVColourBuffer());
   }
   WHBGfxFinishRenderTV();
   WHBGfxBeginRenderDRC();
   WHBGfxClearColor(rgb[0], rgb[1], rgb[2], 1.0f);
   if (display->have_renderer) {
      gx2_renderer_draw(&display->renderer, WHBGfxGetDRCColourBuffer());
   }
   WHBGfxFinishRenderDRC();
   WHBGfxFinishRender();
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
