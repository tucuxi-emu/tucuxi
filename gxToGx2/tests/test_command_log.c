/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The log's storage; cpu/tests/test_gpu.c fills one from the decoder. */
#include "test.h"

#include <string.h>

#include "gx/command_log.h"

static gx_cp_state s_cp;
static gx_bp_state s_bp;
static gx_xf_state s_xf;

GX_TEST(command_log_stops_at_a_command_that_does_not_fit)
{
   gx_command_log log;
   uint8_t bytes[12];
   gx_command_time times[1];
   gx_command_log_init(&log, bytes, sizeof(bytes), times, 1);
   GX_CHECK(!log.whole);
   gx_command_log_start(&log, &s_cp, &s_bp, &s_xf, 7);
   GX_CHECK(log.whole && log.started == 7);
   gx_command_log_bp(&log, 0x41, 0x123456);
   gx_command_log_cp(&log, 0x50, 0x01020304);
   GX_CHECK(log.length == 11 && log.lost == 0);
   GX_CHECK(memcmp(bytes, "\x61\x41\x12\x34\x56\x08\x50\x01\x02\x03\x04", 11) == 0);
   gx_command_log_bp(&log, 0x41, 0);
   GX_CHECK(log.length == 11 && log.lost == 5);
   const gx_command_time time = { 0 };
   gx_command_log_time(&log, &time);
   gx_command_log_time(&log, &time);
   GX_CHECK(log.time_count == 1 && log.times_lost == 1);
   gx_command_log_start(&log, &s_cp, &s_bp, &s_xf, 9);
   GX_CHECK(log.length == 0 && log.lost == 0 && log.time_count == 0);
}

GX_TEST(command_log_registers_are_in_their_documented_places)
{
   static gx_command_log log;
   static uint8_t out[GX_COMMAND_LOG_REGISTER_BYTES];
   s_cp.vcd_hi = 0xA1B2C3D4u;
   s_cp.vat[7].group2 = 1;
   s_cp.array_base[0] = 2;
   s_cp.array_stride[15] = 3;
   s_bp.regs[0x41] = 4;
   s_xf.matrices[0] = 5;
   s_xf.registers[GX_XF_REGISTER_COUNT - 1u] = 6;
   gx_command_log_start(&log, &s_cp, &s_bp, &s_xf, 0);
   gx_command_log_registers(&log, out);
   GX_CHECK(memcmp(out + 12, "\xA1\xB2\xC3\xD4", 4) == 0);
   GX_CHECK(out[4 * 27 + 3] == 1);
   GX_CHECK(out[4 * 28 + 3] == 2);
   GX_CHECK(out[4 * 59 + 3] == 3);
   GX_CHECK(out[4 * (60 + 0x41) + 3] == 4);
   GX_CHECK(out[4 * 316 + 3] == 5);
   GX_CHECK(out[sizeof(out) - 1] == 6);
}
