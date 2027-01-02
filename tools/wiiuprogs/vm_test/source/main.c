/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file main.c
 * @brief The Wii U VM host, "Tucuxi VM".
 *
 * Builds the guest machine with the shared VM library (lib/, vm/machine.h:
 * guest RAM mapped when possible, vIOS and its devices, the NAND, the CPU),
 * loads a DOL from the SD card (or a built-in fallback program), runs the
 * interpreter and prints the result.
 *
 * Built with gxToGx2 (WII_HAVE_GXTOGX2), it is the full Wii to
 * Wii U graphics path instead: the guest runs on its own thread, on core
 * 2 with the interpreter and core 1 with the recompiler (vm/runner.h), its GX
 * commands go through the wii_gpu device and are decoded on core 0, and each
 * completed guest frame is handed to this thread, which keeps ProcUI and GX2,
 * and drawn on the TV and the GamePad. The console is replaced by the
 * picture, so progress is logged over UDP and to sd:/vm_test.txt, and the
 * clear colour shows the VM state (see vm_status_colour()).
 *
 * The program is the one the launcher asked for (vm/launch.h: the
 * request it leaves in sd:/wiiu/vm/launch.txt, with the program's argv),
 * else sd:/wiiu/vm/test.dol. A launched program returns to the launcher
 * when it stops (ADR 0013).
 *
 * The user's settings are in sd:/wiiu/vm/config.ini (vm/config.h), written
 * with the defaults when it is missing.
 *
 * The guest NAND (/dev/fs and NAND file paths) is the file
 * sd:/wiiu/vm/nand.bin (ADR 0020), created on first run with a default SYSCONF
 * and setting.txt, or the older folder sd:/wiiu/vm/nand. The SD card stays mounted while the guest runs.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <coreinit/codegen.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <vpad/input.h>
#include <whb/log.h>
#include <whb/log_console.h>
#include <whb/proc.h>
#include <whb/sdcard.h>

#include "vm/audio.h"
#include "vm/build.h"
#include "vm/config.h"
#include "vm/launch.h"
#include "vm/machine.h"
#include "vm/perf.h"
#include "vm/session.h"
#include "vm/usb_files.h"
#include "vm/wpad.h"
#include "wii/cpu.h"
#include "wii/disc.h"
#include "wii/memory.h"
#include "wii/nand.h"

#ifdef WII_HAVE_GXTOGX2
#include <whb/gfx.h>
#include <whb/log_udp.h>

#include "vm/display.h"
#include "vm/profiler.h"
#include "vm/runner.h"
#endif

#ifdef VM_HAVE_CAFEGLSL
#include <malloc.h>

#include <cafeglsl/CafeGLSLCompiler.h>

#include "shader_bench.h"
#include "vm/shader_compiler.h"
#endif
#ifdef VM_TEST_OVERLAY
#include "debug_overlay.h"
#endif

/* The source this was built from (tools/dev-build.sh). */
#ifndef TUCUXI_COMMIT
#define TUCUXI_COMMIT "unknown"
#endif

/* The steps of starting and closing, with their times: each line is in
 * sd:/vm_start.log before the next step begins, so the log of a run that
 * hangs ends at the step it hangs in. Off while the guest runs, because
 * writing to the card stalls the picture. */
#define START_LOG_MAX_BYTES (32 * 1024)
static OSThread *s_start_log_thread; /* the main thread, or NULL for off */
static OSTime s_start_time;

static void
start_log_write(const char *message)
{
   if (OSGetCurrentThread() != s_start_log_thread) {
      return;
   }
   char path[256];
   snprintf(path, sizeof(path), "%s/vm_start" VM_BUILD_SUFFIX ".log", WHBGetSdCardMountPath());
   FILE *file = fopen(path, "a");
   if (file) {
      const uint32_t ms = (uint32_t)OSTicksToMilliseconds(OSGetSystemTime() - s_start_time);
      fprintf(file, "%7u ms  %s\n", ms, message);
      fclose(file);
   }
}

static void
start_log_on(void)
{
   s_start_log_thread = OSGetCurrentThread();
}

static void
start_log_off(void)
{
   s_start_log_thread = NULL;
}

/* Begin a run's part of the log; the card must be mounted. */
static void
start_log_begin(void)
{
   char path[256];
   snprintf(path, sizeof(path), "%s/vm_start" VM_BUILD_SUFFIX ".log", WHBGetSdCardMountPath());
   FILE *file = fopen(path, "a");
   if (file) {
      fseek(file, 0, SEEK_END);
      const long size = ftell(file);
      fclose(file);
      if (size > START_LOG_MAX_BYTES) {
         remove(path);
      }
   }
   WHBAddLogHandler(start_log_write);
   start_log_on();
   WHBLogPrint("vm_test: ---- started, version " VM_BUILD_VERSION ", commit " TUCUXI_COMMIT);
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
      wii_mem_write(memory, 0x80003100u + (uint32_t)i * 4, 4, code[i]);
   }
}

/* What the launcher asked for, if it did (vm_launch_take()). */
static wii_launch_request s_launch;
static bool s_launched;

/* Attach the guest NAND and the guest's SD card, both on the real SD card
 * (which must be mounted), and log the outcome. */
