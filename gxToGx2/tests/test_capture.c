/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include "gx/capture.h"

#include <stddef.h>
#include <string.h>

typedef struct sink
{
   uint32_t cp_count;
   uint32_t last_cp_value;
   uint32_t bp_count;
} sink;

static
void
on_cp(void *user, uint8_t command, uint32_t value)
{
   (void)command;
   sink *s = user;
   s->cp_count++;
   s->last_cp_value = value;
}

static
void
on_bp(void *user, uint8_t command, uint32_t value)
{
   (void)command;
   (void)value;
   sink *s = user;
   s->bp_count++;
}

static
void
make_pair(gx_fifo_capture *capture, gx_fifo_decoder *decoder, sink *s, uint8_t *storage,
          uint32_t capacity)
{
   gx_fifo_callbacks callbacks;

   memset(s, 0, sizeof(*s));
   memset(&callbacks, 0, sizeof(callbacks));
   callbacks.user = s;
   callbacks.on_cp = on_cp;
   callbacks.on_bp = on_bp;
   GX_CHECK(gx_fifo_capture_init(capture, storage, capacity));
   GX_CHECK(gx_fifo_decoder_init(decoder, &callbacks));
}

GX_TEST(capture_init_rejects_bad_arguments)
{
   gx_fifo_capture capture;
   uint8_t storage[16];

   GX_CHECK(!gx_fifo_capture_init(NULL, storage, sizeof(storage)));
   GX_CHECK(!gx_fifo_capture_init(&capture, NULL, 4));
   GX_CHECK(gx_fifo_capture_init(&capture, NULL, 0));
   GX_CHECK(gx_fifo_capture_init(&capture, storage, sizeof(storage)));
   GX_CHECK(capture.capacity == sizeof(storage));
   GX_CHECK(capture.length == 0);
}

GX_TEST(capture_write_is_big_endian)
{
   gx_fifo_capture capture;
   uint8_t storage[8];

   gx_fifo_capture_init(&capture, storage, sizeof(storage));
   GX_CHECK(gx_fifo_capture_write(&capture, 0x61200000u));
   GX_CHECK(gx_fifo_capture_write(&capture, 0x12345600u));
   GX_CHECK(capture.length == 8);
   GX_CHECK(capture.write_count == 2);
   GX_CHECK(storage[0] == 0x61 && storage[1] == 0x20 && storage[2] == 0x00);
   GX_CHECK(storage[4] == 0x12 && storage[5] == 0x34 && storage[6] == 0x56 && storage[7] == 0x00);
}

GX_TEST(capture_overflow_refuses_writes)
{
   gx_fifo_capture capture;
   uint8_t storage[8];

   gx_fifo_capture_init(&capture, storage, sizeof(storage));
   GX_CHECK(gx_fifo_capture_write(&capture, 1));
   GX_CHECK(gx_fifo_capture_write(&capture, 2));
   GX_CHECK(!gx_fifo_capture_write(&capture, 0xDEADBEEFu));
   GX_CHECK(capture.length == 8);
   GX_CHECK(capture.lost_bytes == 4);
   GX_CHECK(capture.write_count == 2);
   GX_CHECK(storage[4] == 0 && storage[7] == 2);

   gx_fifo_capture_reset(&capture);
   GX_CHECK(capture.length == 0 && capture.lost_bytes == 0 && capture.write_count == 0);
   GX_CHECK(gx_fifo_capture_write(&capture, 0x11223344u));
   GX_CHECK(capture.write_count == 1);
}

GX_TEST(capture_drain_keeps_partial_command)
{
   gx_fifo_capture capture;
   gx_fifo_decoder decoder;
   sink s;
   uint8_t storage[32];

   make_pair(&capture, &decoder, &s, storage, sizeof(storage));

   /* A complete BP command, then the first half of a CP command. */
   GX_CHECK(gx_fifo_capture_write(&capture, 0x61200000u));
   GX_CHECK(gx_fifo_capture_write(&capture, 0x12345600u));
   GX_CHECK(gx_fifo_capture_write(&capture, 0x08050002u));
   GX_CHECK(gx_fifo_capture_drain(&capture, &decoder) == GX_FIFO_TRUNCATED);
   GX_CHECK(s.bp_count == 1);
   GX_CHECK(capture.length == 4);
   GX_CHECK(storage[0] == 0x08);

   /* The second half completes it; the rest of the word is a NOP. */
   GX_CHECK(gx_fifo_capture_write(&capture, 0x00000000u));
   GX_CHECK(gx_fifo_capture_drain(&capture, &decoder) == GX_FIFO_OK);
   GX_CHECK(s.cp_count == 1);
   GX_CHECK(s.last_cp_value == 0x20000);
   GX_CHECK(capture.length == 0);
   GX_CHECK(gx_fifo_capture_drain(&capture, &decoder) == GX_FIFO_OK);
}

