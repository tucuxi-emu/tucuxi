/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/frame_dump.h"

#include <malloc.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include <coreinit/cache.h>
#include <coreinit/memdefaultheap.h>
#include <gx2/event.h>
#include <gx2/mem.h>
#include <gx2/state.h>
#include <gx2/surface.h>
#include <whb/gfx.h>
#include <whb/log.h>

#ifdef VM_HAVE_ZLIB
#include <zlib.h>
#endif

#include "gx/shader_id.h"
#include "gx/tev_glsl.h"
#include "gx/texture_image.h"
#include "vm/build.h"
#include "vm/display.h"
#include "vm/session.h"

/* vm_frame_dump.state: who may touch the dump. */
enum
{
   STATE_IDLE = 0,
   STATE_WANTED, /* the guest's thread takes the next frame */
   STATE_TAKEN   /* the presenting thread has it until it is done */
};

/* vm_frame_dump.stage */
enum
{
   STAGE_SHADERS = 0, /* waiting for them */
   STAGE_EFB,
   STAGE_WHOLE,
   STAGE_GAMEPAD,
   STAGE_TV,
   STAGE_END
};

#define FILE_BUFFER_SIZE (128u * 1024u)
/* A pixel of the largest screen for `rows`, and the packer's room. */
#define LARGEST_PICTURE (1920u * 1080u * 4u)
#define GLSL_SIZE (64u * 1024u)
#define WHOLE_RUNS 3u

static uint64_t
log_clock(void)
{
   return (uint64_t) OSGetSystemTime();
}

static uint32_t
to_ns(OSTime ticks)
{
   const uint64_t ns = (uint64_t) OSTicksToNanoseconds(ticks);
   return ns > UINT32_MAX ? UINT32_MAX : (uint32_t) ns;
}

bool
vm_frame_dump_init(vm_frame_dump *dump, wii_gpu *gpu)
{
   for (unsigned i = 0; i < 2; i++) {
      uint8_t *bytes = malloc(VM_FRAME_DUMP_COMMANDS);
      gx_command_time *times = malloc(VM_FRAME_DUMP_TIMES * sizeof(*times));
      gx_command_log_init(&dump->logs[i], bytes, bytes ? VM_FRAME_DUMP_COMMANDS : 0u, times,
                          times ? VM_FRAME_DUMP_TIMES : 0u);
      if (!bytes || !times) {
         vm_frame_dump_free(dump);
         return false;
      }
   }
   wii_gpu_set_logs(gpu, dump->logs, log_clock);
   dump->ready = true;
   return true;
}

bool
vm_frame_dump_request(vm_frame_dump *dump, wii_gpu *gpu)
{
   if (!dump->ready || __atomic_load_n(&dump->state, __ATOMIC_ACQUIRE) != STATE_IDLE) {
      return false;
   }
   __atomic_store_n(&dump->state, STATE_WANTED, __ATOMIC_RELEASE);
   wii_gpu_want_log(gpu);
   return true;
}

