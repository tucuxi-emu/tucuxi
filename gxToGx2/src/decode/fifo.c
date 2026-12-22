/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief GX FIFO and display-list command stream decoder.
 *
 * Command framing follows Dolphin's OpcodeDecoder, which matches the hardware
 * stream emitted by libogc and the official SDK.
 */

#include "gx/fifo.h"

#include <string.h>

/* Opcodes. */
#define OP_NOP 0x00
#define OP_LOAD_CP 0x08
#define OP_LOAD_XF 0x10
#define OP_CALL_LIST 0x40
#define OP_METRICS 0x44
#define OP_INVL_VC 0x48
#define OP_LOAD_BP 0x61
#define OP_PRIMITIVE_FIRST 0x80
#define OP_PRIMITIVE_LAST 0xBF

/* Command header sizes, before any variable-length payload. */
#define CP_COMMAND_BYTES 6
#define XF_HEADER_BYTES 5
#define INDEXED_COMMAND_BYTES 5
#define LIST_COMMAND_BYTES 9
#define BP_COMMAND_BYTES 5
#define PRIMITIVE_HEADER_BYTES 3

#define PRIMITIVE_MASK 0x78
#define PRIMITIVE_SHIFT 3
#define VAT_MASK 0x07

static
uint32_t
read_be16(const uint8_t *bytes)
{
   return ((uint32_t)bytes[0] << 8) | bytes[1];
}

static
uint32_t
read_be24(const uint8_t *bytes)
{
   return ((uint32_t)bytes[0] << 16) | ((uint32_t)bytes[1] << 8) | bytes[2];
}

static
uint32_t
read_be32(const uint8_t *bytes)
{
   return ((uint32_t)bytes[0] << 24) | ((uint32_t)bytes[1] << 16) |
          ((uint32_t)bytes[2] << 8) | bytes[3];
}

bool
gx_fifo_decoder_init(gx_fifo_decoder *decoder, const gx_fifo_callbacks *callbacks)
{
   if (decoder == NULL) {
      return false;
   }

   gx_cp_reset(&decoder->cp);
   memset(&decoder->callbacks, 0, sizeof(decoder->callbacks));
   if (callbacks != NULL) {
      decoder->callbacks = *callbacks;
   }
   decoder->list_depth = 0;
   decoder->command_count = 0;
   decoder->max_commands = 0;
   decoder->wanted = 0;
   memset(decoder->formats, 0, sizeof(decoder->formats));
   return true;
}

/* Decode one primitive command. Returns bytes consumed, 0 when truncated,
 * or (uint32_t)-1 when the VAT has no valid vertex size. */
static
uint32_t
decode_primitive(gx_fifo_decoder *decoder,
                 const uint8_t *bytes,
                 uint32_t available)
{
   if (available < PRIMITIVE_HEADER_BYTES) {
      return 0;
   }

   gx_primitive_command command;
   command.primitive = (uint8_t)((bytes[0] & PRIMITIVE_MASK) >> PRIMITIVE_SHIFT);
   command.vat = (uint8_t)(bytes[0] & VAT_MASK);
   command.count = (uint16_t)read_be16(&bytes[1]);
   gx_vertex_format *format = &decoder->formats[command.vat];
   gx_vertex_format_update(format, &decoder->cp, command.vat);
   command.vertex_size = format->size;
   command.format = format;

   if (command.vertex_size == 0 && command.count != 0) {
      return (uint32_t)-1;
   }

   const uint32_t vertex_bytes = (uint32_t)command.count * command.vertex_size;
   const uint32_t total = PRIMITIVE_HEADER_BYTES + vertex_bytes;
   if (available < total) {
      if (decoder->list_depth == 0) {
         decoder->wanted = total;
      }
      return 0;
   }

   if (decoder->callbacks.on_primitive != NULL) {
      decoder->callbacks.on_primitive(decoder->callbacks.user, &command, &bytes[3]);
   }
   return total;
}

/* Decode the command at the start of the stream. Returns bytes consumed or 0
 * when the command is truncated. */
