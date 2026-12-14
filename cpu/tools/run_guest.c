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
#ifdef WII_HAVE_GXTOGX2
   wii_irq *irq;
   gx_fifo_capture *capture;
   gx_fifo_decoder *trace;
   gx_trace *counts;
#endif
} ios_tick_ctx;

/* PI cause bit for the pixel engine finish signal (PE_FINISH is bit 10 of
 * INTSR; libogc maps it to IRQ_PI_PEFINISH). */
#define PI_PE_FINISH (1u << 10)
/* PI cause bit for the pixel engine token signal. */
#define PI_PE_TOKEN (1u << 9)
/* PE interrupt status/control. Writing bit 3 (finish) or bit 2 (token)
 * acknowledges that interrupt, which drops its PI cause line. */
#define PE_INTERRUPT_STATUS 0xCC00100Au
#define PE_ACK_FINISH 0x08u
#define PE_ACK_TOKEN  0x04u

#ifdef WII_HAVE_GXTOGX2
typedef struct
{
   gx_fifo_capture *capture;
   wii_irq *irq;
} broadway_ctx;

/* Unmodelled Broadway devices: the PE interrupt acknowledgement, then GX. */
static bool
broadway_mmio(void *ctx, uint32_t address, unsigned size, bool write, uint32_t *value)
{
   broadway_ctx *state = ctx;
   if (write && value != NULL && address == PE_INTERRUPT_STATUS && size == 2) {
      if (*value & PE_ACK_FINISH) {
         wii_irq_clear(state->irq, PI_PE_FINISH);
      }
      if (*value & PE_ACK_TOKEN) {
         wii_irq_clear(state->irq, PI_PE_TOKEN);
      }
      return true;
   }
   return gx_mmio(state->capture, address, size, write, value);
}
#endif

