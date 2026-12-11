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
   }
}

bool
gx_fifo_capture_write(gx_fifo_capture *capture, uint32_t value)
{
   if (capture == NULL || capture->bytes == NULL || capture->length > capture->capacity ||
       capture->capacity - capture->length < 4) {
      if (capture != NULL) {
         capture->lost_bytes += 4;
      }
      return false;
   }

   uint8_t *slot = &capture->bytes[capture->length];
   slot[0] = (uint8_t)(value >> 24);
   slot[1] = (uint8_t)(value >> 16);
   slot[2] = (uint8_t)(value >> 8);
   slot[3] = (uint8_t)value;
   capture->length += 4;
   capture->write_count++;
   return true;
}

gx_fifo_status
gx_fifo_capture_drain(gx_fifo_capture *capture, gx_fifo_decoder *decoder)
{
   if (capture == NULL || decoder == NULL) {
      return GX_FIFO_INVALID_ARGUMENT;
   }

   uint32_t consumed = 0;
   const gx_fifo_status status = gx_fifo_decode_run(decoder, capture->bytes, capture->length,
                                                    &consumed);

   /* Keep an incomplete trailing command for the next drain. */
   memmove(capture->bytes, &capture->bytes[consumed], capture->length - consumed);
   capture->length -= consumed;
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
   (void)command;
   (void)value;
   count(&trace->bp);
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
      if (!write || size != 4 || ((address - GX_PIPE_BASE) & 3u) != 0) {
         return false;
      }
      if (capture == NULL) {
         return false;
      }
      const uint32_t slot = (address - GX_PIPE_BASE) / 4;
      capture->pipe_slot_mask |= 1u << slot;
      gx_fifo_capture_write(capture, *value);
      return true;
   }

   if (address >= GX_CP_BASE && address < GX_CP_BASE + GX_CP_SIZE) {
      /* The FIFO is always ready for more commands from the guest's view. */
      *value = 0;
      return true;
   }

   return false;
}
