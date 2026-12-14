/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file main.c
 * @brief Wii U host for the Phase 2 VM.
 *
 * Builds the guest machine with the shared VM library (lib/, vm/machine.h:
 * guest RAM mapped when possible, vIOS and its devices, the NAND, the CPU),
 * loads a DOL from the SD card (or a built-in fallback program), runs the
 * interpreter and prints the result.
 *
 * Built with gxToGx2 (WII_HAVE_GXTOGX2), it is the full Wii to
 * Wii U graphics path instead: the guest runs in slices between frames, its GX
 * commands go through the wii_gpu device, and each completed guest frame is
 * drawn with GX2 on the TV and the GamePad. The console is replaced by the
 * picture, so progress is logged over UDP and to sd:/vm_test.txt, and the
 * clear colour shows the VM state (see vm_status_colour()).
 *
 * The guest NAND (/dev/fs and NAND file paths) is the SD card directory
 * sd:/wiiu/vm/nand, created on first run with a default SYSCONF and
 * setting.txt. The SD card stays mounted while the guest runs.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <whb/log.h>
#include <whb/log_console.h>
#include <whb/proc.h>
#include <whb/sdcard.h>

#include "vm/file.h"
#include "vm/machine.h"
#include "vm/perf.h"
#include "wii/cpu.h"
#include "wii/memory.h"
#include "wii/nand.h"

#ifdef WII_HAVE_GXTOGX2
#include <whb/gfx.h>
#include <whb/log_udp.h>

#include "gx/gx2_renderer.h"
#include "wii/gpu.h"
#endif

static void
fallback_program(wii_memory *memory)
{
   static const uint32_t code[] = {
      0x3860002Au, /* addi r3, r0, 42 */
      0x3C808000u, /* lis r4, 0x8000 */
      0x90641000u, /* stw r3, 0x1000(r4) */
      0x44000002u, /* sc */
   };
   for (size_t i = 0; i < sizeof(code) / sizeof(code[0]); i++) {
      wii_mem_write(memory, 0x80003100u + (uint32_t) i * 4, 4, code[i]);
   }
}

/* Attach the guest NAND on the SD card (which must be mounted) and log the
 * outcome. */
static void
attach_nand(vm_machine *machine)
{
   int32_t installed = WII_FS_OK;
   if (!vm_machine_attach_sd_nand(machine, &installed)) {
      WHBLogPrint("vm_test: no NAND (sd:/wiiu/vm/nand unusable)");
      return;
   }
   if (installed != WII_FS_OK) {
      WHBLogPrintf("vm_test: SYSCONF install failed (%d)", (int) installed);
   }
   WHBLogPrint("vm_test: NAND at sd:/wiiu/vm/nand");
}

/* Load sd:/wiiu/vm/test.dol if there is one. */
static bool
load_test_dol(vm_machine *machine, uint32_t *entry)
{
   char path[256];
   snprintf(path, sizeof(path), "%s/wiiu/vm/test.dol", WHBGetSdCardMountPath());
   char error[128] = { 0 };
   switch (vm_machine_load_dol(machine, path, entry, error, sizeof(error))) {
   case VM_LOAD_OK:
      WHBLogPrint("vm_test: loaded sd:/wiiu/vm/test.dol");
      return true;
   case VM_LOAD_INVALID:
      WHBLogPrintf("vm_test: DOL load failed: %s", error);
      return false;
   case VM_LOAD_MISSING:
   default:
      return false;
   }
}

static void
write_result(bool mapped, bool loaded, const char *halt, uint32_t pc,
             uint32_t r3, const uint32_t words[4], const char *extra)
{
   if (!WHBMountSdCard()) {
      return;
   }

   char path[256];
   snprintf(path, sizeof(path), "%s/vm_test.txt", WHBGetSdCardMountPath());
   FILE *file = fopen(path, "w");
   if (file) {
      fprintf(file, "memory=%s\n", mapped ? "mapped" : "flat");
      fprintf(file, "program=%s\n", loaded ? "dol" : "fallback");
      fprintf(file, "halt=%s\n", halt);
      fprintf(file, "pc=%08X\n", pc);
      fprintf(file, "r3=%08X\n", r3);
      fprintf(file, "mem80001000=%08X\n", words[0]);
      fprintf(file, "mem80001004=%08X\n", words[1]);
      fprintf(file, "mem80001008=%08X\n", words[2]);
      fprintf(file, "mem8000100C=%08X\n", words[3]);
      if (extra) {
         fputs(extra, file);
      }
      fclose(file);
   }
   /* main() unmounts the card: the guest NAND may still be on it. */
}

