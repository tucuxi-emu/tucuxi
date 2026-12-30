/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "debug_overlay.h"

#include <string.h>

#include <coreinit/memory.h>
#include <coreinit/time.h>
#include <gx2/registers.h>
#include <whb/gfx.h>
#include <whb/log.h>

#include "vm/canvas_gx2.h"
#include "vm/overlay.h"
#include "vm/ttf.h"

/* Holds the characters used, at the sizes of both screens. */
#define GLYPH_SIDE 512u
/* The canvas wants an image texture; nothing here uses it. */
#define IMAGE_SIDE 8u
#define UPDATE_MS 500u

static struct
{
   wii_overlay_config config;
   bool wanted;
   vm_display *display;           /* NULL until it draws */
   const vm_profiler *profiler;
   vm_canvas_gx2 gx2;
   vm_ttf font;
   vm_canvas canvas[2];           /* GamePad, TV */
   vm_overlay_sample last;
   OSTime next;                   /* when to look again */
   uint32_t busy;                 /* low word of the worker's time, last seen */
   uint32_t decode_us;
   char text[VM_OVERLAY_LINES][VM_OVERLAY_TEXT];
   unsigned lines;
} s_overlay;

static bool
on_screen(bool tv)
{
   const wii_overlay_screens screens = s_overlay.config.screens;
   return screens == WII_OVERLAY_BOTH || (screens == WII_OVERLAY_TV) == tv;
}

/* The counters belong to other threads. They are words that only grow, so a
 * read is at worst a moment old; of the 64-bit ones only the low word is
 * read. */
static void
take_sample(vm_overlay_sample *sample)
{
   const vm_display *display = s_overlay.display;
   memset(sample, 0, sizeof(*sample));
   sample->time_us = (uint32_t) OSTicksToMicroseconds(OSGetSystemTime());
   sample->ticks = (uint32_t) display->machine->cpu.tb;
   sample->pictures = display->gpu.frames_published + display->xfb_published;
   sample->vertices = display->gpu.counts.vertices;
   sample->dropped = display->gpu.dropped_draws;
   const uint32_t busy = (uint32_t) display->gx.busy;
   s_overlay.decode_us += (uint32_t) OSTicksToMicroseconds((OSTime) (busy - s_overlay.busy));
   s_overlay.busy = busy;
   sample->decode_us = s_overlay.decode_us;
   for (unsigned i = 0; i < WII_PROFILE_PHASES; i++) {
      sample->phases[i] = s_overlay.profiler->profile.samples[i];
   }
   sample->draws = display->renderer.draw_count;
   sample->peak_draws = display->gpu.builder.peak_draws;
   sample->draw_limit = display->gpu.builder.draw_limit;
}

static void
describe(void *ctx)
{
   (void) ctx;
   vm_ttf_begin_frame(&s_overlay.font);
   for (unsigned tv = 0; tv < 2; tv++) {
      const GX2ColorBuffer *target = tv ? WHBGfxGetTVColourBuffer() : WHBGfxGetDRCColourBuffer();
      vm_canvas *canvas = &s_overlay.canvas[tv];
      vm_canvas_begin(canvas, &s_overlay.font.font, target->surface.width,
                      target->surface.height, VM_OVERLAY_WIDTH, VM_OVERLAY_HEIGHT);
      if (on_screen(tv != 0u)) {
         vm_overlay_draw(canvas, s_overlay.config.corner, s_overlay.text, s_overlay.lines);
      }
   }
   s_overlay.gx2.glyphs.changed |= s_overlay.font.changed;
   s_overlay.font.changed = false;
}

static void
draw(void *ctx, bool tv)
{
   (void) ctx;
   GX2SetColorBuffer(tv ? WHBGfxGetTVColourBuffer() : WHBGfxGetDRCColourBuffer(),
                     GX2_RENDER_TARGET_0);
   vm_canvas_gx2_draw(&s_overlay.gx2, &s_overlay.canvas[tv ? 1 : 0]);
}

void
debug_overlay_request(vm_shader_compiler *compiler, const wii_overlay_config *config)
{
   s_overlay.config = *config;
   s_overlay.wanted = vm_overlay_wanted(config);
   if (s_overlay.wanted) {
      compiler->extra_source[0] = vm_canvas_vertex_glsl;
      compiler->extra_source[1] = vm_canvas_pixel_glsl;
   }
}

static void
release(void)
{
   for (unsigned i = 0; i < 2; i++) {
      vm_canvas_gx2_free_vertices(s_overlay.canvas[i].vertices);
      s_overlay.canvas[i].vertices = NULL;
   }
   vm_canvas_gx2_free(&s_overlay.gx2);
}

void
debug_overlay_start(vm_shader_compiler *compiler, vm_display *display,
                    const vm_profiler *profiler)
{
   if (!s_overlay.wanted) {
      return;
   }
   GX2VertexShader *vertex = compiler->extra_vertex;
   GX2PixelShader *pixel = compiler->extra_pixel;
   if (!vertex || !pixel) {
      WHBLogPrintf("vm_test: no overlay: its shaders did not compile: %s", compiler->log);
      return;
   }
   compiler->extra_vertex = NULL;
   compiler->extra_pixel = NULL;
   char error[128] = "";
   if (!vm_canvas_gx2_init_compiled(&s_overlay.gx2, vertex, pixel, GLYPH_SIDE, IMAGE_SIDE,
                                    IMAGE_SIDE, error, sizeof(error))) {
      WHBLogPrintf("vm_test: no overlay: %s", error);
      return;
   }
   for (unsigned i = 0; i < 2; i++) {
      vm_canvas_init(&s_overlay.canvas[i], vm_canvas_gx2_alloc_vertices(VM_OVERLAY_VERTICES),
                     VM_OVERLAY_VERTICES);
   }
   void *font = NULL;
   uint32_t size = 0;
   const vm_canvas_texture *glyphs = &s_overlay.gx2.glyphs;
   if (!s_overlay.canvas[0].vertices || !s_overlay.canvas[1].vertices ||
       !OSGetSharedData(OS_SHAREDDATATYPE_FONT_STANDARD, 0, &font, &size) ||
       !vm_ttf_init(&s_overlay.font, font, size, glyphs->pixels, glyphs->width, glyphs->height,
                    glyphs->pitch)) {
      WHBLogPrint("vm_test: no overlay: no memory or no font");
      release();
      return;
   }
   s_overlay.display = display;
   s_overlay.profiler = profiler;
   take_sample(&s_overlay.last);
   s_overlay.next = OSGetSystemTime() + OSMillisecondsToTicks(UPDATE_MS);
   display->layer = (vm_display_layer) { .describe = describe, .draw = draw, .changed = true };
   WHBLogPrint("vm_test: overlay on");
}

void
debug_overlay_update(void)
{
   if (!s_overlay.display || OSGetSystemTime() < s_overlay.next) {
      return;
   }
   vm_overlay_sample now;
   take_sample(&now);
   s_overlay.lines = vm_overlay_text(&s_overlay.config, &s_overlay.last, &now, s_overlay.text);
   s_overlay.last = now;
   s_overlay.next = OSGetSystemTime() + OSMillisecondsToTicks(UPDATE_MS);
   s_overlay.display->layer.changed = true;
}

void
debug_overlay_free(void)
{
   if (!s_overlay.display) {
      return;
   }
   memset(&s_overlay.display->layer, 0, sizeof(s_overlay.display->layer));
   s_overlay.display = NULL;
   vm_ttf_free(&s_overlay.font);
   release();
}
