/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief GX write-gather pipe capture and command processor MMIO.
 */

#include "gx/capture.h"

#include <string.h>

bool
gx_fifo_capture_init(gx_fifo_capture *capture, uint8_t *bytes, uint32_t capacity)
{
   if (capture == NULL || (bytes == NULL && capacity != 0)) {
      return false;
   }

   capture->bytes = bytes;
   capture->capacity = capacity;
   gx_fifo_capture_reset(capture);
   return true;
}

void
gx_fifo_capture_reset(gx_fifo_capture *capture)
{
   if (capture != NULL) {
      capture->length = 0;
      capture->write_count = 0;
      capture->lost_bytes = 0;
      capture->pipe_slot_mask = 0;
      capture->wanted = 0;
   }
}

/**
 * Append the low bytes of a pipe value to the capture, most significant first.
 */
static
bool
capture_bytes(gx_fifo_capture *capture, uint32_t value, unsigned count)
{
   if (capture == NULL || capture->bytes == NULL || count == 0 || count > 4 ||
       capture->length > capture->capacity) {
      if (capture != NULL) {
         capture->lost_bytes += count;
      }
      return false;
   }
   if (capture->capacity - capture->length < count) {
      capture->lost_bytes += count;
      return false;
   }

   for (unsigned i = 0; i < count; i++) {
      capture->bytes[capture->length + i] = (uint8_t)(value >> (8 * (3 - i)));
   }
   capture->length += count;
   return true;
}

bool
gx_fifo_capture_write_partial(gx_fifo_capture *capture, uint32_t value, unsigned size)
{
   if (capture == NULL || (size != 1 && size != 2)) {
      return false;
   }
   return capture_bytes(capture, value << (8 * (4 - size)), size);
}

bool
gx_fifo_capture_write(gx_fifo_capture *capture, uint32_t value)
{
   if (capture == NULL) {
      return false;
   }
   if (!capture_bytes(capture, value, 4)) {
      return false;
   }
   capture->write_count++;
   return true;
}

gx_fifo_status
gx_fifo_capture_drain(gx_fifo_capture *capture, gx_fifo_decoder *decoder)
{
   if (capture == NULL || decoder == NULL) {
      return GX_FIFO_INVALID_ARGUMENT;
   }

   if (capture->length < capture->wanted) {
      return GX_FIFO_TRUNCATED;
   }

   uint32_t consumed = 0;
   const gx_fifo_status status = gx_fifo_decode_run(decoder, capture->bytes, capture->length,
                                                    &consumed);

   capture->wanted = status == GX_FIFO_TRUNCATED ? decoder->wanted : 0;
   /* Keep an incomplete trailing command for the next drain. */
   if (consumed != 0) {
      memmove(capture->bytes, &capture->bytes[consumed], capture->length - consumed);
      capture->length -= consumed;
   }
   return status;
}

static void
count(void *user)
{
   (*(uint32_t *) user)++;
}

static void
trace_cp(void *user, uint8_t command, uint32_t value)
{
   gx_trace *trace = user;
   (void)command;
   (void)value;
   count(&trace->cp);
}

static void
trace_xf(void *user, uint16_t address, const uint8_t *values, unsigned count_)
{
   gx_trace *trace = user;
   (void)address;
   (void)values;
   (void)count_;
   count(&trace->xf);
}

static void
trace_indexed(void *user, gx_indexed_array array, uint32_t index, uint16_t address,
              unsigned count_)
{
   gx_trace *trace = user;
   (void)array;
   (void)index;
   (void)address;
   (void)count_;
   count(&trace->indexed);
}

static void
trace_bp(void *user, uint8_t command, uint32_t value)
{
   gx_trace *trace = user;
   count(&trace->bp);
   if (command == 0x45 && (value & 0x02u) != 0) {
      count(&trace->draw_done);
   }
}

static void
trace_primitive(void *user, const gx_primitive_command *command, const uint8_t *vertices)
{
   gx_trace *trace = user;
   (void)vertices;
   count(&trace->primitives);
   trace->vertices += command->count;
}

static gx_list_action
trace_list(void *user, gx_fifo_decoder *decoder, uint32_t address, uint32_t size)
{
   gx_trace *trace = user;
   (void)decoder;
   (void)address;
   (void)size;
   /* List bytes live in guest memory, which capture does not read. */
   count(&trace->lists);
   return GX_LIST_CONTINUE;
}

static void
trace_misc(void *user, uint8_t opcode)
{
   gx_trace *trace = user;
   (void)opcode;
   count(&trace->misc);
}

static void
trace_unknown(void *user, uint8_t opcode)
{
   gx_trace *trace = user;
   (void)opcode;
   count(&trace->unknown);
}

bool
gx_trace_init(gx_trace *trace, gx_fifo_decoder *decoder)
{
   gx_fifo_callbacks callbacks;

   if (trace == NULL || decoder == NULL) {
      return false;
   }

   memset(trace, 0, sizeof(*trace));
   memset(&callbacks, 0, sizeof(callbacks));
   callbacks.user = trace;
   callbacks.on_cp = trace_cp;
   callbacks.on_xf = trace_xf;
   callbacks.on_indexed_xf = trace_indexed;
   callbacks.on_bp = trace_bp;
   callbacks.on_primitive = trace_primitive;
   callbacks.on_display_list = trace_list;
   callbacks.on_misc = trace_misc;
   callbacks.on_unknown = trace_unknown;
   return gx_fifo_decoder_init(decoder, &callbacks);
}

bool
gx_mmio(void *ctx, uint32_t address, unsigned size, bool write, uint32_t *value)
{
   gx_fifo_capture *capture = ctx;

   if (value == NULL) {
      return false;
   }
   if (address >= GX_PIPE_BASE && address < GX_PIPE_BASE + GX_PIPE_SIZE) {
      /* The pipe is a byte stream: a write appends its low bytes in order,
       * at any pipe address, exactly as the next command's bytes follow the
       * previous ones. */
      if (!write || size == 0 || size == 3 || size > 4 || capture == NULL) {
         return false;
      }
      capture->pipe_slot_mask |= 1u << ((address - GX_PIPE_BASE) / 4);
      const bool stored = (size == 4) ? gx_fifo_capture_write(capture, *value)
                                      : gx_fifo_capture_write_partial(capture, *value, size);
      /* A refused write is counted as lost bytes; the access still succeeds so
       * the guest runs on and the loss is reported at the end of the run. */
      (void)stored;
      return true;
   }

   if (address >= GX_CP_BASE && address < GX_CP_BASE + GX_CP_SIZE) {
      /* The FIFO is always ready for more commands from the guest's view. */
      *value = 0;
      return true;
   }

   return false;
}