GX_TEST(capture_drain_rejects_bad_arguments)
{
   gx_fifo_capture capture;
   uint8_t storage[8];

   gx_fifo_capture_init(&capture, storage, sizeof(storage));
   GX_CHECK(gx_fifo_capture_drain(NULL, NULL) == GX_FIFO_INVALID_ARGUMENT);
   GX_CHECK(gx_fifo_capture_drain(&capture, NULL) == GX_FIFO_INVALID_ARGUMENT);
}

GX_TEST(capture_decode_run_reports_consumed)
{
   gx_fifo_decoder decoder;
   gx_fifo_callbacks callbacks;
   uint32_t consumed = 99;

   memset(&callbacks, 0, sizeof(callbacks));
   GX_CHECK(gx_fifo_decoder_init(&decoder, NULL));
   const uint8_t stream[] = {0x61, 0x20, 0x00, 0x00, 0x00, 0x61, 0x20, 0x00};
   GX_CHECK(gx_fifo_decode_run(&decoder, stream, sizeof(stream), &consumed) ==
            GX_FIFO_TRUNCATED);
   GX_CHECK(consumed == 5);
   GX_CHECK(gx_fifo_decode_run(&decoder, stream, sizeof(stream), NULL) ==
            GX_FIFO_INVALID_ARGUMENT);
   decoder.command_count = 0;
   decoder.max_commands = 1;
   GX_CHECK(gx_fifo_decode_run(&decoder, stream, sizeof(stream), &consumed) == GX_FIFO_BUDGET);
   GX_CHECK(consumed == 5);
}

GX_TEST(mmio_pipe_writes_feed_capture)
{
   gx_fifo_capture capture;
   uint8_t storage[32];
   uint32_t value = 0x08050002u;

   gx_fifo_capture_init(&capture, storage, sizeof(storage));
   GX_CHECK(gx_mmio(&capture, GX_PIPE_BASE, 4, true, &value));
   GX_CHECK(gx_mmio(&capture, GX_PIPE_BASE + GX_PIPE_SIZE - 4, 4, true, &value));
   GX_CHECK(capture.length == 8);
   GX_CHECK(capture.write_count == 2);
   GX_CHECK(capture.pipe_slot_mask == 0x8001u);
   GX_CHECK(storage[0] == 0x08);
}

GX_TEST(mmio_rejects_unsupported_accesses)
{
   gx_fifo_capture capture;
   uint8_t storage[8];
   uint32_t value = 1;

   gx_fifo_capture_init(&capture, storage, sizeof(storage));
   GX_CHECK(!gx_mmio(&capture, GX_PIPE_BASE, 3, true, &value));
   GX_CHECK(!gx_mmio(&capture, GX_PIPE_BASE, 4, false, &value));
   GX_CHECK(!gx_mmio(&capture, GX_PIPE_BASE, 8, true, &value));
   GX_CHECK(!gx_mmio(&capture, GX_PIPE_BASE + GX_PIPE_SIZE, 4, true, &value));
   GX_CHECK(!gx_mmio(NULL, GX_PIPE_BASE, 4, true, &value));
   GX_CHECK(!gx_mmio(&capture, GX_PIPE_BASE, 4, true, NULL));
   GX_CHECK(capture.write_count == 0);
   GX_CHECK(!gx_mmio(&capture, GX_CP_BASE - 4, 4, false, &value));
}

GX_TEST(mmio_cp_reads_report_ready_fifo)
{
   gx_fifo_capture capture;
   uint8_t storage[8];
   uint32_t value = 0xFFFFFFFFu;

   gx_fifo_capture_init(&capture, storage, sizeof(storage));
   GX_CHECK(gx_mmio(&capture, GX_CP_BASE, 4, false, &value));
   GX_CHECK(value == 0);
   GX_CHECK(gx_mmio(&capture, GX_CP_BASE + 0x1Cu, 2, false, &value));
   GX_CHECK(value == 0);
   GX_CHECK(!gx_mmio(&capture, GX_CP_BASE, 4, false, NULL));
}

