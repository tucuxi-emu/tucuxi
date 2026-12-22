/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Guest GX device: capture, decode, PE interrupts and frames.
 */

#include "wii/gpu.h"

#include <string.h>

#define BP_DRAW_DONE 0x45u
#define BP_TOKEN 0x47u
#define BP_TOKEN_INTERRUPT 0x48u
#define BP_COPY_EXECUTE 0x52u
#define BP_DRAW_DONE_BIT 0x02u
#define BP_COPY_TO_XFB (1u << 14)

#define PE_ENABLE_MASK 0x03u
#define PE_TOKEN_ENABLE 0x01u
#define PE_FINISH_ENABLE 0x02u
#define PE_TOKEN_PENDING 0x04u
#define PE_FINISH_PENDING 0x08u

/* The direct path must cover exactly the addresses gx_mmio() treats as the
 * pipe. */
typedef char pipe_range_matches[WII_PIPE_BASE == GX_PIPE_BASE &&
                                WII_PIPE_SIZE == GX_PIPE_SIZE ? 1 : -1];

/* Host pointer to `size` bytes of guest memory at a physical (or any
 * cached/uncached virtual) address, or NULL if the span is not all RAM. */
static const uint8_t *
guest_span(const wii_memory *memory, uint32_t address, uint32_t size)
{
   const uint32_t physical = address & 0x3FFFFFFFu;
   if (physical < memory->mem1_size && size <= memory->mem1_size - physical) {
      return memory->mem1 + physical;
   }
   if (physical >= 0x10000000u) {
      const uint32_t offset = physical - 0x10000000u;
      if (offset < memory->mem2_size && size <= memory->mem2_size - offset) {
         return memory->mem2 + offset;
      }
   }
   return NULL;
}

/* gx_memory_read adapter: lets the frame builder resolve indexed vertex
 * attributes from CP arrays in guest RAM. */
static const uint8_t *
read_guest(void *user, uint32_t address, uint32_t size)
{
   const wii_gpu *gpu = user;
   return guest_span(gpu->memory, address, size);
}

static void
count(uint32_t *counter)
{
   if (*counter != UINT32_MAX) {
      (*counter)++;
   }
}

static gx_frame *
building_frame(wii_gpu *gpu)
{
   return &gpu->frames[gpu->building];
}

static void
complete_frame(wii_gpu *gpu)
{
   const gx_frame *frame = building_frame(gpu);
   if (frame->draw_count == 0 && frame->dropped_draws == 0) {
      return;
   }
   gpu->building ^= 1u;
   gx_frame_clear(building_frame(gpu));
   gpu->builder.frame = building_frame(gpu);
   gpu->frame_ready = true;
   count(&gpu->frames_completed);
}

static void
raise_pe(wii_gpu *gpu, uint16_t pending, uint16_t enable, uint32_t cause)
{
   gpu->pe_pending |= pending;
   if ((gpu->pe_control & enable) && gpu->irq) {
      wii_irq_raise(gpu->irq, cause);
   }
}

static void
on_cp(void *user, uint8_t command, uint32_t value)
{
   wii_gpu *gpu = user;
   (void) command;
   (void) value;
   count(&gpu->counts.cp);
}

static void
on_xf(void *user, uint16_t address, const uint8_t *values, unsigned words)
{
   wii_gpu *gpu = user;
   count(&gpu->counts.xf);
   gx_frame_builder_on_xf(&gpu->builder, address, values, words);
}

/* Indexed XF loads copy words from a CP array (12-15) in guest memory. */
static void
on_indexed_xf(void *user, gx_indexed_array array, uint32_t index, uint16_t address,
              unsigned words)
{
   wii_gpu *gpu = user;
   count(&gpu->counts.indexed);
   const gx_cp_state *cp = &gpu->decoder.cp;
   const uint32_t source = cp->array_base[array] + index * cp->array_stride[array];
   const uint8_t *bytes = guest_span(gpu->memory, source, words * 4u);
   if (bytes) {
      gx_frame_builder_on_xf(&gpu->builder, address, bytes, words);
   }
}

static void
on_bp(void *user, uint8_t command, uint32_t value)
{
   wii_gpu *gpu = user;
   count(&gpu->counts.bp);
   gx_frame_builder_on_bp(&gpu->builder, command, value);
   switch (command) {
   case BP_DRAW_DONE:
      if (value & BP_DRAW_DONE_BIT) {
         count(&gpu->counts.draw_done);
         complete_frame(gpu);
         raise_pe(gpu, PE_FINISH_PENDING, PE_FINISH_ENABLE, WII_GPU_PI_PE_FINISH);
      }
      break;
   case BP_TOKEN:
      gpu->pe_token = (uint16_t) value;
      break;
   case BP_TOKEN_INTERRUPT:
      gpu->pe_token = (uint16_t) value;
      raise_pe(gpu, PE_TOKEN_PENDING, PE_TOKEN_ENABLE, WII_GPU_PI_PE_TOKEN);
      break;
   case BP_COPY_EXECUTE:
      if (value & BP_COPY_TO_XFB) {
         complete_frame(gpu);
      }
      break;
   default:
      break;
   }
}

static void
on_primitive(void *user, const gx_primitive_command *command, const uint8_t *vertices)
{
   wii_gpu *gpu = user;
   count(&gpu->counts.primitives);
   gpu->counts.vertices += command->count;
   gx_frame_builder_on_primitive(&gpu->builder, command, vertices);
}

