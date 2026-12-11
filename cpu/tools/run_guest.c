#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wii/cpu.h"
#include "wii/dol.h"
#include "wii/ios.h"
#include "wii/memory.h"

#ifdef WII_HAVE_GXTOGX2
#include "gx/capture.h"
#include "gx/draw.h"
#endif

static uint8_t *
read_file(const char *path, size_t *out_size)
{
   FILE *file = fopen(path, "rb");
   if (!file) {
      perror(path);
      return NULL;
   }

   if (fseek(file, 0, SEEK_END) != 0) {
      fclose(file);
      return NULL;
   }
   const long length = ftell(file);
   if (length < 0) {
      fclose(file);
      return NULL;
   }
   rewind(file);

   uint8_t *data = malloc(length ? (size_t) length : 1u);
   if (!data) {
      fclose(file);
      return NULL;
   }
   if (fread(data, 1, (size_t) length, file) != (size_t) length) {
      free(data);
      fclose(file);
      return NULL;
   }

   fclose(file);
   *out_size = (size_t) length;
   return data;
}

static bool
parse_number(const char *text, uint64_t maximum, uint64_t *result)
{
   char *end = NULL;

   if (!text || text[0] == '\0' || text[0] == '-') {
      return false;
   }

   errno = 0;
   const unsigned long long value = strtoull(text, &end, 0);
   if (errno == ERANGE || !end || *end != '\0' || value > maximum) {
      return false;
   }

   *result = (uint64_t) value;
   return true;
}

typedef struct ios_tick_ctx
{
   wii_ios *ios;
   wii_cpu *cpu;
} ios_tick_ctx;

static void
ios_tick(void *ctx)
{
   ios_tick_ctx *state = ctx;
   /* libogc uses rfi to enter its dispatcher as well as to leave it. RI remains
    * clear throughout the dispatcher; the external-entry latch does not. */
   wii_ios_set_irq_active(state->ios, (state->cpu->msr & WII_MSR_RI) == 0);
   wii_ios_tick(state->ios);
}