static void
attach_nand(vm_machine *machine)
{
   /* A program started from the menu sees what permissions.yaml allows. */
   static wii_sd_rules rules;
   char app[WII_SD_RULE_PATH];
   const bool ruled = s_launched && s_launch.arg_count > 0 &&
                      wii_sd_rules_app(s_launch.args[0], app, sizeof(app));
   if (ruled) {
      wii_config_warnings warnings;
      const vm_config_status status = vm_config_load_rules(&rules, app, &warnings);
      WHBLogPrintf("vm_test: permissions for %s: file=%s warnings=%u", app,
                   vm_config_status_name(status), warnings.count);
      for (unsigned i = 0; i < warnings.count && i < WII_CONFIG_WARNINGS_KEPT; i++) {
         WHBLogPrintf("vm_test: permissions line %u: %s", warnings.entry[i].line,
                      warnings.entry[i].text);
      }
   }
   if (vm_machine_attach_sd_card(machine, ruled ? &rules : NULL)) {
      WHBLogPrint("vm_test: SD card from sd:/wiiu/vm/sd");
   } else {
      WHBLogPrint("vm_test: no SD card (sd:/wiiu/vm/sd unusable)");
   }
   int32_t installed = WII_FS_OK;
   const OSTime start = OSGetSystemTime();
   const wii_nand_store store = vm_machine_attach_sd_nand(machine, &installed);
   if (store <= WII_NAND_STORE_DAMAGED) {
      WHBLogPrintf("vm_test: no NAND (sd:%s %s)", VM_SD_NAND_FILE,
                   store == WII_NAND_STORE_DAMAGED ? "is damaged" : "unusable");
      return;
   }
   if (installed != WII_FS_OK) {
      WHBLogPrintf("vm_test: SYSCONF install failed (%d)", (int)installed);
   }
   WHBLogPrintf("vm_test: NAND at sd:%s, opened in %u ms",
                store == WII_NAND_STORE_FOLDER ? VM_SD_NAND_DIR : VM_SD_NAND_FILE,
                (unsigned)OSTicksToMilliseconds(OSGetSystemTime() - start));
}

/* What the program changed on the Wii's SD card, and what it was not allowed
 * to: sd:/sd_changes.txt, one line for each path. */
static void
log_sd_change(void *ctx, wii_sd_change change, const char *path)
{
   if (ctx) {
      fprintf(ctx, "%-16s %s\n", wii_sd_change_name(change), path);
   }
}

/* The settings in use and the mistakes in their file, for the report. */
static char s_config_text[4096];
static wii_config s_config;

/* Add to s_config_text what the program's own settings file is and has wrong,
 * after reading it over the general settings. */
static void
load_title_config(const vm_machine *machine)
{
   char id[WII_CONFIG_TITLE_ID_MAX];
   if (!s_launched ||
       !(wii_disc_is_image_name(s_launch.program)
            ? wii_config_disc_title_id(machine->di.info.id, id, sizeof(id))
            : wii_config_title_id(s_launch.program, id, sizeof(id)))) {
      return;
   }
   wii_config_warnings warnings;
   const vm_config_status status = vm_config_load_title(&s_config, id, &warnings);
   size_t used = strlen(s_config_text);
   snprintf(s_config_text + used, sizeof(s_config_text) - used,
            "config title=%s file=%s warnings=%u\n", id, vm_config_status_name(status),
            warnings.count);
   for (unsigned i = 0; i < warnings.count && i < WII_CONFIG_WARNINGS_KEPT; i++) {
      used = strlen(s_config_text);
      snprintf(s_config_text + used, sizeof(s_config_text) - used,
               "config title warning line %u: %s\n", warnings.entry[i].line,
               warnings.entry[i].text);
   }
}

/* Read sd:/wiiu/vm/config.ini, or write it, then the program's own settings,
 * and apply them. After the program is loaded: a disc's go by its ID. */
static void
load_config(const vm_machine *machine)
{
   wii_config_warnings warnings;
   const vm_config_status status = vm_config_load(&s_config, &warnings);
   snprintf(s_config_text,
            sizeof(s_config_text),
            "config file=%s warnings=%u\n",
            vm_config_status_name(status),
            warnings.count);
   load_title_config(machine);
   vm_wpad_set_gamepad_map(&s_config.gamepad);
   const size_t used = strlen(s_config_text);
   wii_config_summary(&s_config, &warnings, s_config_text + used, sizeof(s_config_text) - used);
   WHBLogPrintf("vm_test: sd:%s", VM_CONFIG_FILE);
   WHBLogPrint(s_config_text);
}

/* Load the program the launcher asked for, with its argv. */
static bool
load_launched(vm_machine *machine, uint32_t *entry)
{
   char error[128] = {0};
   if (wii_disc_is_image_name(s_launch.program)) {
      const OSTime start = OSGetSystemTime();
      if (vm_usb_files_has(s_launch.program) && vm_usb_files_mount(NULL) != VM_USB_OK) {
         WHBLogPrint("vm_test: no USB drive that can be read");
      }
      if (vm_machine_load_disc(machine, s_launch.program, entry, error, sizeof(error)) !=
          VM_LOAD_OK) {
         WHBLogPrintf("vm_test: cannot start %s: %s", s_launch.program, error);
         return false;
      }
      WHBLogPrintf("vm_test: disc %s, title %08X-%08X, loaded in %u ms", machine->di.info.id,
                   (unsigned)(machine->ios.title_id >> 32), (unsigned)machine->ios.title_id,
                   (unsigned)OSTicksToMilliseconds(OSGetSystemTime() - start));
      return true;
   }
   if (vm_machine_load_dol(machine, s_launch.program, entry, error, sizeof(error)) !=
       VM_LOAD_OK) {
      WHBLogPrintf("vm_test: cannot load %s: %s", s_launch.program, error);
      return false;
   }
   if (vm_machine_set_title(machine, s_launch.program)) {
      /* A title from the NAND, as ES starts it: no command line. */
      WHBLogPrintf("vm_test: title %08X-%08X", (unsigned)(machine->ios.title_id >> 32),
                   (unsigned)machine->ios.title_id);
      return true;
   }
   const char *args[WII_LAUNCH_MAX_ARGS];
   for (unsigned i = 0; i < s_launch.arg_count; i++) {
      args[i] = s_launch.args[i];
   }
   const bool passed = vm_machine_set_argv(machine, args, s_launch.arg_count);
   WHBLogPrintf("vm_test: launched %s (%u arguments %s)", s_launch.program,
                s_launch.arg_count, passed ? "passed" : "not taken");
   return true;
}