/* Read the result words, log the halt and write sd:/vm_test.txt. */
static void
report(const wii_cpu *cpu, wii_memory *guest, bool mapped, bool loaded,
       wii_halt_reason reason, const char *extra)
{
   uint32_t words[4] = { 0, 0, 0, 0 };
   for (unsigned i = 0; i < 4; i++) {
      wii_mem_read(guest, 0x80001000u + i * 4u, 4, &words[i]);
   }
   WHBLogPrintf("vm_test: halt=%s pc=%08X", wii_halt_reason_name(reason), cpu->pc);
   WHBLogPrintf("vm_test: r3=%08X mem=%08X %08X %08X %08X",
                cpu->gpr[3], words[0], words[1], words[2], words[3]);
   if (extra) {
      WHBLogPrint(extra);
   }
   write_result(mapped, loaded, wii_halt_reason_name(reason), cpu->pc, cpu->gpr[3],
                words, extra);
}

#ifdef WII_HAVE_GXTOGX2
/* Guest pacing: each display refresh runs the guest until it completes one
 * frame, like a Wii game waiting for vsync, in chunks of VM_CHUNK_STEPS and
 * at most VM_SLICE_STEPS (a guest that draws nothing still makes progress).
 * VM_MAX_STEPS bounds the whole run. */
#define VM_CHUNK_STEPS 2000u
#define VM_SLICE_STEPS 2000000u
#define VM_MAX_STEPS 4000000000ull

/* Clear colour by VM state: blue while the guest runs, green once it exits
 * through sc, red if it stopped any other way, grey for the fallback
 * program. The guest's own frames are drawn over it. */
static void
vm_status_colour(bool loaded, bool running, wii_halt_reason reason, float rgb[3])
{
   if (!loaded) {
      rgb[0] = 0.15f, rgb[1] = 0.15f, rgb[2] = 0.15f;
   } else if (running) {
      rgb[0] = 0.0f, rgb[1] = 0.0f, rgb[2] = 0.2f;
   } else if (reason == WII_HALT_SC) {
      rgb[0] = 0.0f, rgb[1] = 0.15f, rgb[2] = 0.0f;
   } else {
      rgb[0] = 0.3f, rgb[1] = 0.0f, rgb[2] = 0.0f;
   }
}

/* Run the guest between frames and present its GX output until the user
 * leaves the app. */
static void
service_gpu(void *ctx)
{
   wii_gpu_service(ctx);
}

