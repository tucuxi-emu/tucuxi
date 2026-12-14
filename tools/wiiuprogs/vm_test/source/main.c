/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file main.c
 * @brief Wii U host for the Phase 2 VM.
 *
 * Maps guest MEM1/MEM2 through OSAllocVirtAddr + OSMapMemory when possible,
 * falls back to flat heap buffers, loads a DOL from the SD card (or a built-in
 * fallback program), runs the interpreter and prints the result.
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
#include <malloc.h>
#include <sys/stat.h>

#include <coreinit/memorymap.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <whb/log.h>
#include <whb/log_console.h>
#include <whb/proc.h>
#include <whb/sdcard.h>

#include "wii/boot.h"
#include "wii/cpu.h"
#include "wii/dol.h"
#include "wii/ios.h"
#include "wii/memory.h"
#include "wii/nand.h"
#include "wpad_wiiu.h"

#ifdef WII_HAVE_GXTOGX2
#include <whb/gfx.h>
#include <whb/log_udp.h>

#include "gx/gx2_renderer.h"
#include "wii/gpu.h"
#endif

#define VM_MEM1_VA 0xA0000000u
#define VM_MEM2_VA 0xA2000000u

typedef struct vm_memory
{
   uint8_t *mem1;
   uint8_t *mem2;
   void *backing1;
   void *backing2;
   bool mapped;
} vm_memory;

static bool
map_region(uint32_t virtual_address, size_t size, uint8_t **out, void **backing_out)
{
   uint32_t address = OSAllocVirtAddr(virtual_address, (uint32_t) size, OS_PAGE_SIZE);
   if (address != virtual_address) {
      if (address) {
         OSFreeVirtAddr(address, (uint32_t) size);
      }
      return false;
   }

   void *backing = memalign(OS_PAGE_SIZE, size);
   if (!backing) {
      OSFreeVirtAddr(address, (uint32_t) size);
      return false;
   }
   memset(backing, 0, size);

   for (size_t offset = 0; offset < size; offset += OS_PAGE_SIZE) {
      uint32_t physical = OSEffectiveToPhysical((uint32_t) ((uint8_t *) backing + offset));
      if (!OSMapMemory(address + (uint32_t) offset, physical, OS_PAGE_SIZE,
                       OS_MAP_MEMORY_READ_WRITE)) {
         for (size_t undo = 0; undo < offset; undo += OS_PAGE_SIZE) {
            OSUnmapMemory(address + (uint32_t) undo, OS_PAGE_SIZE);
         }
         OSFreeVirtAddr(address, (uint32_t) size);
         free(backing);
         return false;
      }
   }

   *out = (uint8_t *) (uintptr_t) address;
   *backing_out = backing;
   return true;
}

static void
unmap_region(uint32_t virtual_address, size_t size, void *backing)
{
   for (size_t offset = 0; offset < size; offset += OS_PAGE_SIZE) {
      OSUnmapMemory(virtual_address + (uint32_t) offset, OS_PAGE_SIZE);
   }
   OSFreeVirtAddr(virtual_address, (uint32_t) size);
   free(backing);
}

static bool
vm_memory_init(vm_memory *memory)
{
   memset(memory, 0, sizeof(*memory));

   if (map_region(VM_MEM1_VA, WII_MEM1_SIZE, &memory->mem1, &memory->backing1)) {
      if (map_region(VM_MEM2_VA, WII_MEM2_SIZE, &memory->mem2, &memory->backing2)) {
         memory->mapped = true;
         return true;
      }
      unmap_region(VM_MEM1_VA, WII_MEM1_SIZE, memory->backing1);
      memory->mem1 = NULL;
      memory->backing1 = NULL;
   }

   /* Fallback: flat buffers. The interpreter never dereferences guest
    * addresses directly, so this is functionally identical, just slower. */
   free(memory->backing1);
   memory->backing1 = NULL;
   memory->backing2 = NULL;
   memory->mem1 = memalign(OS_PAGE_SIZE, WII_MEM1_SIZE);
   memory->mem2 = memalign(OS_PAGE_SIZE, WII_MEM2_SIZE);
   if (!memory->mem1 || !memory->mem2) {
      free(memory->mem1);
      free(memory->mem2);
      memory->mem1 = NULL;
      memory->mem2 = NULL;
      return false;
   }
   memset(memory->mem1, 0, WII_MEM1_SIZE);
   memset(memory->mem2, 0, WII_MEM2_SIZE);
   memory->mapped = false;
   return true;
}