static void
ios_tick(void *ctx)
{
   ios_tick_ctx *state = ctx;

   /* WII_WATCH=<addr>[,<expected>] reports the first tick at which the word at
    * an address differs from the expected value (default 0). */
   static uint32_t watch_address;
   static uint32_t watch_expected;
   static bool watch_armed;
   if (!watch_armed) {
      const char *watch_env = getenv("WII_WATCH");
      watch_expected = 0;
      watch_armed = true;
      if (watch_env) {
         unsigned long address = 0;
         unsigned long expected = 0;
         if (sscanf(watch_env, "%lx,%lx", &address, &expected) >= 1) {
            watch_address = (uint32_t)address;
            watch_expected = (uint32_t)expected;
            watch_armed = false;
         }
      }
   }
   /* Report the first unimplemented guest instruction of the run. */
   static uint32_t seen_unsupported;
   if (state->cpu->unsupported_count > seen_unsupported && seen_unsupported == 0) {
      printf("first unsupported: pc 0x%08X instruction 0x%08X lr 0x%08X r1 0x%08X\n",
             state->cpu->last_unsupported_pc, state->cpu->last_unsupported_instruction,
             state->cpu->lr, state->cpu->gpr[1]);
   }
   seen_unsupported = state->cpu->unsupported_count;

   if (!watch_armed && state->ios && state->ios->memory) {
      uint32_t word = 0;
      if (wii_mem_read(state->ios->memory, watch_address, 4, &word) &&
          word != watch_expected) {
         printf("watch: mem[0x%08X] = 0x%08X at pc 0x%08X after %llu instructions\n",
                watch_address, word, state->cpu->pc,
                (unsigned long long)state->cpu->instructions);
         watch_armed = true;
      }
   }

#ifdef WII_HAVE_GXTOGX2
   /* Keep up with the guest's GX stream. GX_DrawDone sleeps until the pixel
    * engine reports finish, which real hardware raises after the draw-done
    * register write; deliver it once that write has been seen. */
   if (state->capture != NULL) {
      const uint32_t before = state->counts->draw_done;
      gx_fifo_capture_drain(state->capture, state->trace);
      if (state->counts->draw_done != before && state->irq != NULL) {
         wii_irq_raise(state->irq, PI_PE_FINISH);
      }
   }
#endif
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

   wii_wpad wpad;
   wii_wpad_init(&wpad);
   wii_ios_attach_wpad(&ios, &wpad);
   wii_bt bt;
   wii_bt_init(&bt);
   wii_ios_attach_bt(&ios, &bt);
   const char *wpad_buttons = getenv("WII_WPAD_BUTTONS");
   if (wpad_buttons) {
      const unsigned long buttons = strtoul(wpad_buttons, NULL, 16);
      const unsigned long slot = getenv("WII_WPAD_SLOT")
         ? strtoul(getenv("WII_WPAD_SLOT"), NULL, 10) : 0;
      if (slot < WII_WPAD_MAX_SLOTS &&
          wii_wpad_set_connected(&wpad, (unsigned) slot, true)) {
         wii_wpad_set_buttons(&wpad, (unsigned) slot, (uint32_t) buttons);
      }
   }
   const char *wpad_accel = getenv("WII_WPAD_ACCEL");
   if (wpad_accel) {
      int x = 0;
      int y = 0;
      int z = 0;
      const unsigned slot = getenv("WII_WPAD_SLOT")
         ? (unsigned) strtoul(getenv("WII_WPAD_SLOT"), NULL, 10) : 0;
      if (slot < WII_WPAD_MAX_SLOTS &&
          sscanf(wpad_accel, "%d,%d,%d", &x, &y, &z) == 3) {
         wii_wpad_set_accel(&wpad, slot, (int16_t) x, (int16_t) y, (int16_t) z);
      }
   }

#ifdef WII_HAVE_GXTOGX2
   /* Capture GX commands written through the write-gather pipe. */
   static uint8_t gx_capture_bytes[256 * 1024];
   gx_fifo_capture gx_capture;
   gx_fifo_capture_init(&gx_capture, gx_capture_bytes, sizeof(gx_capture_bytes));
   broadway_ctx broadway = { &gx_capture, &irq };
   wii_ios_attach_broadway(&ios, broadway_mmio, &broadway);
   gx_fifo_decoder gx_trace_decoder;
   gx_trace gx_trace;
   gx_trace_init(&gx_trace, &gx_trace_decoder);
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
   /* Keep the optional GX fields out of the no-submodule build used by CI. */
   ios_tick_ctx tick_ctx = { 0 };
   tick_ctx.ios = &ios;
   tick_ctx.cpu = &cpu;
#ifdef WII_HAVE_GXTOGX2
   tick_ctx.irq = &irq;
   tick_ctx.capture = &gx_capture;
   tick_ctx.trace = &gx_trace_decoder;
   tick_ctx.counts = &gx_trace;
#endif
   wii_cpu_set_tick(&cpu, ios_tick, &tick_ctx);

   /* WII_TRACE=<n> keeps the last n program counters before the halt. */
   uint32_t trace_size = 0;
   uint32_t trace_count = 0;
   static uint32_t trace_pcs[4096];
   const char *trace_env = getenv("WII_TRACE");
   if (trace_env) {
      trace_size = (uint32_t)strtoul(trace_env, NULL, 10);
      if (trace_size == 0 || trace_size > 4096) {
         trace_size = 64;
      }
   }

   wii_halt_reason reason = WII_HALT_NONE;
   for (uint64_t step = 0; reason == WII_HALT_NONE; step++) {
      if (step >= max_steps) {
         reason = WII_HALT_STEP_LIMIT;
         break;
      }
      /* WII_TRACE_IGNORE=<lo>,<hi> leaves an address range out of the trace,
       * such as a dispatcher the guest re-enters constantly. */
      static uint32_t ignore_lo;
      static uint32_t ignore_hi;
      static bool ignore_ready;
      if (!ignore_ready) {
         const char *ignore_env = getenv("WII_TRACE_IGNORE");
         ignore_ready = true;
         if (ignore_env && sscanf(ignore_env, "%x,%x", &ignore_lo, &ignore_hi) == 2) {
            ignore_hi = ignore_hi < ignore_lo ? ignore_lo : ignore_hi;
         } else {
            ignore_lo = ignore_hi + 1;
         }
      }
      /* WII_TRACE_CALLS=<addr> prints the caller's link register on entry. */
      static uint32_t call_site;
      static bool call_ready;
      if (!call_ready) {
         const char *call_env = getenv("WII_TRACE_CALLS");
         call_ready = true;
         call_site = call_env ? (uint32_t)strtoul(call_env, NULL, 16) : 0;
      }
      if (call_site != 0 && cpu.pc == call_site) {
         printf("call %08X from lr=%08X r1=%08X\n", cpu.pc, cpu.lr, cpu.gpr[1]);
      }
      /* WII_BREAK=<addr>[,<hit>] stops before the hit-th (default first)
       * execution of addr and reports the exception state and every GPR, e.g.
       * on entry to a guest panic handler. */
      static uint32_t break_pc;
      static unsigned long break_hits = 1;
      static bool break_ready;
      if (!break_ready) {
         const char *break_env = getenv("WII_BREAK");
         break_ready = true;
         if (break_env) {
            unsigned long pc = 0;
            if (sscanf(break_env, "%lx,%lu", &pc, &break_hits) >= 1) {
               break_pc = (uint32_t)pc;
               break_hits = break_hits ? break_hits : 1;
            }
         }
      }
      if (break_pc != 0 && cpu.pc == break_pc && --break_hits == 0) {
         printf("break %08X: srr0=%08X srr1=%08X dar=%08X dsisr=%08X lr=%08X\n",
                cpu.pc, cpu.srr0, cpu.srr1, cpu.dar, cpu.dsisr, cpu.lr);
         for (unsigned i = 0; i < 32; i++) {
            printf("r%-2u=%08X%s", i, cpu.gpr[i], (i % 8 == 7) ? "\n" : " ");
         }
         for (unsigned i = 0; i < 32; i++) {
            printf("f%-2u=%-13g%s", i, cpu.fpr[i], (i % 8 == 7) ? "\n" : " ");
         }
         printf("cr=%08X fpscr=%08X\n", cpu.cr, cpu.fpscr);
         break;
      }
      if (trace_size != 0 && !(cpu.pc >= ignore_lo && cpu.pc <= ignore_hi)) {
         trace_pcs[trace_count++ % trace_size] = cpu.pc;
      }
      /* WII_WATCH_GPR=<n> reports every step that changes GPR n, such as a
       * clobbered small-data anchor (r2/r13). */
      static int watch_gpr = -1;
      static bool watch_gpr_ready;
      if (!watch_gpr_ready) {
         const char *gpr_env = getenv("WII_WATCH_GPR");
         watch_gpr_ready = true;
         if (gpr_env) {
            const unsigned long n = strtoul(gpr_env, NULL, 10);
            watch_gpr = n < 32 ? (int)n : -1;
         }
      }
      const uint32_t watch_pc = cpu.pc;
      const uint32_t watch_before = watch_gpr >= 0 ? cpu.gpr[watch_gpr] : 0;
      wii_cpu_step(&cpu);
      if (watch_gpr >= 0 && cpu.gpr[watch_gpr] != watch_before) {
         printf("gpr r%d: 0x%08X -> 0x%08X at pc 0x%08X (next 0x%08X)\n",
                watch_gpr, watch_before, cpu.gpr[watch_gpr], watch_pc, cpu.pc);
      }
      reason = cpu.halt;
   }

   printf("halt: %s after %llu instructions, pc 0x%08X\n",
          wii_halt_reason_name(reason), (unsigned long long) cpu.instructions,
          cpu.pc);

   for (unsigned i = 3; i <= 10; i++) {
      printf("r%u = 0x%08X%s", i, cpu.gpr[i], (i % 4 == 2) ? "\n" : "  ");
   }
   printf("lr = 0x%08X ctr = 0x%08X cr = 0x%08X\n",
          cpu.lr, cpu.ctr, cpu.cr);
   printf("unsupported instructions=%u last pc 0x%08X instruction 0x%08X\n",
          cpu.unsupported_count, cpu.last_unsupported_pc,
          cpu.last_unsupported_instruction);
   printf("exceptions = %u first pc 0x%08X vector 0x%08X\n",
          cpu.exception_count, cpu.first_exception_pc,
          cpu.first_exception_vector);
   for (uint32_t i = 0; i < trace_count && i < trace_size; i++) {
      if (i % 8 == 0) {
         printf("trace:");
      }
      printf(" %08X", trace_pcs[(trace_count + i) % trace_size]);
      if (i % 8 == 7) {
         printf("\n");
      }
   }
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
   const uint32_t gx_captured_bytes = gx_capture.length;
   if (getenv("WII_GX_DUMP")) {
      /* Undrained bytes are shown first; the rest was consumed by the tick. */
      for (unsigned i = 0; i < gx_capture.length; i++) {
         printf("%02X%s", gx_capture_bytes[i], i % 16 == 15 ? "\n" : " ");
      }
   }
   const gx_fifo_status gx_status = gx_fifo_capture_drain(&gx_capture, &gx_trace_decoder);
   printf("gx decode status=%d cp=%u xf=%u indexed=%u bp=%u primitives=%u lists=%u "
          "misc=%u unknown=%u vertices=%u draw_done=%u\n",
          (int) gx_status, gx_trace.cp, gx_trace.xf, gx_trace.indexed, gx_trace.bp,
          gx_trace.primitives, gx_trace.lists, gx_trace.misc, gx_trace.unknown,
          gx_trace.vertices, gx_trace.draw_done);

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
   printf("cpu in_irq=%d ios replies=%u overflow=%u ack=%u irq_active=%d\n",
          cpu.in_irq, ios.reply_count, ios.reply_overflow, ios.ack_pending,
          ios.irq_active);
   printf("bt fd=%d commands=%u last=0x%04X unknown=%u last_unknown=0x%04X "
          "events_queued=%u dropped=%u acl_out=%u scan=0x%02X name=\"%s\" "
          "pending_reads=%u/%u\n",
          ios.bt_fd, bt.command_count, bt.last_opcode, bt.unknown_commands,
          bt.last_unknown_opcode, bt.events.count, bt.events.dropped,
          bt.acl_out_count, bt.scan_enable, bt.local_name,
          ios.bt_event_reads.count, ios.bt_acl_reads.count);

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