static void
run_with_graphics(vm_machine *machine, bool loaded)
{
   wii_cpu *cpu = &machine->cpu;
   wii_memory *guest = &machine->guest;
   const bool mapped = machine->memory.mapped;
   static uint8_t capture[256 * 1024];
   static gx_frame frames[2];
   static wii_gpu gpu;
   static gx2_renderer renderer;

   wii_gpu_init(&gpu, guest, &machine->irq, capture, sizeof(capture), frames);
   wii_ios_attach_broadway(&machine->ios, wii_gpu_mmio, &gpu);
   vm_machine_set_service(machine, service_gpu, &gpu);

   size_t gsh_size = 0;
   uint8_t *gsh = vm_read_file("/vol/content/pos_col_shader.gsh", &gsh_size);
   const bool have_renderer = gsh != NULL && gx2_renderer_init(&renderer, gsh);
   free(gsh);
   if (!have_renderer) {
      WHBLogPrint("vm_test: GX2 renderer unavailable; running without a picture");
   }

   wii_halt_reason reason = WII_HALT_NONE;
   uint64_t executed = 0;
   bool running = true;
   vm_perf perf;
   vm_perf_start(&perf, cpu);
   while (WHBProcIsRunning()) {
      if (running) {
         const uint32_t frames_before = gpu.frames_completed;
         uint32_t slice = 0;
         const OSTime slice_start = OSGetSystemTime();
         do {
            cpu->halt = WII_HALT_NONE;
            reason = wii_cpu_run(cpu, VM_CHUNK_STEPS);
            slice += VM_CHUNK_STEPS;
         } while (reason == WII_HALT_STEP_LIMIT && slice < VM_SLICE_STEPS &&
                  gpu.frames_completed == frames_before);
         perf.guest += OSGetSystemTime() - slice_start;
         perf.refreshes++;
         executed += slice;
         char rate[96];
         if (vm_perf_interval(&perf, cpu, gpu.frames_completed, rate, sizeof(rate))) {
            WHBLogPrintf("vm_test: %s", rate);
         }
         if (reason != WII_HALT_STEP_LIMIT || executed >= VM_MAX_STEPS) {
            running = false;
            const gx_trace *c = &gpu.counts;
            char extra[512];
            const int used =
               snprintf(extra, sizeof(extra),
                        "gx primitives=%u vertices=%u lists=%u draw_done=%u frames=%u "
                        "unknown=%u lost=%u\n",
                        c->primitives, c->vertices, c->lists, c->draw_done,
                        gpu.frames_completed, c->unknown, gpu.capture.lost_bytes);
            vm_perf_summary(&perf, cpu, gpu.frames_completed, extra + used,
                            sizeof(extra) - (size_t) used);
            report(cpu, guest, mapped, loaded, reason, extra);
         }
      }

      const gx_frame *frame = wii_gpu_take_frame(&gpu);
      if (frame && have_renderer) {
         gx2_renderer_upload(&renderer, frame);
      }

      float rgb[3];
      vm_status_colour(loaded, running, reason, rgb);
      WHBGfxBeginRender();
      WHBGfxBeginRenderTV();
      WHBGfxClearColor(rgb[0], rgb[1], rgb[2], 1.0f);
      if (have_renderer) {
         gx2_renderer_draw(&renderer, WHBGfxGetTVColourBuffer());
      }
      WHBGfxFinishRenderTV();
      WHBGfxBeginRenderDRC();
      WHBGfxClearColor(rgb[0], rgb[1], rgb[2], 1.0f);
      if (have_renderer) {
         gx2_renderer_draw(&renderer, WHBGfxGetDRCColourBuffer());
      }
      WHBGfxFinishRenderDRC();
      WHBGfxFinishRender();
   }

   if (have_renderer) {
      gx2_renderer_free(&renderer);
   }
}
#endif

int
main(int argc, char **argv)
{
   (void) argc;
   (void) argv;
   WHBProcInit();
#ifdef WII_HAVE_GXTOGX2
   WHBLogUdpInit();
   WHBGfxInit();
#else
   WHBLogConsoleInit();
#endif

   /* Static: the machine holds the NAND's file tables and must not move. */
   static vm_machine machine;
   char error[128] = { 0 };
   if (!vm_machine_init(&machine, "TEST", error, sizeof(error))) {
      WHBLogPrintf("vm_test: %s", error);
   } else {
      WHBLogPrintf("vm_test: memory %s", machine.memory.mapped ? "mapped" : "flat");

      uint32_t entry = 0x80003100u;
      bool loaded = false;
      if (WHBMountSdCard()) {
         attach_nand(&machine);
         loaded = load_test_dol(&machine, &entry);
      }
      if (!loaded) {
         fallback_program(&machine.guest);
         WHBLogPrint("vm_test: using fallback program");
      }

      vm_machine_start(&machine, entry);
#ifdef WII_HAVE_GXTOGX2
      run_with_graphics(&machine, loaded);
#else
      vm_perf perf;
      vm_perf_start(&perf, &machine.cpu);
      const wii_halt_reason reason = wii_cpu_run(&machine.cpu, 1000000);
      perf.guest = OSGetSystemTime() - perf.start;
      char extra[256];
      vm_perf_summary(&perf, &machine.cpu, 0, extra, sizeof(extra));
      report(&machine.cpu, &machine.guest, machine.memory.mapped, loaded, reason, extra);
#endif
      /* Close the NAND's files before the card goes away. */
      vm_machine_destroy(&machine);
      WHBUnmountSdCard();
   }

#ifdef WII_HAVE_GXTOGX2
   /* run_with_graphics() returns once the user leaves the app. */
   WHBGfxShutdown();
   WHBProcShutdown();
   WHBLogUdpDeinit();
#else
   while (WHBProcIsRunning()) {
      WHBLogConsoleDraw();
      OSSleepTicks(OSMillisecondsToTicks(50));
   }

   WHBLogConsoleFree();
   WHBProcShutdown();
#endif
   return 0;
}