int
main(int argc, char **argv)
{
   uint64_t max_steps = 1000000;
   uint64_t dump_address = 0;

   if (argc < 2 || argc > 4) {
      fprintf(stderr,
              "usage: %s <guest.dol|guest.elf> [max_steps] [dump_address]\n",
              argv[0]);
      return 2;
   }
   if ((argc >= 3 && !parse_number(argv[2], UINT64_MAX, &max_steps)) ||
       (argc == 4 && !parse_number(argv[3], UINT32_MAX, &dump_address))) {
      fprintf(stderr, "invalid numeric argument\n");
      return 2;
   }

   size_t file_size = 0;
   uint8_t *file_data = read_file(argv[1], &file_size);
   if (!file_data) {
      return 2;
   }

   uint8_t *mem1 = calloc(1, WII_MEM1_SIZE);
   uint8_t *mem2 = calloc(1, WII_MEM2_SIZE);
   if (!mem1 || !mem2) {
      fprintf(stderr, "out of memory\n");
      free(file_data);
      free(mem1);
      free(mem2);
      return 2;
   }

   wii_memory memory;
   if (!wii_memory_init(&memory, mem1, WII_MEM1_SIZE, mem2, WII_MEM2_SIZE)) {
      fprintf(stderr, "failed to initialise guest memory\n");
      free(file_data);
      free(mem1);
      free(mem2);
      return 2;
   }

   memory.permissive_mmio = true;
   wii_ios ios;
   wii_irq irq;
   wii_dsp dsp;
   wii_irq_init(&irq);
   wii_dsp_init(&dsp);
   wii_ios_init(&ios, &memory);
   wii_ios_attach_irq(&ios, &irq);
   wii_ios_attach_dsp(&ios, &dsp);

#ifdef WII_HAVE_GXTOGX2
   /* Capture GX commands written through the write-gather pipe. */
   static uint8_t gx_capture_bytes[256 * 1024];
   gx_fifo_capture gx_capture;
   gx_fifo_capture_init(&gx_capture, gx_capture_bytes, sizeof(gx_capture_bytes));
   wii_ios_attach_broadway(&ios, gx_mmio, &gx_capture);
#endif

   wii_image_info info;
   char error[128] = { 0 };
   const bool is_elf = file_size >= 4 && memcmp(file_data, "\x7f" "ELF", 4) == 0;
   const bool loaded = is_elf
      ? wii_load_elf(&memory, file_data, file_size, &info, error, sizeof(error))
      : wii_load_dol(&memory, file_data, file_size, &info, error, sizeof(error));

   if (!loaded) {
      fprintf(stderr, "load failed: %s\n", error);
      free(file_data);
      free(mem1);
      free(mem2);
      return 1;
   }

   printf("loaded %s: entry 0x%08X text 0x%08X..0x%08X\n",
          is_elf ? "ELF" : "DOL", info.entry, info.text_min, info.text_max);

   wii_cpu cpu;
   wii_cpu_init(&cpu, &memory, info.entry);
   wii_cpu_set_guest_mode(&cpu, true);
   wii_cpu_set_sc_halt(&cpu, true);
   wii_cpu_attach_irq(&cpu, &irq);
   ios_tick_ctx tick_ctx = { &ios, &cpu };
   wii_cpu_set_tick(&cpu, ios_tick, &tick_ctx);

   const wii_halt_reason reason = wii_cpu_run(&cpu, max_steps);

   printf("halt: %s after %llu instructions, pc 0x%08X\n",
          wii_halt_reason_name(reason), (unsigned long long) cpu.instructions,
          cpu.pc);

   for (unsigned i = 3; i <= 10; i++) {
      printf("r%u = 0x%08X%s", i, cpu.gpr[i], (i % 4 == 2) ? "\n" : "  ");
   }
   printf("lr = 0x%08X ctr = 0x%08X cr = 0x%08X\n",
          cpu.lr, cpu.ctr, cpu.cr);
   printf("exceptions = %u first pc 0x%08X vector 0x%08X\n",
          cpu.exception_count, cpu.first_exception_pc,
          cpu.first_exception_vector);
   printf("dar=0x%08X dsisr=0x%08X\n", cpu.dar, cpu.dsisr);
   printf("ipc msg=%08X ctrl=%08X arm=%08X irq=%08X/%08X msr=%08X\n",
          ios.ppcmsg, ios.ppcctrl, ios.armmsg, irq.flags, irq.mask, cpu.msr);
   printf("ios requests=%u last=%s\n", ios.request_count, ios.last_path);
   printf("irq raise=%u clear=%u\n", irq.raise_count, irq.clear_count);
#ifdef WII_HAVE_GXTOGX2
   printf("gx pipe writes=%u captured=%u bytes lost=%u bytes\n",
          gx_capture.write_count, gx_capture.length, gx_capture.lost_bytes);

   /* Decode the trace into a command histogram. The decoder keeps CP state,
    * so primitive commands are sized the way the hardware would size them. */
   gx_fifo_decoder gx_trace_decoder;
   gx_trace gx_trace;

   const uint32_t gx_captured_bytes = gx_capture.length;
   gx_trace_init(&gx_trace, &gx_trace_decoder);
   const gx_fifo_status gx_status = gx_fifo_capture_drain(&gx_capture, &gx_trace_decoder);
   printf("gx decode status=%d cp=%u xf=%u indexed=%u bp=%u primitives=%u lists=%u "
          "misc=%u unknown=%u vertices=%u\n",
          (int) gx_status, gx_trace.cp, gx_trace.xf, gx_trace.indexed, gx_trace.bp,
          gx_trace.primitives, gx_trace.lists, gx_trace.misc, gx_trace.unknown,
          gx_trace.vertices);

   gx_fifo_decoder packet_decoder;
   gx_fifo_callbacks packet_callbacks;
   gx_packet_builder packet_builder;
   gx_draw_packet packet;
   memset(&packet_callbacks, 0, sizeof(packet_callbacks));
   gx_fifo_decoder_init(&packet_decoder, &packet_callbacks);
   gx_packet_builder_init(&packet_builder, &packet_decoder, &packet);
   packet_callbacks.user = &packet_builder;
   packet_callbacks.on_primitive = gx_packet_builder_on_primitive;
   gx_fifo_decoder_init(&packet_decoder, &packet_callbacks);
   gx_packet_builder_init(&packet_builder, &packet_decoder, &packet);
   const gx_fifo_status packet_status =
      gx_fifo_decode(&packet_decoder, gx_capture_bytes, gx_captured_bytes);
   printf("gx packet status=%d failed=%d primitive=%u vertices=%u stride=%u\n",
          (int) packet_status, packet_builder.failed ? 1 : 0,
          packet.primitive, packet.vertex_count, packet.vertex_stride);
   if (packet.vertex_count > 0) {
      printf("gx packet v0=(%.1f,%.1f,%.1f) rgba=%u,%u,%u,%u\n",
             packet.vertices[0].position[0], packet.vertices[0].position[1],
             packet.vertices[0].position[2], packet.vertices[0].color[0],
             packet.vertices[0].color[1], packet.vertices[0].color[2],
             packet.vertices[0].color[3]);
   }
   const char *packet_path = getenv("WII_GX_PACKET");
   if (packet_path) {
      uint8_t packet_bytes[GX_PACKET_HEADER_SIZE +
                          GX_PACKET_MAX_VERTICES * 16u];
      size_t packet_size = 0;
      if (!gx_packet_serialize(&packet, packet_bytes, sizeof(packet_bytes),
                               &packet_size)) {
         fprintf(stderr, "failed to serialize GX packet\n");
      } else {
         FILE *packet_file = fopen(packet_path, "wb");
         if (!packet_file ||
             fwrite(packet_bytes, 1, packet_size, packet_file) != packet_size) {
            fprintf(stderr, "failed to write GX packet\n");
            if (packet_file) {
               fclose(packet_file);
            }
         } else {
            fclose(packet_file);
            printf("gx packet written to %s (%zu bytes)\n", packet_path,
                   packet_size);
         }
      }
   }
   gx_fifo_capture_reset(&gx_capture);

   const char *gx_trace_path = getenv("WII_GX_TRACE");
   if (gx_trace_path) {
      /* The file holds the bytes the decoder could not account for, if any. */
      FILE *trace = fopen(gx_trace_path, "wb");
      if (trace) {
         fwrite(gx_capture_bytes, 1, gx_capture.length, trace);
         fclose(trace);
      }
   }
#endif
   printf("cpu in_irq=%d ios completion=%d ack=%d irq_active=%d\n", cpu.in_irq,
          ios.completion_pending, ios.ack_pending, ios.irq_active);

   if (argc == 4) {
      for (unsigned i = 0; i < 4; i++) {
         uint32_t word = 0;
         const uint32_t address = (uint32_t) dump_address + i * 4u;
         if (wii_mem_read(&memory, address, 4, &word)) {
            printf("mem[0x%08X] = 0x%08X\n", address, word);
         } else {
            printf("mem[0x%08X] = <fault>\n", address);
         }
      }
   }

   const int result = reason == WII_HALT_SC ? 0 : 1;
   free(file_data);
   free(mem1);
   free(mem2);
   return result;
}
