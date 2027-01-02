/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "gx/command_log.h"

#include <string.h>

#define OP_LOAD_CP 0x08u
#define OP_LOAD_XF 0x10u
#define OP_LOAD_BP 0x61u
#define OP_PRIMITIVE 0x80u

/* A command goes in whole or not at all, and nothing follows one that did not:
 * what is there can then be decoded. */
static uint8_t *
take(gx_command_log *log, size_t size)
{
   if (log->lost != 0 || size > log->capacity - log->length) {
      log->lost += (uint32_t) size;
      return NULL;
   }
   uint8_t *at = log->bytes + log->length;
   log->length += (uint32_t) size;
   return at;
}

static uint8_t *
put_u32(uint8_t *at, uint32_t value)
{
   at[0] = (uint8_t) (value >> 24);
   at[1] = (uint8_t) (value >> 16);
   at[2] = (uint8_t) (value >> 8);
   at[3] = (uint8_t) value;
   return at + 4;
}

void
gx_command_log_init(gx_command_log *log, uint8_t *bytes, uint32_t capacity,
                    gx_command_time *times, uint32_t times_capacity)
{
   memset(log, 0, sizeof(*log));
   log->bytes = bytes;
   log->capacity = capacity;
   log->times = times;
   log->times_capacity = times_capacity;
}

void
gx_command_log_start(gx_command_log *log, const gx_cp_state *cp, const gx_bp_state *bp,
                     const gx_xf_state *xf, uint64_t now)
{
   log->length = 0;
   log->lost = 0;
   log->time_count = 0;
   log->times_lost = 0;
   log->whole = true;
   log->started = now;
   log->ended = now;
   log->cp = *cp;
   log->bp = *bp;
   log->xf = *xf;
}

void
gx_command_log_cp(gx_command_log *log, uint8_t command, uint32_t value)
{
   uint8_t *at = take(log, 6);
   if (at) {
      at[0] = OP_LOAD_CP;
      at[1] = command;
      put_u32(at + 2, value);
   }
}

void
gx_command_log_bp(gx_command_log *log, uint8_t command, uint32_t value)
{
   uint8_t *at = take(log, 5);
   if (at) {
      put_u32(at + 1, value);
      at[0] = OP_LOAD_BP;
      at[1] = command;
   }
}

void
gx_command_log_xf(gx_command_log *log, uint16_t address, const uint8_t *values, unsigned words)
{
   uint8_t *at = take(log, 5u + 4u * (size_t) words);
   if (at) {
      at[0] = OP_LOAD_XF;
      put_u32(at + 1, (uint32_t) (words - 1u) << 16 | address);
      memcpy(at + 5, values, 4u * (size_t) words);
   }
}

void
gx_command_log_primitive(gx_command_log *log, const gx_primitive_command *command,
                         const uint8_t *vertices)
{
   const size_t size = (size_t) command->count * command->vertex_size;
   uint8_t *at = take(log, 3u + size);
   if (at) {
      at[0] = (uint8_t) (OP_PRIMITIVE | command->primitive << 3 | command->vat);
      at[1] = (uint8_t) (command->count >> 8);
      at[2] = (uint8_t) command->count;
      memcpy(at + 3, vertices, size);
   }
}

void
gx_command_log_time(gx_command_log *log, const gx_command_time *time)
{
   if (log->time_count < log->times_capacity) {
      log->times[log->time_count++] = *time;
   } else {
      log->times_lost++;
   }
}

void
gx_command_log_append(gx_command_log *log, const gx_command_log *later, uint32_t draws)
{
   const uint32_t offset = log->length;
   uint8_t *at = take(log, later->length);
   if (at) {
      memcpy(at, later->bytes, later->length);
   }
   log->lost += later->lost;
   for (uint32_t i = 0; i < later->time_count; i++) {
      gx_command_time time = later->times[i];
      time.offset += offset;
      if (time.kind == GX_COMMAND_PRIMITIVE && time.what != GX_COMMAND_NO_DRAW) {
         time.what += draws;
      }
      gx_command_log_time(log, &time);
   }
   log->times_lost += later->times_lost;
   log->whole = log->whole && later->whole;
   log->ended = later->ended;
}

static uint8_t *
put_words(uint8_t *at, const uint32_t *words, size_t count)
{
   for (size_t i = 0; i < count; i++) {
      at = put_u32(at, words[i]);
   }
   return at;
}

void
gx_command_log_registers(const gx_command_log *log, uint8_t out[GX_COMMAND_LOG_REGISTER_BYTES])
{
   const gx_cp_state *cp = &log->cp;
   const uint32_t first[4] = { cp->matrix_index_a, cp->matrix_index_b, cp->vcd_lo, cp->vcd_hi };
   uint8_t *at = put_words(out, first, 4);
   for (unsigned i = 0; i < GX_VAT_COUNT; i++) {
      const uint32_t vat[3] = { cp->vat[i].group0, cp->vat[i].group1, cp->vat[i].group2 };
      at = put_words(at, vat, 3);
   }
   at = put_words(at, cp->array_base, GX_CP_ARRAY_COUNT);
   at = put_words(at, cp->array_stride, GX_CP_ARRAY_COUNT);
   at = put_words(at, log->bp.regs, GX_BP_REGISTER_COUNT);
   at = put_words(at, log->xf.matrices, GX_XF_MATRIX_WORDS);
   at = put_words(at, log->xf.post_matrices, GX_XF_POST_MATRIX_WORDS);
   at = put_words(at, log->xf.normal_matrices, GX_XF_NORMAL_MATRIX_WORDS);
   at = put_words(at, log->xf.lights, GX_XF_LIGHT_WORDS);
   put_words(at, log->xf.registers, GX_XF_REGISTER_COUNT);
}