/* Load sd:/wiiu/vm/test.dol if there is one. */
static bool
load_test_dol(vm_machine *machine, uint32_t *entry)
{
   char path[256];
   snprintf(path, sizeof(path), "%s/wiiu/vm/test" VM_BUILD_SUFFIX ".dol", WHBGetSdCardMountPath());
   char error[128] = {0};
   switch (vm_machine_load_dol(machine, path, entry, error, sizeof(error))) {
   case VM_LOAD_OK:
      WHBLogPrint("vm_test: loaded sd:/wiiu/vm/test" VM_BUILD_SUFFIX ".dol");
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
write_result(bool mapped,
             bool loaded,
             const char *halt,
             uint32_t pc,
             uint32_t r3,
             const uint32_t words[4],
             const char *extra)
{
   if (!WHBMountSdCard()) {
      return;
   }

   char path[256];
   vm_session_path("vm_test", path, sizeof(path));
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
      fputs(s_config_text, file);
      char remotes[640];
      vm_wpad_report(remotes, sizeof(remotes));
      fputs(remotes, file);
      if (extra) {
         fputs(extra, file);
      }
      fclose(file);
   }
   /* main() unmounts the card: the guest NAND may still be on it. */
}

/* Append what reading the disc cost the guest's thread. */
static void
append_disc(const vm_machine *machine, char *extra, size_t size)
{
   const wii_disc_partition *disc = &machine->di.partition;
   const size_t used = strlen(extra);
   if (machine->di.open) {
      snprintf(extra + used, size - used, "disc id=%s loads=%u kb=%u read_ms=%u decrypt_ms=%u\n",
               machine->di.info.id, (unsigned)disc->loads, (unsigned)(disc->loaded >> 10),
               (unsigned)(disc->read_us / 1000u), (unsigned)(disc->decrypt_us / 1000u));
   }
}

/* Append the recompiler's counters (where instructions ran, and the
 * operations that most often ran outside native code) when it was used. */
static void
append_recomp(const vm_machine *machine, char *extra, size_t size)
{
   const size_t used = strlen(extra);

   if (machine->recompiler && used < size) {
      (void)vm_recomp_summary(&machine->recomp, 12, extra + used, size - used);
   }
}

/* Why the guest stopped, for the session's record. */
static const char *s_halt = "none";

/* Read the result words, log the halt and write sd:/vm_test.txt. */
static void
report(const wii_cpu *cpu,
       wii_memory *guest,
       bool mapped,
       bool loaded,
       wii_halt_reason reason,
       const char *extra)
{
   s_halt = wii_halt_reason_name(reason);
   uint32_t words[4] = {0, 0, 0, 0};
   for (unsigned i = 0; i < 4; i++) {
      wii_mem_read(guest, 0x80001000u + i * 4u, 4, &words[i]);
   }
   WHBLogPrintf("vm_test: halt=%s pc=%08X", wii_halt_reason_name(reason), cpu->pc);
   WHBLogPrintf("vm_test: r3=%08X mem=%08X %08X %08X %08X",
                cpu->gpr[3],
                words[0],
                words[1],
                words[2],
                words[3]);
   if (extra) {
      WHBLogPrint(extra);
   }
   write_result(mapped, loaded, wii_halt_reason_name(reason), cpu->pc, cpu->gpr[3], words, extra);
}

#ifdef WII_HAVE_GXTOGX2
/* No instruction budget: the guest runs until it exits or HOME stops it;
 * vm/display.h paces each frame. */
#define VM_MAX_STEPS UINT64_MAX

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

/* The guest runs on its own core; this thread keeps ProcUI and GX2
 * (vm/runner.h). */
#define VM_GUEST_CORE 2u

/* GX commands are decoded on their own core (ADR 0016); 0 keeps them on the
 * guest's, as before. */
#define VM_GX_THREAD 1
#define VM_GX_CORE 0u

/* What the guest's core is doing, sampled from core 2 (vm/profiler.h). */
static vm_profiler s_profiler;

typedef struct graphics_run {
   vm_machine *machine;
   vm_display *display;
   vm_runner *runner;
   bool loaded;
} graphics_run;

/* Guest thread: two-second throughput reports. */
static void
log_interval(void *ctx, const char *text)
{
   (void)ctx;
   WHBLogPrintf("vm_test: %s", text);
}

/* Guest thread, once the guest stops: sd:/vm_profile.txt. */
static void
report_profile(const vm_machine *machine)
{
   static char text[96u * 1024u];
   if (!s_profiler.started) {
      return;
   }
   vm_profiler_stop(&s_profiler);
   size_t used = wii_profile_report(&s_profiler.profile, 24, text, sizeof(text));
   used += vm_recomp_hot_blocks(&machine->recomp, 24, text + used, sizeof(text) - used);
   char path[320];
   vm_session_path("vm_profile", path, sizeof(path));
   FILE *file = fopen(path, "w");
   if (file) {
      fwrite(text, 1, used, file);
      fclose(file);
   }
}

/* Guest thread, once the guest stops: the result file and the log. */
static void
report_run(void *ctx, wii_halt_reason reason, vm_perf *perf)
{
   graphics_run *run = ctx;
   static char extra[3072];
   report_profile(run->machine);
   vm_display_stop_gx_worker(run->display);
   const int used = vm_display_summary(run->display, extra, sizeof(extra));
   vm_perf_summary(perf,
                   &run->machine->cpu,
                   run->display->pictures,
                   extra + used,
                   sizeof(extra) - (size_t)used);
   const size_t speed_used = strlen(extra);
   vm_perf_speed(perf, extra + speed_used, sizeof(extra) - speed_used);
   /* Where the guest thread's time outside the interpreter went, and what
    * drawing takes from it on the same core. */
   const size_t perf_used = strlen(extra);
   uint32_t audio_starts;
   uint32_t audio_dropped;
   uint32_t audio_jumps;
   vm_audio_stats(&audio_starts, &audio_dropped, &audio_jumps);
   snprintf(extra + perf_used,
            sizeof(extra) - perf_used,
            "threads frame_ms=%llu publish_wait_ms=%llu publish_copy_us=%llu "
            "callback_ms=%llu published=%u pace_sleep_ms=%llu "
            "textures_ms=%llu draw_ms=%llu redraws_skipped=%u\n"
            "idle skips=%llu ticks=%llu\n"
            "audio starts=%u dropped=%u jumps=%u\n",
            (unsigned long long)OSTicksToMilliseconds(run->runner->frame_time),
            (unsigned long long)OSTicksToMilliseconds(run->display->publish_wait),
            (unsigned long long)OSTicksToMicroseconds(run->display->publish_copy),
            (unsigned long long)OSTicksToMilliseconds(run->runner->callback_time),
            run->display->published,
            (unsigned long long)OSTicksToMilliseconds(run->runner->pace_sleep),
            (unsigned long long)OSTicksToMilliseconds(run->display->publish_textures),
            (unsigned long long)OSTicksToMilliseconds(run->display->draw_time),
            (unsigned)run->display->redraws_skipped,
            (unsigned long long)run->machine->cpu.idle_skips,
            (unsigned long long)run->machine->cpu.idle_ticks,
            (unsigned)audio_starts,
            (unsigned)audio_dropped,
            (unsigned)audio_jumps);
   append_disc(run->machine, extra, sizeof(extra));
   append_recomp(run->machine, extra, sizeof(extra));
   report(&run->machine->cpu,
          &run->machine->guest,
          run->machine->memory.mapped,
          run->loaded,
          reason,
          extra);
}

#ifdef VM_HAVE_CAFEGLSL
/* The shader compile benchmark (issue #3): preset shaders compiled on the
 * compile thread (core 1 below the main thread, or core 2 with the
 * recompiler) while the guest runs, with the results written to
 * sd:/vm_shaders.txt once all are back. */
typedef struct shader_bench_stats {
   uint32_t count[SHADER_BENCH_SIZES];
   uint64_t total_us[SHADER_BENCH_SIZES];
   uint32_t max_us[SHADER_BENCH_SIZES];
   uint32_t probe_us[SHADER_BENCH_PROBES];
   bool probe_ok[SHADER_BENCH_PROBES];
   unsigned queued;
   bool reported;
   int main_priority;
   int compile_priority;
   size_t malloc_before; /* mallinfo().uordblks: bytes malloc has handed out */
   size_t malloc_after;
   OSTime start;
   OSTime done; /* when the last shader came back */
   char failure[VM_SHADER_LOG_SIZE + 64];
   /* Main thread timing, to see whether compiles delay presenting. */
   OSTime last_present;
   uint32_t max_gap_us;
   uint32_t max_gap_at_ms;     /* since the compiler started */
   uint32_t late_during;       /* refresh gaps over 25 ms while compiling */
   uint32_t max_gap_during_us; /* longest refresh gap while compiling */
   uint32_t late_after;        /* ... and afterwards */
   uint32_t refreshes_during;
   uint32_t refreshes_after;
   uint32_t max_pump_us;
   bool tev_set; /* vm_display_set_shaders() was called */
   bool tev_ok;  /* ... and succeeded */
} shader_bench_stats;

static shader_bench_stats s_bench;
static vm_shader_compiler s_compiler;

/* Main thread: one compile came back. */
static void
bench_result(void *ctx, const gx_shader_entry *entry, uint32_t compile_us)
{
   shader_bench_stats *bench = ctx;
   int probe;
   unsigned stages;
   if (!shader_bench_kind(&entry->id, &probe, &stages)) {
      return;
   }
   const bool ok = entry->status == GX_SHADER_READY;
   if (!ok && bench->failure[0] == '\0') {
      snprintf(bench->failure,
               sizeof(bench->failure),
               "probe=%d stages=%u log=%s",
               probe,
               stages,
               s_compiler.log);
   }
   if (probe >= 0) {
      bench->probe_us[probe] = compile_us;
      bench->probe_ok[probe] = ok;
      WHBLogPrintf("vm_test: shader probe %d %s %u us", probe, ok ? "ok" : "failed", compile_us);
      return;
   }
   for (unsigned n = 0; n < SHADER_BENCH_SIZES; n++) {
      if (shader_bench_stages(n) == stages && ok) {
         bench->count[n]++;
         bench->total_us[n] += compile_us;
         if (compile_us > bench->max_us[n]) {
            bench->max_us[n] = compile_us;
         }
      }
   }
   WHBLogPrintf("vm_test: shader stages=%u %s %u us", stages, ok ? "ok" : "failed", compile_us);
}

static void
bench_start(gx_shader_cache *cache, unsigned guest_core)
{
   static gx_shader_entry entries[256];
   static uint32_t queue[64];
   memset(&s_bench, 0, sizeof(s_bench));
   s_bench.malloc_before = mallinfo().uordblks;
   s_bench.start = OSGetSystemTime();
   s_bench.last_present = s_bench.start;
   gx_shader_cache_init(cache, entries, 256, queue, 64);
   s_bench.queued = shader_bench_queue(cache);
   /* Lower priority (a larger number) than the main thread, on the main
    * core (ADR 0007), unless the guest took it for the recompiler (ADR
    * 0009): the guest never sleeps, so on core 1 it would starve the compile
    * thread, which then only starts CafeGLSL at exit and hangs it. Core 2
    * is free in that layout. */
   const unsigned compile_core = guest_core == 1u ? 2u : 1u;
   int priority = OSGetThreadPriority(OSGetCurrentThread()) + 8;
   if (priority > 31) {
      priority = 31;
   }
   s_bench.main_priority = OSGetThreadPriority(OSGetCurrentThread());
   s_bench.compile_priority = priority;
   /* The shader store, next to the guest NAND (sd:/wiiu/vm exists by now). */
   static char store_path[256];
   snprintf(store_path, sizeof(store_path), "%s/wiiu/vm/shader_store" VM_BUILD_SUFFIX ".bin", WHBGetSdCardMountPath());
   if (!vm_shader_compiler_start(&s_compiler,
                                 cache,
                                 shader_bench_source,
                                 bench_result,
                                 &s_bench,
                                 compile_core,
                                 priority,
                                 store_path)) {
      WHBLogPrint("vm_test: could not start the shader compile thread");
   }
}

/* Main thread, after each refresh: the gap since the previous one. */
static void
bench_present(void)
{
   const OSTime now = OSGetSystemTime();
   const uint32_t gap_us = (uint32_t)OSTicksToMicroseconds(now - s_bench.last_present);
   s_bench.last_present = now;
   if (gap_us > s_bench.max_gap_us) {
      s_bench.max_gap_us = gap_us;
      s_bench.max_gap_at_ms = (uint32_t)OSTicksToMilliseconds(now - s_bench.start);
   }
   const bool late = gap_us > 25000u;
   if (s_bench.reported) {
      s_bench.refreshes_after++;
      s_bench.late_after += late;
   } else {
      s_bench.refreshes_during++;
      s_bench.late_during += late;
      if (gap_us > s_bench.max_gap_during_us) {
         s_bench.max_gap_during_us = gap_us;
      }
   }
}

/* Main thread, at exit: how presenting fared during and after the compiles. */
static void
bench_append_presenting(void)
{
   char path[256];
   vm_session_path("vm_shaders", path, sizeof(path));
   FILE *file = fopen(path, "a");
   if (!file) {
      return;
   }
   fprintf(file,
           "present refreshes_during=%u late_during=%u max_gap_during_us=%u "
           "refreshes_after=%u late_after=%u max_gap_us=%u max_gap_at_ms=%u "
           "max_pump_us=%u\n",
           s_bench.refreshes_during,
           s_bench.late_during,
           s_bench.max_gap_during_us,
           s_bench.refreshes_after,
           s_bench.late_after,
           s_bench.max_gap_us,
           s_bench.max_gap_at_ms,
           s_bench.max_pump_us);
   fclose(file);
}

/* Main thread, at exit: how frames were drawn (TEV shaders or the fallback)
 * and how their textures fared. */
static void
bench_append_drawing(vm_display *display)
{
   char path[256];
   vm_session_path("vm_shaders", path, sizeof(path));
   FILE *file = fopen(path, s_bench.reported ? "a" : "w");
   if (!file) {
      return;
   }
   const gx2_renderer *r = &display->renderer;
   unsigned vertex_ok = 0;
   for (unsigned n = 0; n < 9u; n++) {
      vertex_ok += s_compiler.vertex[n] != NULL;
   }
   fprintf(file,
           "draw tev=%s vertex_shaders=%u/9 copy_shader=%u vertex_ms=%u tev_draws=%u fallback_draws=%u "
           "missing_textures=%u texture_failures=%u textures_ms=%llu "
           "set_shaders_us=%u max_upload_us=%u texture_hits=%u uploads=%u reuses=%u "
           "mips=%u evictions=%u efb_copies=%u efb_failed=%u efb_wait_ms=%u "
           "textures_compared=%u\n",
           s_bench.tev_ok ? "on" : "off",
           vertex_ok,
           s_compiler.copy != NULL,
           s_compiler.vertex_us / 1000u,
           r->tev_draws,
           r->fallback_draws,
           r->missing_textures,
           display->texture_failures,
           (unsigned long long)OSTicksToMilliseconds(display->publish_textures),
           display->set_shaders_us,
           display->max_upload_us,
           display->texture_hits,
           r->texture_uploads,
           r->texture_reuses,
           r->mip_levels,
           r->texture_evictions,
           r->efb_copies,
           r->efb_copies_failed,
           display->copy_wait_ms,
           display->texture_cache.compared);
   fprintf(file,
           "phases first_tev_refresh=%u tv_us=%u@%u drc_us=%u@%u gpu_us=%u@%u "
           "finish_us=%u@%u\n",
           display->first_tev_refresh,
           display->phase_max_us[0],
           display->phase_max_at[0],
           display->phase_max_us[1],
           display->phase_max_at[1],
           display->phase_max_us[2],
           display->phase_max_at[2],
           display->phase_max_us[3],
           display->phase_max_at[3]);
   fclose(file);
}

/* Main thread, at exit: sd:/vm_shaders.txt, from the numbers noted when the
 * last shader came back. */
static void
bench_report(void)
{
   const uint64_t wall_ms = OSTicksToMilliseconds(s_bench.done - s_bench.start);
   char path[256];
   vm_session_path("vm_shaders", path, sizeof(path));
   FILE *file = fopen(path, "w");
   if (!file) {
      WHBLogPrint("vm_test: cannot write vm_shaders.txt");
      return;
   }
   fprintf(file, "compiler=%s\n", GetGLSLCompilerVersion());
   fprintf(file, "init_ms=%u\n", s_compiler.init_us / 1000u);
   fprintf(file,
           "probe_glsl330=%s us=%u\n",
           s_bench.probe_ok[0] ? "ok" : "failed",
           s_bench.probe_us[0]);
   fprintf(file,
           "probe_glsl450=%s us=%u\n",
           s_bench.probe_ok[1] ? "ok" : "failed",
           s_bench.probe_us[1]);
   for (unsigned n = 0; n < SHADER_BENCH_SIZES; n++) {
      const uint32_t avg =
          s_bench.count[n] ? (uint32_t)(s_bench.total_us[n] / s_bench.count[n]) : 0;
      fprintf(file,
              "stages%u compiled=%u avg_us=%u max_us=%u\n",
              shader_bench_stages(n),
              s_bench.count[n],
              avg,
              s_bench.max_us[n]);
   }
   /* malloc's own count: MEM2 heap free space does not move, since wut's
    * allocator reserves its memory up front. */
   fprintf(file,
           "queued=%u compiled=%u failed=%u wall_ms=%llu malloc_used_kb=%d\n",
           s_bench.queued,
           s_compiler.compiled,
           s_compiler.failed,
           (unsigned long long)wall_ms,
           (int)(((int64_t)s_bench.malloc_after - (int64_t)s_bench.malloc_before) / 1024));
   fprintf(file, "priority main=%d compile=%d\n", s_bench.main_priority, s_bench.compile_priority);
   static const char *const store_states[5] = {"none", "new", "loaded", "repaired", "replaced"};
   char store_line[256];
   snprintf(store_line,
            sizeof(store_line),
            "store status=%s file_kb=%u load_ms=%u loaded=%u ready=%u compiled=%u "
            "appended=%u append_failed=%u append_ms=%u\n",
            store_states[s_compiler.store_status % 5u],
            s_compiler.store_kb,
            s_compiler.load_us / 1000u,
            s_compiler.loaded_count,
            s_compiler.loaded_ready,
            s_compiler.compiled,
            s_compiler.appended,
            s_compiler.append_failed,
            s_compiler.append_us / 1000u);
   fputs(store_line, file);
   /* One line per run, so consecutive runs can be compared. */
   char log_path[256];
   snprintf(log_path, sizeof(log_path), "%s/vm_store_log" VM_BUILD_SUFFIX ".txt", WHBGetSdCardMountPath());
   FILE *log = fopen(log_path, "a");
   if (log) {
      fputs(store_line, log);
      fclose(log);
   }
   if (s_bench.failure[0]) {
      fprintf(file, "first_failure %s\n", s_bench.failure);
   }
   fclose(file);
}
#endif

/* Run the guest on its own core, at most one frame per refresh, and present
 * its GX output here until the user leaves the app. */
static void
run_with_graphics(vm_machine *machine, bool loaded)
{
   /* Static: large, and the machine's tick and the guest thread point into
    * them. */
   static vm_display display;
   static vm_runner runner;
   static graphics_run run;
   /* Asked to leave while the card was being read (HOME during the black
    * screen)? Go now: closing while the shader compiler starts can hang. */
   for (unsigned i = 0; i < 3; i++) {
      if (!WHBProcIsRunning()) {
         WHBLogPrint("vm_test: exit: asked to leave before the guest started");
         return;
      }
      OSSleepTicks(OSMillisecondsToTicks(16));
   }
   if (!vm_display_init(&display, machine, "/vol/content/pos_col_shader.gsh")) {
      WHBLogPrint("vm_test: GX2 renderer unavailable; running without a picture");
   }
   /* 0, when no card was there to read settings from, is the default. */
   gx_frame_builder_set_draw_limit(&display.gpu.builder, s_config.draw_limit);
   if (s_config.frame_dump) {
      const bool ready = vm_display_enable_dump(&display);
      vm_wpad_watch_command(ready);
      WHBLogPrintf("vm_test: frame dump with ZL + ZR + -: %s", ready ? "ready" : "unavailable");
   }
   WHBLogPrint("vm_test: display ready");
   run.machine = machine;
   run.display = &display;
   run.runner = &runner;
   run.loaded = loaded;
   if (VM_GX_THREAD && !vm_display_start_gx_worker(&display, VM_GX_CORE)) {
      WHBLogPrint("vm_test: no GX thread; decoding on the guest's core");
   }
   /* Codegen is only usable from OSGetCodegenCore(). Keep the guest there
    * when the recompiler is enabled; otherwise it runs on its own core. */
   unsigned guest_core = VM_GUEST_CORE;
   if (machine->recompiler) {
      guest_core = OSGetCodegenCore();
   }
   WHBLogPrintf("vm_test: guest core %u%s", guest_core, machine->recompiler ? " (codegen)" : "");
   const vm_profiler_counters counters = {
       .drawing = &display.drawing,
       .pictures = &display.pictures,
       .vertices = &display.gpu.counts.vertices,
       .gpu_us = &display.gpu_us,
       .drawn = &display.drawn,
   };
   if (!vm_runner_start(
           &runner, machine, &display, guest_core, VM_MAX_STEPS, log_interval, report_run, &run)) {
      WHBLogPrintf("vm_test: could not start the guest thread on core %u", guest_core);
   } else if (machine->recompiler && guest_core != VM_GUEST_CORE &&
              !vm_profiler_start(&s_profiler,
                                 &machine->cpu,
                                 &counters,
                                 VM_GUEST_CORE,
                                 OSGetThreadPriority(OSGetCurrentThread()))) {
      WHBLogPrint("vm_test: could not start the profiler");
   }

#ifdef VM_HAVE_CAFEGLSL
   static gx_shader_cache shaders;
#ifdef VM_TEST_OVERLAY
   debug_overlay_request(&s_compiler, &s_config.overlay);
#endif
   bench_start(&shaders, guest_core);
#endif

   /* The GamePad's TV button is the Wii Remote's HOME (vm/wpad.h), so the
    * system's TV remote menu stays off until this app leaves. HOME keeps
    * opening the Wii U HOME Menu. */
   VPADSetTVMenuInvalid(VPAD_CHAN_0, TRUE);

   bool returning = false;
   unsigned refreshes = 0;
   WHBLogPrint("vm_test: guest started; waiting for the first refresh");
   while (WHBProcIsRunning()) {
      if (++refreshes == 2) {
         WHBLogPrint("vm_test: running");
         start_log_off();
      }
      /* A launched program that stops goes back to the launcher; ProcUI
       * then asks this app to exit, and the card is synced on the way out. */
      if (s_launched && s_launch.return_to[0] != '\0' && !returning &&
          !vm_runner_running(&runner)) {
         returning = true;
         char error[128];
         if (vm_launch_bundle(s_launch.return_to, error, sizeof(error))) {
            WHBLogPrintf("vm_test: guest stopped; returning to %s", s_launch.return_to);
         } else {
            WHBLogPrintf("vm_test: cannot return: %s", error);
         }
      }
      /* Read the GamePad every refresh: its buttons, motion and touchscreen
       * drive the guest's Wii Remote in slot 0, and Aroma plugins (the
       * screenshot button combo, for one) see the buttons only through the
       * app's own VPADRead calls. A refresh with no new sample keeps the
       * last state. */
      VPADStatus vpad;
      VPADReadError vpad_error;
      if (VPADRead(VPAD_CHAN_0, &vpad, 1, &vpad_error) > 0 &&
          vpad_error == VPAD_READ_SUCCESS) {
         vm_rect picture;
         vm_wpad_set_gamepad(&vpad, vm_display_gamepad_picture(&display, &picture) ? &picture
                                                                                  : NULL);
      } else if (vpad_error == VPAD_READ_INVALID_CONTROLLER) {
         vm_wpad_set_gamepad(NULL, NULL);
      }
      /* Felt, since the screens keep their picture: short when it begins, long
       * when it is done. */
      static uint8_t rumble[15];
      memset(rumble, 0xFF, sizeof(rumble));
      if (vm_wpad_take_command() && vm_display_dump_frame(&display)) {
         VPADControlMotor(VPAD_CHAN_0, rumble, 12);
      }
      static uint32_t dumps;
      if (display.dump.finished != dumps) {
         dumps = display.dump.finished;
         VPADControlMotor(VPAD_CHAN_0, rumble, 60);
      }
      float rgb[3];
      vm_status_colour(loaded, vm_runner_running(&runner), vm_runner_reason(&runner), rgb);
#ifdef VM_TEST_OVERLAY
      debug_overlay_update();
#endif
      vm_display_present(&display, rgb);
#ifdef VM_HAVE_CAFEGLSL
      bench_present();
      /* After the frame's work: finished shaders in, queued requests out. */
      const OSTime pump_start = OSGetSystemTime();
      vm_shader_compiler_pump(&s_compiler);
      if (!s_bench.tev_set && s_compiler.initialized) {
         /* The vertex shaders are compiled: draw with TEV shaders. */
         s_bench.tev_set = true;
         s_bench.tev_ok = vm_display_set_shaders(&display, &shaders, s_compiler.vertex,
                                               s_compiler.copy);
         WHBLogPrintf("vm_test: TEV shaders %s", s_bench.tev_ok ? "on" : "unavailable");
#ifdef VM_TEST_OVERLAY
         debug_overlay_start(&s_compiler, &display, &s_profiler);
#endif
      }
      const uint32_t pump_us = (uint32_t)OSTicksToMicroseconds(OSGetSystemTime() - pump_start);
      if (pump_us > s_bench.max_pump_us) {
         s_bench.max_pump_us = pump_us;
      }
      /* Done when the store is loaded and nothing is left to compile (a run
       * with a full store compiles nothing). */
      if (!s_bench.reported && s_compiler.initialized && vm_shader_compiler_idle(&s_compiler)) {
         /* Note the numbers now; the file is written at exit, since SD
          * writes on this thread stall presenting (500 ms measured). */
         s_bench.reported = true;
         s_bench.done = OSGetSystemTime();
         s_bench.malloc_after = mallinfo().uordblks;
         WHBLogPrintf(
             "vm_test: shaders compiled=%u failed=%u", s_compiler.compiled, s_compiler.failed);
      }
#endif
   }

   start_log_on();
   WHBLogPrintf("vm_test: exit: asked to leave after %u refreshes%s", refreshes,
                returning ? ", returning to the launcher" : "");
   VPADSetTVMenuInvalid(VPAD_CHAN_0, FALSE);
   /* Leaving early stops the guest at its next frame boundary; it still
    * reports, with halt=step-limit. */
   WHBLogPrint("vm_test: exit: stopping the guest thread");
   vm_runner_join(&runner);
   vm_profiler_stop(&s_profiler);
   WHBLogPrint("vm_test: exit: guest thread joined");
#ifdef VM_HAVE_CAFEGLSL
   WHBLogPrintf("vm_test: exit: stopping the shader compiler (initialized=%d)",
                (int)s_compiler.initialized);
   vm_shader_compiler_stop(&s_compiler);
   WHBLogPrint("vm_test: exit: shader compiler stopped");
   if (s_bench.reported) {
      bench_report();
      bench_append_presenting();
   }
   bench_append_drawing(&display);
   WHBLogPrint("vm_test: exit: shader reports written");
#endif
   /* The display first: it waits for the GPU, which may still use shaders. */
   vm_display_free(&display);
#ifdef VM_TEST_OVERLAY
   debug_overlay_free();
#endif
   WHBLogPrint("vm_test: exit: display freed");
#ifdef VM_HAVE_CAFEGLSL
   vm_shader_compiler_free_all(&shaders);
   vm_shader_compiler_free_vertex(&s_compiler);
#endif
}
#endif

int
main(int argc, char **argv)
{
   (void)argc;
   (void)argv;
   s_start_time = OSGetSystemTime();
   WHBProcInit();
#ifdef WII_HAVE_GXTOGX2
   WHBLogUdpInit();
   WHBGfxInit();
#else
   WHBLogConsoleInit();
#endif

   /* Static: the machine holds the NAND's file tables and must not move. */
   static vm_machine machine;
   char error[128] = {0};
   if (!vm_machine_init(&machine, "TEST", error, sizeof(error))) {
      WHBLogPrintf("vm_test: %s", error);
   } else {
      WHBLogPrintf("vm_test: memory %s", machine.memory.mapped ? "mapped" : "flat");

      uint32_t entry = 0x80003100u;
      bool loaded = false;
      if (WHBMountSdCard()) {
         start_log_begin();
         s_launched = vm_launch_take(&s_launch);
         attach_nand(&machine);
         loaded = s_launched ? load_launched(&machine, &entry) : load_test_dol(&machine, &entry);
         load_config(&machine);
         vm_session_begin(s_launched ? s_launch.program : loaded ? "wiiu/vm/test" VM_BUILD_SUFFIX ".dol" : "",
                          machine.image_size, machine.image_crc32, TUCUXI_COMMIT);
         WHBLogPrint("vm_test: session folder made");
      }
      if (!loaded) {
         fallback_program(&machine.guest);
         WHBLogPrint("vm_test: using fallback program");
      }

      vm_machine_start(&machine, entry);
#ifdef TUCUXI_RECOMPILER
      if (vm_machine_enable_recompiler(&machine, 16u * 1024u * 1024u)) {
         WHBLogPrint("vm_test: recompiler enabled");
      } else {
         WHBLogPrint("vm_test: recompiler unavailable; using interpreter");
      }
#endif
#ifdef WII_HAVE_GXTOGX2
      run_with_graphics(&machine, loaded);
#else
      vm_perf perf;
      vm_perf_start(&perf, &machine.cpu);
      const wii_halt_reason reason = vm_machine_run(&machine, 1000000);
      perf.guest = OSGetSystemTime() - perf.start;
      static char extra[3072];
      vm_perf_summary(&perf, &machine.cpu, 0, extra, sizeof(extra));
      append_recomp(&machine, extra, sizeof(extra));
      report(&machine.cpu, &machine.guest, machine.memory.mapped, loaded, reason, extra);
#endif
      /* Close the NAND's files before the card goes away. */
      wii_sd_sync_stats sync;
      char changes_path[256];
      vm_session_path("sd_changes", changes_path, sizeof(changes_path));
      FILE *changes = fopen(changes_path, "w");
      wii_sd_set_change_fn(machine.sd, log_sd_change, changes);
      vm_machine_destroy(&machine, &sync);
      if (changes) {
         fprintf(changes, "written=%u dirs=%u removed=%u rejected=%u kept=%u failures=%u\n",
                 sync.files_written, sync.dirs_created, sync.removed, sync.rejected, sync.kept,
                 sync.failures);
         fclose(changes);
      }
      WHBLogPrintf("vm_test: exit: machine destroyed, SD card written=%u rejected=%u failures=%u",
                   sync.files_written, sync.rejected, sync.failures);
      vm_session_end(s_halt, &sync);
      WHBLogPrint("vm_test: exit: session ended");
      start_log_off();
      vm_usb_files_unmount();
      WHBUnmountSdCard();
      WHBLogPrint("vm_test: exit: SD card unmounted");
   }

#ifdef WII_HAVE_GXTOGX2
   /* run_with_graphics() returns once the user leaves the app. */
   WHBGfxShutdown();
   WHBLogPrint("vm_test: exit: graphics shut down");
   WHBProcShutdown();
   WHBLogPrint("vm_test: exit: ProcUI shut down");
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