static void
vm_memory_destroy(vm_memory *memory)
{
   if (memory->mapped) {
      unmap_region(VM_MEM1_VA, WII_MEM1_SIZE, memory->backing1);
      unmap_region(VM_MEM2_VA, WII_MEM2_SIZE, memory->backing2);
   } else {
      free(memory->mem1);
      free(memory->mem2);
   }
   memset(memory, 0, sizeof(*memory));
}

static uint8_t *
read_file(const char *path, size_t *size)
{
   FILE *file = fopen(path, "rb");
   if (!file) {
      return NULL;
   }
   if (fseek(file, 0, SEEK_END) != 0) {
      fclose(file);
      return NULL;
   }
   const long length = ftell(file);
   if (length <= 0) {
      fclose(file);
      return NULL;
   }
   rewind(file);

   uint8_t *data = malloc((size_t) length);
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
   *size = (size_t) length;
   return data;
}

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

/* Put the guest NAND at sd:/wiiu/vm/nand, creating it and the default
 * system files on first use. The SD card must be mounted. */
static bool
attach_nand(wii_ios *ios, wii_nand *nand)
{
   static const char *const dirs[] = { "/wiiu", "/wiiu/vm", "/wiiu/vm/nand" };
   char path[WII_NAND_ROOT_MAX];

   for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
      snprintf(path, sizeof(path), "%s%s", WHBGetSdCardMountPath(), dirs[i]);
      /* Existing directories fail with EEXIST, which is fine. */
      mkdir(path, 0777);
   }
   if (!wii_nand_init(nand, path)) {
      WHBLogPrint("vm_test: no NAND (sd:/wiiu/vm/nand unusable)");
      return false;
   }
   const int32_t installed = wii_nand_install_defaults(nand, NULL);
   if (installed != WII_FS_OK) {
      WHBLogPrintf("vm_test: SYSCONF install failed (%d)", (int) installed);
   }
   wii_ios_attach_nand(ios, nand);
   WHBLogPrint("vm_test: NAND at sd:/wiiu/vm/nand");
   return true;
}

typedef struct ios_tick_ctx
{
   wii_ios *ios;
   wii_cpu *cpu;
   wii_wpad *wpad;
   unsigned poll_counter;
#ifdef WII_HAVE_GXTOGX2
   wii_gpu *gpu;
#endif
} ios_tick_ctx;