/* Both threads can find something to dump; one gets it. */
static bool
take_state(vm_frame_dump *dump)
{
   uint32_t expected = STATE_WANTED;
   return __atomic_compare_exchange_n(&dump->state, &expected, STATE_TAKEN, false,
                                      __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

bool
vm_frame_dump_take(vm_frame_dump *dump, wii_gpu *gpu)
{
   if (!dump->ready || !gpu->logging) {
      return false;
   }
   const gx_command_log *log = wii_gpu_take_log(gpu);
   if (!log || !take_state(dump)) {
      return false;
   }
   dump->log = log;
   return true;
}

void
vm_frame_dump_collect(vm_frame_dump *dump, const gx_frame_textures *textures,
                      const gx_frame_builder *builder)
{
   for (uint32_t i = 0; i < textures->count; i++) {
      const gx_frame_texture *source = &textures->textures[i];
      vm_frame_dump_texture *texture = &dump->textures[i];
      *texture = (vm_frame_dump_texture) { NULL, 0 };
      if (source->state == GX_FRAME_TEXTURE_EFB) {
         continue; /* never in guest memory */
      }
      const size_t size = gx_texture_image_rgba_size(&source->map);
      uint8_t *texels = size != 0 ? malloc(size) : NULL;
      if (!texels) {
         continue;
      }
      const OSTime start = OSGetSystemTime();
      if (gx_frame_builder_decode_texture(builder, &source->map, texels, size)) {
         texture->texels = texels;
      } else {
         free(texels);
      }
      texture->ticks = OSGetSystemTime() - start;
   }
}

/* The file. */

static bool
file_write(void *user, const void *bytes, size_t size)
{
   vm_frame_dump *dump = user;
   return fwrite(bytes, 1, size, dump->file) == size;
}

#ifdef VM_HAVE_ZLIB
static size_t
file_pack(void *user, const void *bytes, size_t size, void *out, size_t room)
{
   vm_frame_dump *dump = user;
   z_stream *stream = dump->packer;
   if (!stream || deflateReset(stream) != Z_OK) {
      return 0;
   }
   stream->next_in = (Bytef *) bytes;
   stream->avail_in = (uInt) size;
   stream->next_out = out;
   stream->avail_out = (uInt) room;
   return deflate(stream, Z_FINISH) == Z_STREAM_END ? room - stream->avail_out : 0;
}
#endif

__attribute__((format(printf, 2, 3))) static void
line(vm_frame_dump *dump, const char *format, ...)
{
   char text[1024];
   va_list args;
   va_start(args, format);
   const int length = vsnprintf(text, sizeof(text) - 1u, format, args);
   va_end(args);
   if (length < 0) {
      return;
   }
   strcat(text, "\n");
   gx_dump_text(&dump->dump, text);
}

static void
readback_close(vm_frame_dump_readback *readback)
{
   for (unsigned i = 0; i < 2; i++) {
      if (readback->memory[i]) {
         MEMFreeToDefaultHeap(readback->memory[i]);
      }
   }
   memset(readback, 0, sizeof(*readback));
}

/* Free what one file needs. */
static void
close_file(vm_frame_dump *dump)
{
   if (dump->file) {
      fclose(dump->file);
      dump->file = NULL;
   }
#ifdef VM_HAVE_ZLIB
   if (dump->packer) {
      deflateEnd(dump->packer);
   }
#endif
   free(dump->packer);
   dump->packer = NULL;
   free(dump->file_buffer);
   dump->file_buffer = NULL;
   free(dump->rows);
   dump->rows = NULL;
   free(dump->dump.scratch);
   dump->dump.scratch = NULL;
   readback_close(&dump->readback);
   for (unsigned i = 0; i < GX_FRAME_MAX_TEXTURES; i++) {
      free(dump->textures[i].texels);
      dump->textures[i].texels = NULL;
   }
}

static bool
open_file(vm_frame_dump *dump)
{
   char path[320];
   dump->file = NULL;
   dump->started = OSGetSystemTime();
   dump->steps = 0;
   for (unsigned n = 1; n < 100u && !dump->file; n++) {
      snprintf(dump->name, sizeof(dump->name), "frame-%02u.tfd", n);
      vm_session_file(dump->name, path, sizeof(path));
      dump->file = fopen(path, "wbx"); /* never over an older one */
   }
   dump->rows = malloc(LARGEST_PICTURE);
   if (!dump->file || !dump->rows) {
      WHBLogPrintf("frame dump: %s", dump->file ? "no memory" : "cannot make the file");
      dump->name[0] = '\0';
      return false;
   }
   dump->file_buffer = memalign(0x40, FILE_BUFFER_SIZE);
   if (dump->file_buffer) {
      setvbuf(dump->file, dump->file_buffer, _IOFBF, FILE_BUFFER_SIZE);
   }
   dump->dump = (gx_dump) {
      .write = file_write, .user = dump, .limit = VM_FRAME_DUMP_LIMIT
   };
#ifdef VM_HAVE_ZLIB
   dump->packer = calloc(1, sizeof(z_stream));
   dump->dump.scratch = malloc(LARGEST_PICTURE);
   if (dump->packer && dump->dump.scratch &&
       deflateInit(dump->packer, Z_BEST_SPEED) == Z_OK) {
      dump->dump.scratch_size = LARGEST_PICTURE;
      dump->dump.pack = file_pack;
   }
#endif
   WHBLogPrintf("frame dump: %s", dump->name);
   gx_dump_start(&dump->dump);
   line(dump, "dump build=%s ticks_per_second=%u", VM_BUILD_SUFFIX[0] ? "dev" : "release",
        (unsigned) OSTimerClockSpeed);
   return true;
}

static void
finish_file(vm_frame_dump *dump)
{
   line(dump, "end steps=%u ms=%u omitted=%u", dump->steps,
        (unsigned) OSTicksToMilliseconds(OSGetSystemTime() - dump->started),
        dump->dump.omitted);
   const bool failed = dump->dump.failed;
   WHBLogPrintf("frame dump: %s, %u steps, %u KB%s", dump->name, dump->steps,
                (unsigned) (dump->dump.written / 1024u), failed ? ", WRITE ERROR" : "");
   close_file(dump);
   dump->finished++;
   __atomic_store_n(&dump->state, STATE_IDLE, __ATOMIC_RELEASE);
}

/* Reading the graphics chip's surfaces. */

static bool
readback_open(vm_frame_dump_readback *readback, uint32_t width, uint32_t height,
              GX2SurfaceFormat format)
{
   GX2Surface *surface = &readback->surface;
   readback_close(readback);
   surface->dim = GX2_SURFACE_DIM_TEXTURE_2D;
   surface->width = width;
   surface->height = height;
   surface->depth = 1;
   surface->mipLevels = 1;
   surface->format = format;
   surface->aa = GX2_AA_MODE1X;
   surface->use = (GX2SurfaceUse) (GX2_SURFACE_USE_TEXTURE | GX2_SURFACE_USE_COLOR_BUFFER);
   surface->tileMode = GX2_TILE_MODE_LINEAR_ALIGNED;
   GX2CalcSurfaceSizeAndAlignment(surface);
   for (unsigned i = 0; i < 2; i++) {
      readback->memory[i] =
         MEMAllocFromDefaultHeapEx(surface->imageSize, (int32_t) surface->alignment);
      if (!readback->memory[i]) {
         readback_close(readback);
         return false;
      }
      memset(readback->memory[i], 0, surface->imageSize);
      DCFlushRange(readback->memory[i], surface->imageSize);
   }
   return true;
}

/* Copy a surface of the same size; the copy before it stays too. Overwrites
 * the GPU's state. */
static const uint32_t *
readback_take(vm_frame_dump_readback *readback, const GX2Surface *source, bool depth)
{
   readback->now ^= 1u;
   uint8_t *memory = readback->memory[readback->now];
   readback->surface.image = memory;
   GX2Surface from = *source;
   from.format = readback->surface.format; /* depth as plain floats */
   GX2Invalidate((GX2InvalidateMode) ((depth ? GX2_INVALIDATE_MODE_DEPTH_BUFFER
                                             : GX2_INVALIDATE_MODE_COLOR_BUFFER) |
                                      GX2_INVALIDATE_MODE_TEXTURE),
                 from.image, from.imageSize);
   GX2CopySurface(&from, 0, 0, &readback->surface, 0, 0);
   GX2Invalidate(GX2_INVALIDATE_MODE_COLOR_BUFFER, memory, readback->surface.imageSize);
   GX2DrawDone();
   DCInvalidateRange(memory, readback->surface.imageSize);
   return (const uint32_t *) memory;
}

/* Write a part of the last copy. */
static void
write_part(vm_frame_dump *dump, const char tag[4], uint32_t screen, uint32_t step,
           const gx_dump_rect *rect)
{
   const vm_frame_dump_readback *readback = &dump->readback;
   const gx_dump_numbers numbers = {
      { screen, step, rect->x, rect->y, rect->width, rect->height }
   };
   const size_t size = (size_t) rect->width * rect->height * 4u;
   if (size == 0 || size > LARGEST_PICTURE) {
      return;
   }
   gx_dump_cut((const uint32_t *) readback->memory[readback->now], readback->surface.pitch,
               rect, dump->rows);
   gx_dump_chunk(&dump->dump, tag, &numbers, dump->rows, size);
}

/* Write all of a surface: the picture that the steps after it change. */
static void
write_all(vm_frame_dump *dump, const char tag[4], uint32_t screen, uint32_t step,
          const GX2Surface *source, bool depth)
{
   const gx_dump_rect all = { 0, 0, source->width, source->height };
   readback_take(&dump->readback, source, depth);
   write_part(dump, tag, screen, step, &all);
}

/* Steps. Each is timed from step_begin(): the CPU's part up to step_end(), then
 * the wait for the chip. */

static void
step_begin(vm_frame_dump *dump)
{
   GX2DrawDone();
   dump->step_start = OSGetSystemTime();
}

/* End a step: its line, and what it changed on `source`. */
static void
step_end(vm_frame_dump *dump, uint32_t screen, const char *what, uint32_t index,
         const GX2Surface *source)
{
   const OSTime issued = OSGetSystemTime();
   GX2DrawDone();
   const OSTime done = OSGetSystemTime();
   gx_dump_rect rect = { 0, 0, 0, 0 };
   uint32_t changed = 0;
   if (dump->readback.memory[0]) {
      const uint32_t *before =
         (const uint32_t *) dump->readback.memory[dump->readback.now];
      const uint32_t *after = readback_take(&dump->readback, source, false);
      changed = gx_dump_changed(before, after, source->width, source->height,
                                dump->readback.surface.pitch, &rect);
   }
   line(dump, "step screen=%u step=%u what=%s index=%u cpu_ns=%u chip_ns=%u changed=%u "
              "rect=%u,%u,%u,%u",
        screen, dump->step, what, index, to_ns(issued - dump->step_start),
        to_ns(done - issued), changed, rect.x, rect.y, rect.width, rect.height);
   write_part(dump, "PICT", screen, dump->step, &rect);
   dump->step++;
   dump->steps++;
}

/* Describing the frame. */

static void
write_guest_side(vm_frame_dump *dump, const gx_frame *frame, OSTime upload_ticks)
{
   const gx_command_log *log = dump->log;
   uint64_t draw_ticks = 0;
   for (uint32_t i = 0; i < log->time_count; i++) {
      draw_ticks += log->times[i].kind == GX_COMMAND_PRIMITIVE ? log->times[i].ticks : 0u;
   }
   line(dump, "frame draws=%u vertices=%u states=%u copies=%u shown_first=%u "
              "dropped_draws=%u dropped_copies=%u texcoord_sets=%u flags=0x%x",
        frame->draw_count, frame->vertex_count, frame->state_count, frame->copy_count,
        frame->shown_first, frame->dropped_draws, frame->dropped_copies,
        frame->texcoord_count, frame->flags);
   line(dump, "guest commands=%u commands_lost=%u times=%u times_lost=%u frame_ns=%u "
              "decode_draws_ns=%u wait_ns=%u hand_over_ns=%u textures_ns=%u upload_ns=%u",
        log->length, log->lost, log->time_count, log->times_lost,
        to_ns((OSTime) (log->ended - log->started)), to_ns((OSTime) draw_ticks),
        to_ns(dump->wait_ticks), to_ns(dump->exchange_ticks), to_ns(dump->texture_ticks),
        to_ns(upload_ticks));
   for (uint32_t i = 0; i < frame->draw_count; i++) {
      const gx_frame_draw *draw = &frame->draws[i];
      line(dump, "draw index=%u primitive=%s vertices=%u state=%u", i,
           gx_dump_primitive_name(draw->primitive), draw->count, draw->state);
   }
   for (uint32_t i = 0; i < frame->copy_count; i++) {
      const gx_efb_copy *copy = &frame->copies[i];
      line(dump, "copy index=%u after_draw=%u to=%s source=%u,%u,%u,%u address=0x%08x "
                 "format=%u half=%u clear=%u clear_color=%04x%04x clear_z=%06x",
           i, copy->draw_index, copy->to_xfb ? "xfb" : "texture", copy->src_x, copy->src_y,
           copy->width, copy->height, copy->dest_address, copy->pixel_format,
           copy->half_scale ? 1u : 0u, copy->clear ? 1u : 0u, copy->clear_ar & 0xFFFFu,
           copy->clear_gb & 0xFFFFu, copy->clear_z & 0xFFFFFFu);
   }
   uint8_t *registers = malloc(GX_COMMAND_LOG_REGISTER_BYTES);
   if (registers) {
      gx_command_log_registers(log, registers);
      gx_dump_chunk(&dump->dump, "GXRG", NULL, registers, GX_COMMAND_LOG_REGISTER_BYTES);
      free(registers);
   }
   gx_dump_chunk(&dump->dump, "GXCM", NULL, log->bytes, log->length);
   /* Five words each, big-endian as this processor is. */
   gx_dump_chunk(&dump->dump, "GXTM", NULL, log->times, log->time_count * sizeof(log->times[0]));
   size_t size = gx_frame_serialized_size(frame);
   uint8_t *packet = malloc(size);
   if (packet && gx_frame_serialize(frame, packet, size, &size)) {
      gx_dump_chunk(&dump->dump, "GXPK", NULL, packet, size);
   }
   free(packet);
}

/* Texels of the first level that differ from those the chip has. */
static uint32_t
differing_texels(const uint8_t *guest, const GX2Surface *host)
{
   uint32_t count = 0;
   for (uint32_t y = 0; y < host->height; y++) {
      const uint32_t *a = (const uint32_t *) guest + (size_t) y * host->width;
      const uint32_t *b = (const uint32_t *) host->image + (size_t) y * host->pitch;
      for (uint32_t x = 0; x < host->width; x++) {
         count += a[x] != b[x];
      }
   }
   return count;
}

static void
write_textures(vm_frame_dump *dump, const vm_display *display,
               const gx_frame_textures *textures)
{
   static const char *const states[3] = { "new", "cached", "efb" };
   for (uint32_t i = 0; i < textures->count; i++) {
      const gx_frame_texture *source = &textures->textures[i];
      const gx_texture_map *map = &source->map;
      const vm_frame_dump_texture *guest = &dump->textures[i];
      const uint32_t slot = source->cache_slot;
      const bool efb = source->state == GX_FRAME_TEXTURE_EFB;
      const GX2Surface *host = !efb && slot < GX2_RENDERER_TEXTURES &&
                                     display->renderer.textures[slot].surface.image
                                  ? &display->renderer.textures[slot].surface
                                  : NULL;
      const bool same_size = host && host->width == map->width && host->height == map->height;
      char difference[16] = "unknown";
      if (guest->texels && same_size) {
         snprintf(difference, sizeof(difference), "%u", differing_texels(guest->texels, host));
      }
      line(dump, "texture index=%u state=%s slot=%u address=0x%08x width=%u height=%u "
                 "format=%u levels=%u palette=%u guest=%u host=%u decode_ns=%u differ=%s",
           i, states[source->state < 3u ? source->state : 0u], slot, map->address, map->width,
           map->height, map->format, gx_texture_image_levels(map), map->palette,
           guest->texels ? 1u : 0u, host ? 1u : 0u, to_ns(guest->ticks), difference);
      gx_dump_numbers numbers = {
         { i, GX_DUMP_TEXTURE_GUEST, slot, 0, map->width, map->height }
      };
      if (guest->texels) {
         gx_dump_chunk(&dump->dump, "TXTR", &numbers, guest->texels,
                       (size_t) map->width * map->height * 4u);
      }
      /* Only when it is another picture: most are the same. */
      if (host && strcmp(difference, "0") != 0 &&
          (size_t) host->width * host->height * 4u <= LARGEST_PICTURE) {
         const gx_dump_rect all = { 0, 0, host->width, host->height };
         numbers.n[1] = GX_DUMP_TEXTURE_HOST;
         numbers.n[4] = host->width;
         numbers.n[5] = host->height;
         gx_dump_cut(host->image, host->pitch, &all, dump->rows);
         gx_dump_chunk(&dump->dump, "TXTR", &numbers, dump->rows,
                       (size_t) host->width * host->height * 4u);
      }
   }
   line(dump, "textures count=%u failed=%u dropped=%u cached=%u", textures->count,
        textures->failed, textures->dropped, textures->cached);
}

static const char *
shader_status(const gx_shader_entry *entry)
{
   static const char *const names[5] = { "empty", "missing", "pending", "ready", "failed" };
   return entry ? names[entry->status < 5u ? entry->status : 0u] : "none";
}

/* The states and the source of their shaders, once those are ready. */
static void
write_states(vm_frame_dump *dump, const gx2_renderer *renderer,
             const gx_frame_textures *textures, uint32_t waited_ms)
{
   char *glsl = malloc(GLSL_SIZE);
   line(dump, "shaders waited_ms=%u tev=%u", waited_ms, renderer->tev ? 1u : 0u);
   for (uint32_t s = 0; s < renderer->state_count; s++) {
      const gx_draw_state *state = &renderer->states[s];
      const gx_shader_entry *entry = renderer->shaders[s];
      char maps[96] = "";
      for (unsigned m = 0; m < GX_TEXMAPS; m++) {
         if (state->texmaps & (1u << m)) {
            const size_t used = strlen(maps);
            snprintf(maps + used, sizeof(maps) - used, "%s%u:%d%s", used ? "," : "", m,
                     textures->index[s][m] == GX_FRAME_NO_TEXTURE ? -1
                                                                  : textures->index[s][m],
                     gx2_renderer_texture(renderer, s, m) ? "" : ":missing");
         }
      }
      char text[512];
      gx_dump_describe_state(state, text, sizeof(text));
      line(dump, "state index=%u shader=%016llx status=%s color_status=%s textures=%s %s", s,
           entry ? (unsigned long long) entry->id.hash : 0ull, shader_status(entry),
           shader_status(renderer->color_shaders[s]), maps[0] ? maps : "-", text);
      bool first = entry != NULL;
      for (uint32_t i = 0; first && i < s; i++) {
         first = renderer->shaders[i] != entry;
      }
      size_t length = 0;
      if (first && glsl && gx_tev_pixel_glsl(&entry->id, glsl, GLSL_SIZE, &length)) {
         const gx_dump_numbers numbers = { { s } };
         gx_dump_chunk(&dump->dump, "GLSL", &numbers, glsl, length);
      }
   }
   free(glsl);
}

/* The offscreen EFB, with the copies that make textures. */

/* The texture a copy made: tiled, so it is read back like a screen. */
static void
write_copy(vm_frame_dump *dump, const gx2_renderer *renderer, uint32_t index)
{
   const uint8_t slot = renderer->copy_slot[index];
   if (renderer->copies[index].to_xfb || slot >= GX_EFB_TEXTURES) {
      return;
   }
   const GX2Surface *source = &renderer->efb_textures[slot].surface;
   vm_frame_dump_readback copy = { 0 };
   if (!source->image || !readback_open(&copy, source->width, source->height, source->format)) {
      return;
   }
   const uint32_t *pixels = readback_take(&copy, source, false);
   const gx_dump_rect all = { 0, 0, source->width, source->height };
   const gx_dump_numbers numbers = {
      { index, GX_DUMP_TEXTURE_COPY, slot, 0, source->width, source->height }
   };
   gx_dump_cut(pixels, copy.surface.pitch, &all, dump->rows);
   gx_dump_chunk(&dump->dump, "TXTR", &numbers, dump->rows,
                 (size_t) all.width * all.height * 4u);
   readback_close(&copy);
}

static void
watch_efb(void *user, gx2_renderer_step step, uint32_t index, bool done)
{
   vm_display *display = user;
   vm_frame_dump *dump = &display->dump;
   if (!done) {
      if (dump->step == 0) {
         /* The picture the first step changes. */
         write_all(dump, "PICT", GX_DUMP_SCREEN_EFB, 0, &display->renderer.efb.surface, false);
         dump->step = 1;
      }
      step_begin(dump);
      return;
   }
   step_end(dump, GX_DUMP_SCREEN_EFB, step == GX2_RENDERER_STEP_DRAW ? "draw" : "copy", index,
            &display->renderer.efb.surface);
   if (step == GX2_RENDERER_STEP_COPY) {
      write_copy(dump, &display->renderer, index);
   }
}

static void
dump_efb(vm_display *display)
{
   vm_frame_dump *dump = &display->dump;
   const GX2Surface *efb = &display->renderer.efb.surface;
   dump->step = 0;
   if (gx2_renderer_copies_due(&display->renderer) &&
       readback_open(&dump->readback, efb->width, efb->height, efb->format)) {
      line(dump, "screen index=%u name=efb width=%u height=%u picture=0,0,%u,%u",
           GX_DUMP_SCREEN_EFB, efb->width, efb->height, efb->width, efb->height);
      gx2_renderer_make_copies_watched(&display->renderer, watch_efb, display);
      if (readback_open(&dump->readback, efb->width, efb->height,
                        GX2_SURFACE_FORMAT_FLOAT_R32)) {
         write_all(dump, "DPTH", GX_DUMP_SCREEN_EFB, dump->step,
                   &display->renderer.efb_depth.surface, true);
      }
   } else {
      gx2_renderer_make_copies(&display->renderer);
   }
   readback_close(&dump->readback);
}

/* The screens. */

static void
begin_screen(bool tv)
{
   if (tv) {
      WHBGfxBeginRenderTV();
   } else {
      WHBGfxBeginRenderDRC();
   }
}

/* The frame drawn at once, as always, but not shown. */
static void
dump_whole(vm_display *display)
{
   vm_frame_dump *dump = &display->dump;
   for (unsigned run = 1; run <= WHOLE_RUNS; run++) {
      for (unsigned tv = 0; tv < 2; tv++) {
         vm_display_target target;
         const bool placed = vm_display_screen(display, tv != 0, &target);
         GX2DrawDone();
         const OSTime start = OSGetSystemTime();
         begin_screen(tv != 0);
         WHBGfxClearColor(dump->rgb[0], dump->rgb[1], dump->rgb[2], 1.0f);
         if (placed) {
            gx2_renderer_draw(&display->renderer, target.color, target.depth, &target.view);
         }
         if (display->layer.draw) {
            begin_screen(tv != 0);
            display->layer.draw(display->layer.ctx, tv != 0);
         }
         const OSTime issued = OSGetSystemTime();
         GX2Flush();
         GX2DrawDone();
         line(dump, "whole run=%u screen=%u cpu_ns=%u chip_ns=%u", run,
              tv ? GX_DUMP_SCREEN_TV : GX_DUMP_SCREEN_GAMEPAD, to_ns(issued - start),
              to_ns(OSGetSystemTime() - issued));
      }
   }
}

/* Draw the next steps of a screen, for a slice of time. True once it is
 * complete. */
static bool
dump_screen(vm_display *display, bool tv)
{
   vm_frame_dump *dump = &display->dump;
   gx2_renderer *renderer = &display->renderer;
   const uint32_t screen = tv ? GX_DUMP_SCREEN_TV : GX_DUMP_SCREEN_GAMEPAD;
   const OSTime slice = OSGetSystemTime();
   vm_display_target target;
   const bool placed = vm_display_screen(display, tv, &target);
   const GX2Surface *color = &target.color->surface;

   if (dump->step == 0) {
      dump->next_draw = renderer->shown_first;
      const gx_screen_rect *p = &target.view.picture;
      line(dump, "screen index=%u name=%s width=%u height=%u picture=%d,%d,%d,%d", screen,
           tv ? "tv" : "gamepad", color->width, color->height, placed ? (int) p->x : 0,
           placed ? (int) p->y : 0, placed ? (int) p->width : 0, placed ? (int) p->height : 0);
      if (color->format != GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8 ||
          color->aa != GX2_AA_MODE1X || !placed ||
          !readback_open(&dump->readback, color->width, color->height, color->format)) {
         line(dump, "screen_failed index=%u", screen);
         return true;
      }
      /* What a step costs that does nothing: part of every time below. */
      readback_take(&dump->readback, color, false);
      begin_screen(tv);
      step_begin(dump);
      step_end(dump, screen, "nothing", 0, color);
      /* Compared with nothing at all, clearing changes every pixel: the picture
       * can then be put together without what was there before. */
      memset(dump->readback.memory[dump->readback.now], 0, dump->readback.surface.imageSize);
      begin_screen(tv);
      step_begin(dump);
      WHBGfxClearColor(dump->rgb[0], dump->rgb[1], dump->rgb[2], 1.0f);
      step_end(dump, screen, "clear", 0, color);
   } else {
      /* The buffers may be new (the HOME Menu): what was drawn, again. */
      begin_screen(tv);
      WHBGfxClearColor(dump->rgb[0], dump->rgb[1], dump->rgb[2], 1.0f);
      gx2_renderer_draw_range(renderer, target.color, target.depth, &target.view,
                              renderer->shown_first, dump->next_draw);
   }
   while (dump->next_draw < renderer->draw_count) {
      if (OSGetSystemTime() - slice >= OSMillisecondsToTicks(VM_FRAME_DUMP_SLICE_MS)) {
         return false;
      }
      begin_screen(tv);
      step_begin(dump);
      gx2_renderer_draw_range(renderer, target.color, target.depth, &target.view,
                              dump->next_draw, dump->next_draw + 1u);
      step_end(dump, screen, "draw", dump->next_draw, color);
      dump->next_draw++;
   }
   if (display->layer.draw) {
      begin_screen(tv);
      step_begin(dump);
      display->layer.draw(display->layer.ctx, tv);
      step_end(dump, screen, "overlay", 0, color);
   }
   if (readback_open(&dump->readback, color->width, color->height,
                     GX2_SURFACE_FORMAT_FLOAT_R32)) {
      write_all(dump, "DPTH", screen, dump->step - 1u, &target.depth->surface, true);
   }
   readback_close(&dump->readback);
   return true;
}

/* The slot goes back to the guest, and the next refresh draws as always. */
static void
release_frame(vm_display *display)
{
   vm_frame_dump *dump = &display->dump;
   OSSendMessage(&display->free_slots, &dump->message, OS_MESSAGE_FLAGS_BLOCKING);
   dump->busy = false;
   display->xfb_mode = false;
   display->unchanged = VM_DISPLAY_REDRAW_INTERVAL;
}

void
vm_frame_dump_begin(vm_display *display, const OSMessage *message, const float rgb[3],
                    OSTime upload_ticks)
{
   vm_frame_dump *dump = &display->dump;
   const vm_display_slot *slot = message->message;
   dump->message = *message;
   memcpy(dump->rgb, rgb, sizeof(dump->rgb));
   dump->busy = true;
   dump->stage = STAGE_SHADERS;
   if (!open_file(dump)) {
      close_file(dump);
      gx2_renderer_make_copies(&display->renderer);
      release_frame(display);
      __atomic_store_n(&dump->state, STATE_IDLE, __ATOMIC_RELEASE);
      return;
   }
   write_guest_side(dump, slot->frame, upload_ticks);
   write_textures(dump, display, &slot->textures);
   fflush(dump->file);
}

void
vm_frame_dump_xfb(vm_display *display, const uint8_t *pixels, uint32_t width, uint32_t height)
{
   vm_frame_dump *dump = &display->dump;
   if (!dump->ready || !take_state(dump)) {
      return;
   }
   if (!open_file(dump)) {
      close_file(dump);
      __atomic_store_n(&dump->state, STATE_IDLE, __ATOMIC_RELEASE);
      return;
   }
   line(dump, "screen index=%u name=xfb width=%u height=%u picture=0,0,%u,%u",
        GX_DUMP_SCREEN_XFB, width, height, width, height);
   const gx_dump_numbers numbers = { { GX_DUMP_SCREEN_XFB, 0, 0, 0, width, height } };
   gx_dump_chunk(&dump->dump, "PICT", &numbers, pixels, (size_t) width * height * 4u);
   finish_file(dump);
}

void
vm_frame_dump_continue(vm_display *display)
{
   vm_frame_dump *dump = &display->dump;
   const vm_display_slot *slot = dump->message.message;
   if (dump->stage == STAGE_SHADERS) {
      const uint32_t waited =
         (uint32_t) OSTicksToMilliseconds(OSGetSystemTime() - dump->started);
      if (!gx2_renderer_shaders_ready(&display->renderer) &&
          waited < VM_FRAME_DUMP_SHADER_WAIT_MS) {
         OSSleepTicks(OSMillisecondsToTicks(4));
         return;
      }
      write_states(dump, &display->renderer, &slot->textures, waited);
      dump->stage++;
      return;
   }
   WHBGfxBeginRender(); /* the last swap must be over */
   display->drawing = 1;
   switch (dump->stage) {
   case STAGE_EFB:
      dump_efb(display);
      if (display->layer.draw) {
         display->layer.describe(display->layer.ctx);
      }
      dump->stage++;
      break;
   case STAGE_WHOLE:
      dump_whole(display);
      dump->step = 0;
      dump->stage++;
      break;
   case STAGE_GAMEPAD:
   case STAGE_TV:
      if (dump_screen(display, dump->stage == STAGE_TV)) {
         dump->step = 0;
         dump->stage++;
      }
      break;
   default:
      finish_file(dump);
      release_frame(display);
      break;
   }
   display->drawing = 0;
   if (dump->file) {
      fflush(dump->file);
   }
}

void
vm_frame_dump_free(vm_frame_dump *dump)
{
   if (dump->file) {
      line(dump, "cut_short");
   }
   close_file(dump);
   for (unsigned i = 0; i < 2; i++) {
      free(dump->logs[i].bytes);
      free(dump->logs[i].times);
   }
   memset(dump, 0, sizeof(*dump));
}