static
uint32_t
decode_command(gx_fifo_decoder *decoder,
                const uint8_t *bytes,
                uint32_t available,
                bool *stopped)
{
   const uint8_t opcode = bytes[0];
   const gx_fifo_callbacks *cb = &decoder->callbacks;

   switch (opcode) {
   case OP_NOP: {
      uint32_t count = 1;
      while (count < available && bytes[count] == OP_NOP) {
         count++;
      }
      return count;
   }
   case OP_LOAD_CP: {
      if (available < CP_COMMAND_BYTES) {
         return 0;
      }
      const uint8_t command = bytes[1];
      const uint32_t value = read_be32(&bytes[2]);
      /* Update the shadow first so primitives are sized against new state. */
      gx_cp_load(&decoder->cp, command, value);
      if (cb->on_cp != NULL) {
         cb->on_cp(cb->user, command, value);
      }
      return CP_COMMAND_BYTES;
   }
   case OP_LOAD_XF: {
      if (available < XF_HEADER_BYTES) {
         return 0;
      }
      const uint32_t header = read_be32(&bytes[1]);
      const uint16_t address = (uint16_t)(header & 0xFFFF);
      const unsigned count = ((header >> 16) & 0xF) + 1;
      const uint32_t total = XF_HEADER_BYTES + count * 4;
      if (available < total) {
         return 0;
      }
      if (cb->on_xf != NULL) {
         cb->on_xf(cb->user, address, &bytes[XF_HEADER_BYTES], count);
      }
      return total;
   }
   case 0x20:
   case 0x28:
   case 0x30:
   case 0x38: {
      if (available < INDEXED_COMMAND_BYTES) {
         return 0;
      }
      const uint32_t value = read_be32(&bytes[1]);
      if (cb->on_indexed_xf != NULL) {
         cb->on_indexed_xf(cb->user,
                          (gx_indexed_array)(8 + opcode / 8),
                          value >> 16,
                          (uint16_t)(value & 0xFFF),
                          ((value >> 12) & 0xF) + 1);
      }
      return INDEXED_COMMAND_BYTES;
   }
   case OP_CALL_LIST: {
      if (available < LIST_COMMAND_BYTES) {
         return 0;
      }
      const uint32_t address = read_be32(&bytes[1]) & ~31u;
      const uint32_t size = read_be32(&bytes[5]) & ~31u;
      if (cb->on_display_list != NULL) {
         if (cb->on_display_list(cb->user, decoder, address, size) == GX_LIST_STOP) {
            *stopped = true;
         }
      }
      return LIST_COMMAND_BYTES;
   }
   case OP_METRICS:
   case OP_INVL_VC:
      /* A single byte each, with no payload. */
      if (cb->on_misc != NULL) {
         cb->on_misc(cb->user, opcode);
      }
      return 1;
   case OP_LOAD_BP: {
      if (available < BP_COMMAND_BYTES) {
         return 0;
      }
      const uint8_t command = bytes[1];
      const uint32_t value = read_be24(&bytes[2]);
      if (cb->on_bp != NULL) {
         cb->on_bp(cb->user, command, value);
      }
      return BP_COMMAND_BYTES;
   }
   default:
      break;
   }

   if (opcode >= OP_PRIMITIVE_FIRST && opcode <= OP_PRIMITIVE_LAST) {
      return decode_primitive(decoder, bytes, available);
   }

   if (cb->on_unknown != NULL) {
      cb->on_unknown(cb->user, opcode);
   }
   return 1;
}

static
gx_fifo_status
run(gx_fifo_decoder *decoder,
    const uint8_t *bytes,
    uint32_t length,
    uint32_t *consumed)
{
   uint32_t offset = 0;

   while (offset < length) {
      if (decoder->max_commands != 0 && decoder->command_count >= decoder->max_commands) {
         *consumed = offset;
         return GX_FIFO_BUDGET;
      }

      bool stopped = false;
      const uint32_t used =
         decode_command(decoder, &bytes[offset], length - offset, &stopped);
      if (used == (uint32_t)-1) {
         *consumed = offset;
         return GX_FIFO_BAD_VERTEX_SIZE;
      }
      if (used == 0) {
         *consumed = offset;
         return GX_FIFO_TRUNCATED;
      }

      decoder->command_count++;
      offset += used;
      if (stopped) {
         *consumed = offset;
         return GX_FIFO_STOPPED;
      }
   }

   *consumed = offset;
   return GX_FIFO_OK;
}

gx_fifo_status
gx_fifo_decode_run(gx_fifo_decoder *decoder,
                                  const uint8_t *bytes,
                                  uint32_t length,
                                  uint32_t *consumed)
{
   if (decoder == NULL || consumed == NULL || (bytes == NULL && length != 0)) {
      return GX_FIFO_INVALID_ARGUMENT;
   }
   *consumed = 0;
   decoder->wanted = 0;
   return run(decoder, bytes, length, consumed);
}

gx_fifo_status
gx_fifo_decode(gx_fifo_decoder *decoder, const uint8_t *bytes, uint32_t length)
{
   uint32_t consumed = 0;
   return gx_fifo_decode_run(decoder, bytes, length, &consumed);
}

gx_fifo_status
gx_fifo_decode_list(gx_fifo_decoder *decoder, const uint8_t *bytes, uint32_t length)
{
   if (decoder == NULL || (bytes == NULL && length != 0)) {
      return GX_FIFO_INVALID_ARGUMENT;
   }
   if (decoder->list_depth >= GX_FIFO_MAX_LIST_DEPTH) {
      return GX_FIFO_LIST_DEPTH;
   }

   decoder->list_depth++;
   uint32_t consumed = 0;
   const gx_fifo_status status = run(decoder, bytes, length, &consumed);
   decoder->list_depth--;
   return status;
}