GX_TEST(capture_trace_counts_classes)
{
   gx_trace trace;
   gx_fifo_decoder decoder;
   uint8_t storage[128];
   gx_fifo_capture capture;

   GX_CHECK(!gx_trace_init(NULL, &decoder));
   GX_CHECK(gx_trace_init(&trace, &decoder));
   GX_CHECK(trace.cp == 0);
   GX_CHECK(gx_fifo_capture_init(&capture, storage, sizeof(storage)));

   /* VCD position direct, VAT A float xyz, then three triangles. CP commands
    * are six bytes, so each is followed by a two-byte NOP pad. */
   /* CP commands are six bytes, so each is followed by a two-byte NOP pad. */
   const uint32_t words[] = {0x08500000u, 0x02000000u, 0x08700000u, 0x00090000u,
                              0x61201234u, 0x56000000u, 0x00000000u,
                              0x90000300u, 0, 0, 0, 0, 0, 0, 0, 0, 0};
   for (unsigned i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
      GX_CHECK(gx_fifo_capture_write(&capture, words[i]));
   }
   GX_CHECK(gx_fifo_capture_drain(&capture, &decoder) == GX_FIFO_OK);
   GX_CHECK(trace.cp == 2);
   GX_CHECK(trace.bp == 1);
   GX_CHECK(trace.primitives == 1);
   GX_CHECK(trace.vertices == 3);
   GX_CHECK(trace.unknown == 0);
   GX_CHECK(trace.xf == 0 && trace.lists == 0 && trace.misc == 0);
   GX_CHECK(gx_trace_init(&trace, &decoder));
   GX_CHECK(trace.cp == 0);
}

GX_TEST(capture_appends_partial_pipe_writes)
{
   gx_fifo_capture capture;
   uint8_t storage[16];
   uint32_t opcode = 0x61;
   uint32_t value = 0x20ABCDEF;

   gx_fifo_capture_init(&capture, storage, sizeof(storage));

   /* libogc writes the opcode as a byte and the value as a word. The pipe is
    * a byte stream, so a five-byte command is followed directly by the next. */
   GX_CHECK(gx_mmio(&capture, GX_PIPE_BASE, 1, true, &opcode));
   GX_CHECK(gx_mmio(&capture, GX_PIPE_BASE, 4, true, &value));
   GX_CHECK(capture.length == 5);
   GX_CHECK(storage[0] == 0x61 && storage[1] == 0x20 && storage[2] == 0xAB);
   GX_CHECK(storage[4] == 0xEF);

   opcode = 0x08;
   GX_CHECK(gx_mmio(&capture, GX_PIPE_BASE, 1, true, &opcode));
   GX_CHECK(capture.length == 6 && storage[5] == 0x08);

   /* A 16-bit write appends its low two bytes, most significant first. */
   uint32_t half = 0x1234;
   GX_CHECK(gx_mmio(&capture, GX_PIPE_BASE + 0x1Cu, 2, true, &half));
   GX_CHECK(capture.length == 8);
   GX_CHECK(storage[6] == 0x12 && storage[7] == 0x34);

   /* Zero-sized, oversized and unbacked accesses are refused. */
   GX_CHECK(!gx_mmio(&capture, GX_PIPE_BASE, 0, true, &half));
   GX_CHECK(!gx_mmio(&capture, GX_PIPE_BASE, 8, true, &half));
   GX_CHECK(!gx_mmio(NULL, GX_PIPE_BASE, 1, true, &half));
}

/* A draw that arrives in pieces is not sized again until all of it is here:
 * the second drain would fail if it looked, because the vertex format has
 * been taken away behind the decoder's back. */
GX_TEST(capture_drain_waits_for_the_whole_primitive)
{
   gx_fifo_capture capture;
   gx_fifo_decoder decoder;
   sink s;
   uint8_t storage[64];

   make_pair(&capture, &decoder, &s, storage, sizeof(storage));
   gx_cp_load(&decoder.cp, 0x50, 1u << 9);          /* position: direct */
   gx_cp_load(&decoder.cp, 0x70, 1u | (4u << 1));   /* XYZ, f32 */
   GX_CHECK(gx_fifo_capture_write_partial(&capture, 0x90u, 1)); /* triangles */
   GX_CHECK(gx_fifo_capture_write_partial(&capture, 3u, 2));
   GX_CHECK(gx_fifo_capture_write(&capture, 0));
   GX_CHECK(gx_fifo_capture_drain(&capture, &decoder) == GX_FIFO_TRUNCATED);
   GX_CHECK(capture.length == 7);
   GX_CHECK(capture.wanted == 3u + 3u * 12u);

   gx_cp_load(&decoder.cp, 0x50, 0);
   GX_CHECK(gx_fifo_capture_drain(&capture, &decoder) == GX_FIFO_TRUNCATED);
   GX_CHECK(capture.length == 7);

   gx_cp_load(&decoder.cp, 0x50, 1u << 9);
   for (unsigned i = 0; i < 8; i++) {
      GX_CHECK(gx_fifo_capture_write(&capture, 0));
   }
   GX_CHECK(gx_fifo_capture_drain(&capture, &decoder) == GX_FIFO_OK);
   GX_CHECK(capture.length == 0);
   GX_CHECK(capture.wanted == 0);
}