static void
ios_tick(void *ctx)
{
   ios_tick_ctx *state = ctx;
   if (state->wpad != NULL && (state->poll_counter++ & 0xFFu) == 0) {
      wpad_wiiu_poll(state->wpad);
   }
#ifdef WII_HAVE_GXTOGX2
   if (state->gpu != NULL) {
      wii_gpu_service(state->gpu);
   }
#endif
   wii_ios_set_irq_active(state->ios, (state->cpu->msr & WII_MSR_RI) == 0);
   wii_ios_tick(state->ios);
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

/* Interpreter throughput. Guest time is spent inside wii_cpu_run (the
 * interpreter plus the device ticks it calls); wall time also includes
 * presenting frames and waiting for vsync. */
typedef struct vm_perf
{
   OSTime start;            /* wall clock when the guest started */
   OSTime guest;            /* time spent inside wii_cpu_run */
   uint64_t first_instruction;
   uint32_t refreshes;      /* display refreshes while the guest ran */
   OSTime log_at;           /* next periodic UDP report */
   uint64_t log_instructions;
   OSTime log_guest;
   uint32_t log_frames;
   OSTime log_wall;
} vm_perf;

static void
vm_perf_start(vm_perf *perf, const wii_cpu *cpu)
{
   memset(perf, 0, sizeof(*perf));
   perf->start = OSGetSystemTime();
   perf->first_instruction = cpu->instructions;
   perf->log_at = perf->start + OSSecondsToTicks(2);
   perf->log_wall = perf->start;
   perf->log_instructions = cpu->instructions;
}

/* Millions of instructions per second over `ticks`. */
static uint32_t
vm_perf_mips_x100(uint64_t instructions, OSTime ticks)
{
   const uint64_t us = (uint64_t) OSTicksToMicroseconds(ticks);
   return us ? (uint32_t) (instructions * 100u / us) : 0;
}

/* One line summarizing the whole run, for the result file and the log:
 * interpreter MIPS (instructions over time inside the interpreter), guest
 * frames per second over wall time, and how busy the interpreter kept the
 * core. Values are fixed point with two decimals. */
static void
vm_perf_summary(const vm_perf *perf, const wii_cpu *cpu, uint32_t frames, char *out,
                size_t size)
{
   const OSTime wall = OSGetSystemTime() - perf->start;
   const uint64_t instructions = cpu->instructions - perf->first_instruction;
   const uint64_t wall_us = (uint64_t) OSTicksToMicroseconds(wall);
   const uint64_t guest_us = (uint64_t) OSTicksToMicroseconds(perf->guest);
   const uint32_t mips = vm_perf_mips_x100(instructions, perf->guest);
   const uint32_t fps = wall_us ? (uint32_t) ((uint64_t) frames * 100000000u / wall_us) : 0;
   const uint32_t busy = wall_us ? (uint32_t) (guest_us * 10000u / wall_us) : 0;
   const uint32_t per_frame = frames ? (uint32_t) (instructions / frames) : 0;
   snprintf(out, size,
            "perf instructions=%llu guest_ms=%llu wall_ms=%llu mips=%u.%02u "
            "guest_fps=%u.%02u instructions_per_frame=%u interpreter_busy=%u.%02u%% "
            "refreshes=%u\n",
            (unsigned long long) instructions, (unsigned long long) (guest_us / 1000u),
            (unsigned long long) (wall_us / 1000u), mips / 100u, mips % 100u, fps / 100u,
            fps % 100u, per_frame, busy / 100u, busy % 100u, perf->refreshes);
}

#ifdef WII_HAVE_GXTOGX2
/* Every two seconds, log the MIPS and frame rate of the last interval. */
static void
vm_perf_tick(vm_perf *perf, const wii_cpu *cpu, uint32_t frames)
{
   const OSTime now = OSGetSystemTime();
   if (now < perf->log_at) {
      return;
   }
   const uint32_t mips = vm_perf_mips_x100(cpu->instructions - perf->log_instructions,
                                           perf->guest - perf->log_guest);
   const uint64_t wall_us = (uint64_t) OSTicksToMicroseconds(now - perf->log_wall);
   const uint32_t fps =
      wall_us ? (uint32_t) ((uint64_t) (frames - perf->log_frames) * 100000000u / wall_us) : 0;
   WHBLogPrintf("vm_test: mips=%u.%02u guest_fps=%u.%02u frames=%u", mips / 100u,
                mips % 100u, fps / 100u, fps % 100u, frames);
   perf->log_at = now + OSSecondsToTicks(2);
   perf->log_instructions = cpu->instructions;
   perf->log_guest = perf->guest;
   perf->log_frames = frames;
   perf->log_wall = now;
}
#endif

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
run_with_graphics(wii_cpu *cpu, wii_memory *guest, wii_irq *irq, wii_ios *ios,
                  ios_tick_ctx *tick_ctx, bool mapped, bool loaded)
{
   static uint8_t capture[256 * 1024];
   static gx_frame frames[2];
   static wii_gpu gpu;
   static gx2_renderer renderer;

   wii_gpu_init(&gpu, guest, irq, capture, sizeof(capture), frames);
   wii_ios_attach_broadway(ios, wii_gpu_mmio, &gpu);
   tick_ctx->gpu = &gpu;

   size_t gsh_size = 0;
   uint8_t *gsh = read_file("/vol/content/pos_col_shader.gsh", &gsh_size);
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
         vm_perf_tick(&perf, cpu, gpu.frames_completed);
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

   vm_memory memory;
   if (!vm_memory_init(&memory)) {
      WHBLogPrint("vm_test: out of memory");
   } else {
      wii_memory guest;
      if (!wii_memory_init(&guest, memory.mem1, WII_MEM1_SIZE,
                           memory.mem2, WII_MEM2_SIZE)) {
         WHBLogPrint("vm_test: guest memory init failed");
      } else {
         WHBLogPrintf("vm_test: memory %s", memory.mapped ? "mapped" : "flat");
         guest.permissive_mmio = true;
         wii_ios ios;
         wii_irq irq;
         wii_dsp dsp;
         wii_bt bt;
         wii_irq_init(&irq);
         wii_dsp_init(&dsp);
         wii_bt_init(&bt);
         wii_ios_init(&ios, &guest);
         wii_ios_attach_irq(&ios, &irq);
         wii_ios_attach_dsp(&ios, &dsp);
         wii_ios_attach_bt(&ios, &bt);
         wii_wpad wpad;
         wii_wpad_init(&wpad);
         wii_ios_attach_wpad(&ios, &wpad);
         wpad_wiiu_init(&wpad);
         wii_init_boot_info(&guest, "TEST");

         uint32_t entry = 0x80003100u;
         bool loaded = false;
         /* Static: the NAND holds its open-file and attribute tables. */
         static wii_nand nand;
         bool have_nand = false;

         if (WHBMountSdCard()) {
            have_nand = attach_nand(&ios, &nand);
            char path[256];
            snprintf(path, sizeof(path), "%s/wiiu/vm/test.dol",
                     WHBGetSdCardMountPath());
            size_t size = 0;
            uint8_t *data = read_file(path, &size);
            if (data) {
               wii_image_info info;
               char error[128] = { 0 };
               if (wii_load_dol(&guest, data, size, &info, error, sizeof(error))) {
                  entry = info.entry;
                  loaded = true;
                  WHBLogPrint("vm_test: loaded sd:/wiiu/vm/test.dol");
               } else {
                  WHBLogPrintf("vm_test: DOL load failed: %s", error);
               }
               free(data);
            }
         }

         if (!loaded) {
            fallback_program(&guest);
            WHBLogPrint("vm_test: using fallback program");
         }

         wii_cpu cpu;
         wii_cpu_init(&cpu, &guest, entry);
         wii_cpu_set_guest_mode(&cpu, true);
         wii_cpu_set_sc_halt(&cpu, true);
         wii_cpu_attach_irq(&cpu, &irq);
         ios_tick_ctx tick_ctx = { 0 };
         tick_ctx.ios = &ios;
         tick_ctx.cpu = &cpu;
         tick_ctx.wpad = &wpad;
         wii_cpu_set_tick(&cpu, ios_tick, &tick_ctx);
#ifdef WII_HAVE_GXTOGX2
         run_with_graphics(&cpu, &guest, &irq, &ios, &tick_ctx, memory.mapped, loaded);
#else
         vm_perf perf;
         vm_perf_start(&perf, &cpu);
         const wii_halt_reason reason = wii_cpu_run(&cpu, 1000000);
         perf.guest = OSGetSystemTime() - perf.start;
         char extra[256];
         vm_perf_summary(&perf, &cpu, 0, extra, sizeof(extra));
         report(&cpu, &guest, memory.mapped, loaded, reason, extra);
#endif
         wpad_wiiu_shutdown();
         if (have_nand) {
            wii_nand_close_all(&nand);
         }
         WHBUnmountSdCard();
      }
   }

   vm_memory_destroy(&memory);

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