static gx_list_action
on_display_list(void *user, gx_fifo_decoder *decoder, uint32_t address, uint32_t size)
{
   wii_gpu *gpu = user;
   count(&gpu->counts.lists);
   const uint8_t *bytes = guest_span(gpu->memory, address, size);
   if (!bytes) {
      count(&gpu->lists_missing);
      return GX_LIST_CONTINUE;
   }
   gx_fifo_decode_list(decoder, bytes, size);
   return GX_LIST_CONTINUE;
}

static void
on_misc(void *user, uint8_t opcode)
{
   wii_gpu *gpu = user;
   (void) opcode;
   count(&gpu->counts.misc);
}

static void
on_unknown(void *user, uint8_t opcode)
{
   wii_gpu *gpu = user;
   (void) opcode;
   count(&gpu->counts.unknown);
}

bool
wii_gpu_init(wii_gpu *gpu, wii_memory *memory, wii_irq *irq,
             uint8_t *capture_buffer, uint32_t capture_capacity, gx_frame frames[2])
{
   if (!gpu || !memory || !capture_buffer || !frames) {
      return false;
   }
   memset(gpu, 0, sizeof(*gpu));
   gpu->memory = memory;
   gpu->irq = irq;
   gpu->frames = frames;
   gx_frame_clear(&frames[0]);
   gx_frame_clear(&frames[1]);
   if (!gx_fifo_capture_init(&gpu->capture, capture_buffer, capture_capacity)) {
      return false;
   }

   gx_fifo_callbacks callbacks;
   memset(&callbacks, 0, sizeof(callbacks));
   callbacks.user = gpu;
   callbacks.on_cp = on_cp;
   callbacks.on_xf = on_xf;
   callbacks.on_indexed_xf = on_indexed_xf;
   callbacks.on_bp = on_bp;
   callbacks.on_primitive = on_primitive;
   callbacks.on_display_list = on_display_list;
   callbacks.on_misc = on_misc;
   callbacks.on_unknown = on_unknown;
   if (!gx_fifo_decoder_init(&gpu->decoder, &callbacks) ||
       !gx_frame_builder_init(&gpu->builder, &gpu->decoder, building_frame(gpu))) {
      return false;
   }
   gx_frame_builder_set_memory(&gpu->builder, read_guest, gpu);
   gx_frame_builder_set_tmem(&gpu->builder, gpu->tmem);
   return true;
}

void
wii_gpu_attach_pipe(wii_gpu *gpu)
{
   if (!gpu || !gpu->memory) {
      return;
   }
   gx_fifo_capture *capture = &gpu->capture;
   gpu->pipe = (wii_pipe) {
      .bytes = &capture->bytes,
      .capacity = &capture->capacity,
      .length = &capture->length,
      .write_count = &capture->write_count,
      .lost_bytes = &capture->lost_bytes,
      .slot_mask = &capture->pipe_slot_mask,
   };
   gpu->memory->pipe = &gpu->pipe;
}

bool
wii_gpu_mmio(void *ctx, uint32_t address, unsigned size, bool write, uint32_t *value)
{
   wii_gpu *gpu = ctx;
   if (!gpu || !value) {
      return false;
   }

   if (address >= WII_PE_BASE && address < WII_PE_BASE + WII_PE_SIZE) {
      if (address == WII_PE_INTERRUPT_STATUS && size == 2) {
         if (write) {
            gpu->pe_control = (uint16_t) (*value & PE_ENABLE_MASK);
            /* Pending bits are write-one-to-clear and drop the PI line. */
            if (*value & PE_TOKEN_PENDING) {
               gpu->pe_pending &= (uint16_t) ~PE_TOKEN_PENDING;
               if (gpu->irq) {
                  wii_irq_clear(gpu->irq, WII_GPU_PI_PE_TOKEN);
               }
            }
            if (*value & PE_FINISH_PENDING) {
               gpu->pe_pending &= (uint16_t) ~PE_FINISH_PENDING;
               if (gpu->irq) {
                  wii_irq_clear(gpu->irq, WII_GPU_PI_PE_FINISH);
               }
            }
         } else {
            *value = gpu->pe_control | gpu->pe_pending;
         }
         return true;
      }
      if (address == WII_PE_TOKEN && size == 2 && !write) {
         *value = gpu->pe_token;
         return true;
      }
      /* Other PE registers (z/alpha config, perf counters) read as zero. */
      if (!write) {
         *value = 0;
      }
      return true;
   }

   return gx_mmio(&gpu->capture, address, size, write, value);
}

gx_fifo_status
wii_gpu_service(wii_gpu *gpu)
{
   if (!gpu) {
      return GX_FIFO_INVALID_ARGUMENT;
   }
   return gx_fifo_capture_drain(&gpu->capture, &gpu->decoder);
}

const gx_frame *
wii_gpu_take_frame(wii_gpu *gpu)
{
   if (!gpu || !gpu->frame_ready) {
      return NULL;
   }
   gpu->frame_ready = false;
   return &gpu->frames[gpu->building ^ 1u];
}

const gx_frame *
wii_gpu_last_frame(const wii_gpu *gpu)
{
   if (!gpu || gpu->frames_completed == 0) {
      return NULL;
   }
   return &gpu->frames[gpu->building ^ 1u];
}

const gx_frame *
wii_gpu_pending_frame(const wii_gpu *gpu)
{
   return gpu ? &gpu->frames[gpu->building] : NULL;
}
