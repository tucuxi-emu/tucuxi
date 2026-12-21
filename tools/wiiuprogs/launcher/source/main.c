/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file main.c
 * @brief Tucuxi launcher: pick a Wii program on the SD card and run it.
 *
 * Lists the homebrew apps on the guest's SD card (sd:/wiiu/vm/sd/apps, which
 * the guest sees as sd:/apps), named from their meta.xml as the Homebrew
 * Channel does, followed by the `.dol` files in sd:/wiiu/vm, and runs the one
 * chosen with the GamePad. Apps start with argv[0] = sd:/apps/<folder>/boot.dol
 * and their meta.xml arguments. Each run builds a fresh vm_machine (guest RAM, vIOS,
 * NAND and CPU from tucuxi_vm) on its own thread, draws the guest's GX output
 * with GX2 (tucuxi_vm_gx) and reports the halt on the menu when it returns.
 *
 * The menu draws with OSScreen, which it owns directly. OSScreen and GX2
 * cannot both own the scanout, so the menu's buffers are released before
 * WHBGfxInit() and set up again after the guest stops. HOME leaves the app at
 * any time: the guest is asked to stop at its next frame boundary.
 *
 * When CafeGLSL is available the launcher also starts the TEV compile thread
 * and shares its shader store with vm_test; see
 * docs/decisions/0008-launcher.md for the scope and the pieces left for later.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <coreinit/filesystem_fsa.h>
#include <coreinit/memfrmheap.h>
#include <coreinit/memheap.h>
#include <coreinit/screen.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <proc_ui/procui.h>
#include <vpad/input.h>
#include <whb/proc.h>
#include <whb/sdcard.h>

#include "vm/machine.h"
#include "vm/perf.h"
#include "vm/wpad.h"
#include "wii/cpu.h"
#include "wii/homebrew.h"

#ifdef WII_HAVE_GXTOGX2
#include <whb/gfx.h>

#include "vm/display.h"
#include "vm/runner.h"
#endif

#ifdef VM_HAVE_CAFEGLSL
#include "vm/shader_compiler.h"
#endif

/** Folder under the SD mount path that is searched for programs. */
#define LAUNCHER_DIR "/wiiu/vm"
/** Most programs one folder can list. */
#define LAUNCHER_MAX_PROGRAMS 64u
/** Longest program name, from FSDirectoryEntry.name. */
#define LAUNCHER_NAME_SIZE 256u
/** Longest host path. */
#define LAUNCHER_PATH_SIZE 512u
/** Programs shown at once in the menu. */
#define LAUNCHER_LIST_ROWS 12u
/** Instruction budget of a test program's graphics run (vm/display.h paces
 * the frames); apps from sd:/apps run until they exit, as in vm_test. */
#define LAUNCHER_MAX_STEPS 4000000000ull
/** Core the guest thread runs on (ADR 0007). */
#define LAUNCHER_GUEST_CORE 2u
/** Frame-heap tag for the menu's screen buffers. */
#define LAUNCHER_SCREEN_TAG 0x4C41554Eu /* 'LAUN' */

/** Boot/status log on the SD card; written from the main thread only. */
static FILE *s_log;

/** OSScreen memory: two buffers per screen, owned between runs. */
static void *s_tv_buffer;
static void *s_drc_buffer;
/** Buffer sizes OSScreen asked for at the last screen_setup(). */
static uint32_t s_tv_size;
static uint32_t s_drc_size;
/** true once the two buffers were allocated from the base frame heap. */
static bool s_screen_allocated;
/** false until the menu draws its first frame after screen_setup(). */
static bool s_frame_logged;
/** true between a successful OSScreenInit() and OSScreenShutdown(). */
static bool s_screen_up;
/** true once the screen buffers are set and the screens are enabled. */
static bool s_screen_configured;
/** false while ProcUI has taken the foreground (HOME Menu, or exiting):
 * OSScreen's display registers are not ours to touch then. */
static bool s_screen_foreground = true;

/** One menu entry: a homebrew app or a loose DOL in sd:/wiiu/vm. */
typedef struct launcher_entry
{
   /** Shown in the list. */
   char label[LAUNCHER_NAME_SIZE];
   /** Index into s_apps, or -1 for a DOL in LAUNCHER_DIR. */
   int app;
   /** DOL file name in LAUNCHER_DIR when `app` is -1. */
   char file[LAUNCHER_NAME_SIZE];
} launcher_entry;

/** Apps on the guest's SD card, sorted by name. */
static wii_homebrew_app s_apps[LAUNCHER_MAX_PROGRAMS];
static uint32_t s_app_count;
/** Apps first, then the DOLs in LAUNCHER_DIR sorted by name. */
static launcher_entry s_programs[2u * LAUNCHER_MAX_PROGRAMS];
static uint32_t s_program_count;
/** DOL file names found in LAUNCHER_DIR, before they join s_programs. */
static char s_files[LAUNCHER_MAX_PROGRAMS][LAUNCHER_NAME_SIZE];
/** What the last scan or action reported, shown under the title. */
static char s_status[LAUNCHER_NAME_SIZE];
/** Outcome of the last run, shown at the bottom of the menu. */
static char s_last[LAUNCHER_NAME_SIZE];

static int
compare_names(const void *a, const void *b)
{
   return strcasecmp((const char *) a, (const char *) b);
}

static void screen_teardown(void);

static void
log_open(void)
{
   char path[LAUNCHER_PATH_SIZE];
   snprintf(path, sizeof(path), "%s/launcher.log", WHBGetSdCardMountPath());
   s_log = fopen(path, "w");
}

static void
log_line(const char *format, ...)
{
   if (!s_log) {
      return;
   }
   va_list args;
   va_start(args, format);
   vfprintf(s_log, format, args);
   va_end(args);
   fputc('\n', s_log);
   fflush(s_log);
}

/* Take both screen buffers from the MEM1 base frame heap and point OSScreen
 * at them. Mirrors WHBLogConsoleInit(): 4-byte alignment, MEM1 (MEM2
 * buffers are not presented). */
static bool
screen_alloc_buffers(void)
{
   MEMHeapHandle heap = MEMGetBaseHeapHandle(MEM_BASE_HEAP_MEM1);
   if (!MEMRecordStateForFrmHeap(heap, LAUNCHER_SCREEN_TAG)) {
      return false;
   }
   s_screen_allocated = true;
   s_tv_buffer = MEMAllocFromFrmHeapEx(heap, s_tv_size, 4);
   s_drc_buffer = MEMAllocFromFrmHeapEx(heap, s_drc_size, 4);
   if (!s_tv_buffer || !s_drc_buffer) {
      return false;
   }
   OSScreenSetBufferEx(SCREEN_TV, s_tv_buffer);
   OSScreenSetBufferEx(SCREEN_DRC, s_drc_buffer);
   return true;
}

/* Give the buffers back to the MEM1 frame heap they came from. */
static void
screen_free_buffers(void)
{
   if (!s_screen_allocated) {
      return;
   }
   s_screen_allocated = false;
   MEMFreeByStateToFrmHeap(MEMGetBaseHeapHandle(MEM_BASE_HEAP_MEM1), LAUNCHER_SCREEN_TAG);
   s_tv_buffer = NULL;
   s_drc_buffer = NULL;
}

/* ProcUI: the system takes MEM1 back while the HOME Menu is up, so the
 * menu's buffers must go before it and come back after, as WHBLogConsole
 * does. While a guest runs (no OSScreen) these do nothing. */
static uint32_t
screen_released(void *context)
{
   (void) context;
   s_screen_foreground = false;
   if (s_screen_up) {
      screen_free_buffers();
   }
   return 0;
}

static uint32_t
screen_acquired(void *context)
{
   (void) context;
   s_screen_foreground = true;
   if (s_screen_up && !s_screen_allocated) {
      s_frame_logged = false;
      if (!screen_alloc_buffers()) {
         screen_free_buffers();
      }
   }
   return 0;
}

/* Set OSScreen up for the menu. OSScreen cannot share the scanout with GX2,
 * so this is called at boot and again after each run, never while GX2 is
 * up. */
static bool
screen_setup(void)
{
   log_line("screen: setup enter");
   /* WHBGfxShutdown() leaves WHBGfx's ProcUI callbacks registered (and each
    * WHBGfxInit() adds another pair). HOME would then call GX2 after
    * GX2Shutdown() and, coming back, allocate GX2 buffers over the menu's,
    * so the console crashed on HOME after any run. Drop them and register
    * the menu's own. (WHBProc only registers a callback when started from
    * the Homebrew Launcher, which does not run .wuhb files.) */
   ProcUIClearCallbacks();
   ProcUIRegisterCallback(PROCUI_CALLBACK_ACQUIRE, screen_acquired, NULL, 100);
   ProcUIRegisterCallback(PROCUI_CALLBACK_RELEASE, screen_released, NULL, 100);

   OSScreenInit();
   s_screen_up = true;
   s_tv_size = OSScreenGetBufferSizeEx(SCREEN_TV);
   s_drc_size = OSScreenGetBufferSizeEx(SCREEN_DRC);
   log_line("screen: init tv_size=%u drc_size=%u", s_tv_size, s_drc_size);
   if (s_tv_size == 0u || s_drc_size == 0u) {
      screen_teardown();
      return false;
   }

   s_frame_logged = false;
   const bool allocated = screen_alloc_buffers();
   log_line("screen: tv=%p drc=%p", s_tv_buffer, s_drc_buffer);
   if (!allocated) {
      screen_teardown();
      return false;
   }

   OSScreenEnableEx(SCREEN_TV, TRUE);
   OSScreenEnableEx(SCREEN_DRC, TRUE);
   s_screen_configured = true;
   log_line("screen: configured");
   return true;
}

/* Release the menu's screen buffers before GX2 takes over. */
static void
screen_teardown(void)
{
   if (!s_screen_up) {
      return;
   }
   log_line("screen: teardown foreground=%d", s_screen_foreground ? 1 : 0);
   s_screen_up = false;
   /* On exit ProcUI has already released the foreground (and the buffers);
    * writing the display registers then crashed the console on HOME. */
   if (s_screen_foreground) {
      if (s_screen_configured) {
         OSScreenEnableEx(SCREEN_TV, FALSE);
         OSScreenEnableEx(SCREEN_DRC, FALSE);
      }
      OSScreenShutdown();
   }
   s_screen_configured = false;
   screen_free_buffers();
}

/* List the apps on the guest's card, then the DOL files in sd:/wiiu/vm. */
static void
scan_programs(void)
{
   s_program_count = 0;
   s_status[0] = '\0';

   char card[LAUNCHER_PATH_SIZE];
   snprintf(card, sizeof(card), "%s%s", WHBGetSdCardMountPath(), VM_SD_CARD_DIR);
   s_app_count = wii_homebrew_scan(card, s_apps, LAUNCHER_MAX_PROGRAMS);
   for (uint32_t i = 0; i < s_app_count; i++) {
      launcher_entry *entry = &s_programs[s_program_count++];
      entry->app = (int) i;
      entry->file[0] = '\0';
      if (s_apps[i].meta.version[0] != '\0') {
         snprintf(entry->label, sizeof(entry->label), "%.60s  %.16s", s_apps[i].meta.name,
                  s_apps[i].meta.version);
      } else {
         snprintf(entry->label, sizeof(entry->label), "%.60s", s_apps[i].meta.name);
      }
   }
   uint32_t file_count = 0;

   FSAClientHandle client = FSAAddClient(NULL);
   if (client < 0) {
      snprintf(s_status, sizeof(s_status), "FSA client failed (%d)", (int) client);
      log_line("scan: FSA client failed (%d)", (int) client);
      return;
   }

   char dir[LAUNCHER_PATH_SIZE];
   snprintf(dir, sizeof(dir), "%s%s", WHBGetSdCardMountPath(), LAUNCHER_DIR);

   FSADirectoryHandle handle = 0;
   FSError error = FSAOpenDir(client, dir, &handle);
   if (error != FS_ERROR_OK) {
      const char *text = FSAGetStatusStr(error);
      snprintf(s_status, sizeof(s_status), "Cannot open sd:%s: %s", LAUNCHER_DIR,
               text ? text : "error");
      log_line("scan: cannot open sd:%s: %s", LAUNCHER_DIR, text ? text : "error");
      FSADelClient(client);
      return;
   }

   bool truncated = false;
   FSADirectoryEntry entry;
   while (FSAReadDir(client, handle, &entry) == FS_ERROR_OK) {
      if (((uint32_t) entry.info.flags & (uint32_t) FS_STAT_DIRECTORY) != 0) {
         continue;
      }
      const size_t length = strlen(entry.name);
      if (length <= 4u || length >= LAUNCHER_NAME_SIZE) {
         continue;
      }
      if (strcasecmp(entry.name + length - 4u, ".dol") != 0) {
         continue;
      }
      if (file_count == LAUNCHER_MAX_PROGRAMS) {
         truncated = true;
         break;
      }
      strcpy(s_files[file_count], entry.name);
      file_count++;
   }

   FSACloseDir(client, handle);
   FSADelClient(client);

   qsort(s_files, file_count, sizeof(s_files[0]), compare_names);
   for (uint32_t i = 0; i < file_count; i++) {
      launcher_entry *entry = &s_programs[s_program_count++];
      entry->app = -1;
      strcpy(entry->file, s_files[i]);
      snprintf(entry->label, sizeof(entry->label), "[test] %.200s", s_files[i]);
   }
   snprintf(s_status, sizeof(s_status), "%u apps in sd:/apps, %u programs in sd:%s%s",
            s_app_count, file_count, LAUNCHER_DIR, truncated ? " (more not listed)" : "");
   log_line("scan: apps=%u files=%u status=%s", s_app_count, file_count, s_status);
}

/* Append one line to sd:/launcher.txt; the SD card is mounted while the menu
 * runs. */
static void
append_result(const char *line)
{
   char path[LAUNCHER_PATH_SIZE];
   snprintf(path, sizeof(path), "%s/launcher.txt", WHBGetSdCardMountPath());
   FILE *file = fopen(path, "a");
   if (!file) {
      return;
   }
   fprintf(file, "%s\n", line);
   fclose(file);
}

#ifdef WII_HAVE_GXTOGX2
#ifdef VM_HAVE_CAFEGLSL
/* GLSL for a shader ID, written on the compile thread. */
static bool
tev_source(void *ctx, const gx_shader_id *id, char *source, size_t size)
{
   (void) ctx;
   size_t length = 0;
   return gx_tev_pixel_glsl(id, source, size, &length);
}
#endif

/* Run the guest on its own core and present its frames here until it stops or
 * the user leaves the app. */
static void
run_with_graphics(vm_machine *machine, const char *name, uint64_t max_steps)
{
   /* Static: large, and the machine's tick and the guest thread point into
    * them. */
   static vm_display display;
   static vm_runner runner;

   WHBGfxInit();
   const bool have_display =
      vm_display_init(&display, machine, "/vol/content/pos_col_shader.gsh");
   const bool started =
      vm_runner_start(&runner, machine, &display, LAUNCHER_GUEST_CORE, max_steps, NULL,
                      NULL, NULL);
   if (!started) {
      snprintf(s_last, sizeof(s_last), "%.80s: could not start the guest thread", name);
      if (have_display) {
         vm_display_free(&display);
      }
      WHBGfxShutdown();
      return;
   }

#ifdef VM_HAVE_CAFEGLSL
   /* Compile TEV shaders on core 1, below this thread, and reuse the store
    * vm_test writes, so the same programs load their shaders from the SD
    * card instead of compiling them again. */
   static gx_shader_cache cache;
   static gx_shader_entry entries[256];
   static uint32_t queue[64];
   static vm_shader_compiler compiler;
   static char store_path[LAUNCHER_PATH_SIZE];
   gx_shader_cache_init(&cache, entries, 256u, queue, 64u);
   snprintf(store_path, sizeof(store_path), "%s/wiiu/vm/shader_store.bin",
            WHBGetSdCardMountPath());
   int priority = OSGetThreadPriority(OSGetCurrentThread()) + 8;
   if (priority > 31) {
      priority = 31;
   }
   const bool compiling =
      vm_shader_compiler_start(&compiler, &cache, tev_source, NULL, NULL, 1, priority,
                               store_path);
   bool drawing_tev = false;
#endif

   /* A visible blue while the guest runs: programs that draw nothing (CPU
    * benchmarks) must not look like a dead app. */
   const float rgb[3] = { 0.0f, 0.10f, 0.40f };
   while (WHBProcIsRunning() && vm_runner_running(&runner)) {
      /* The GamePad drives the guest's Wii Remote in slot 0, as in vm_test.
       * Without it apps (LibreShop) reached their menu and then ignored
       * every button, which looked like a freeze. */
      VPADStatus vpad;
      VPADReadError vpad_error = VPAD_READ_SUCCESS;
      if (VPADRead(VPAD_CHAN_0, &vpad, 1, &vpad_error) > 0 &&
          vpad_error == VPAD_READ_SUCCESS) {
         vm_wpad_set_gamepad(true, vpad.hold);
      } else if (vpad_error == VPAD_READ_INVALID_CONTROLLER) {
         vm_wpad_set_gamepad(false, 0);
      }
      vm_display_present(&display, rgb);
#ifdef VM_HAVE_CAFEGLSL
      if (compiling) {
         vm_shader_compiler_pump(&compiler);
         if (!drawing_tev && compiler.initialized) {
            /* The vertex shaders are compiled: draw with TEV shaders. */
            drawing_tev = vm_display_set_shaders(&display, &cache, compiler.vertex);
         }
      }
#endif
   }
   /* Leaving early stops the guest at its next frame boundary; it reports as
    * step-limit. */
   vm_runner_join(&runner);
   vm_wpad_set_gamepad(false, 0); /* no buttons held into the next run */
   log_line("run: guest joined");

#ifdef VM_HAVE_CAFEGLSL
   if (compiling) {
      vm_shader_compiler_stop(&compiler);
      log_line("run: shader compiler stopped");
   }
#endif

   const wii_halt_reason reason = (wii_halt_reason) vm_runner_reason(&runner);
   const uint32_t frames = display.gpu.frames_completed;
#ifdef VM_HAVE_CAFEGLSL
   const char *tev = drawing_tev ? "on" : "off";
#else
   const char *tev = "off";
#endif
   snprintf(s_last, sizeof(s_last), "%.80s: halt=%s pc=%08X r3=%08X frames=%u tev=%s", name,
            wii_halt_reason_name(reason), machine->cpu.pc, machine->cpu.gpr[3], frames, tev);
   append_result(s_last);
   log_line("run: result written (%s)", s_last);

   /* Finish the last frame's GX2 commands before tearing the renderer down;
    * leaving the loop mid-frame can leave the GPU busy for GX2Shutdown. */
   vm_display_present(&display, rgb);
   log_line("run: final present done");
   if (have_display) {
      vm_display_free(&display);
      log_line("run: display freed");
   }
#ifdef VM_HAVE_CAFEGLSL
   if (compiling) {
      vm_shader_compiler_free_all(&cache);
      vm_shader_compiler_free_vertex(&compiler);
      log_line("run: shader cache freed");
   }
#endif
   WHBGfxShutdown();
   log_line("run: gfx shutdown done");
}
#else
/* Console-only fallback: run the interpreter with a step budget. */
static void
run_without_graphics(vm_machine *machine, const char *name)
{
   vm_perf perf;
   vm_perf_start(&perf, &machine->cpu);
   const wii_halt_reason reason = wii_cpu_run(&machine->cpu, 1000000);
   perf.guest = OSGetSystemTime() - perf.start;
   snprintf(s_last, sizeof(s_last), "%s: halt=%s pc=%08X r3=%08X", name,
            wii_halt_reason_name(reason), machine->cpu.pc, machine->cpu.gpr[3]);
   append_result(s_last);
}
#endif

/* Build a machine for one menu entry, run it and report. */
static void
run_program(const launcher_entry *program)
{
   char path[LAUNCHER_PATH_SIZE];
   const wii_homebrew_app *app = program->app >= 0 ? &s_apps[program->app] : NULL;
   const char *name = app ? app->meta.name : program->file;
   if (app) {
      snprintf(path, sizeof(path), "%s%s/apps/%s/%s", WHBGetSdCardMountPath(),
               VM_SD_CARD_DIR, app->folder, app->program);
   } else {
      snprintf(path, sizeof(path), "%s%s/%s", WHBGetSdCardMountPath(), LAUNCHER_DIR,
               program->file);
   }
   log_line("run: %s (%s)", name, path);

   /* Static: the machine holds the NAND's file tables and must not move. */
   static vm_machine machine;
   char error[128] = { 0 };
   if (!vm_machine_init(&machine, "LAUN", error, sizeof(error))) {
      snprintf(s_last, sizeof(s_last), "%.80s: %.160s", name, error);
      log_line("run: machine init failed: %s", error);
      append_result(s_last);
      return;
   }

   /* The NAND may be shared between programs; it lives on the SD card. */
   vm_machine_attach_sd_nand(&machine, NULL);
   /* So is the guest's own SD card, sd:/wiiu/vm/sd. */
   vm_machine_attach_sd_card(&machine);

   uint32_t entry = 0;
   const vm_load_result load =
      vm_machine_load_dol(&machine, path, &entry, error, sizeof(error));
   if (load != VM_LOAD_OK) {
      snprintf(s_last, sizeof(s_last), "%.80s: %.160s", name,
               load == VM_LOAD_MISSING ? "no such file" : error);
      log_line("run: load failed: %s", s_last);
      append_result(s_last);
      vm_machine_destroy(&machine);
      return;
   }

   if (app) {
      /* As the Homebrew Channel starts it: its own path, then meta.xml's
       * arguments. */
      char guest_path[LAUNCHER_PATH_SIZE];
      const char *args[1u + WII_HOMEBREW_MAX_ARGS];
      const unsigned count = wii_homebrew_argv(app, guest_path, sizeof(guest_path), args);
      const bool passed = vm_machine_set_argv(&machine, args, count);
      log_line("run: argv[0]=%s count=%u %s", guest_path, count,
               passed ? "passed" : "not taken");
   }

   vm_machine_start(&machine, entry);

#ifdef WII_HAVE_GXTOGX2
   run_with_graphics(&machine, name, app ? UINT64_MAX : LAUNCHER_MAX_STEPS);
   log_line("run: graphics returned");
#else
   run_without_graphics(&machine, name);
#endif

   vm_machine_destroy(&machine);
   log_line("run: machine destroyed");
}

/* Draw the menu on one screen and show it. */
static void
draw_screen(OSScreenID screen, uint32_t selected)
{
   const bool log_frame = !s_frame_logged && screen == SCREEN_TV;
   if (log_frame) {
      log_line("menu: drawing first frame");
   }
   OSScreenClearBufferEx(screen, 0x101010FF);
   OSScreenPutFontEx(screen, 0, 0, "Tucuxi launcher");
   OSScreenPutFontEx(screen, 0, 1, s_status);

   if (s_program_count == 0u) {
      OSScreenPutFontEx(screen, 2, 4, "Nothing to run yet.");
      OSScreenPutFontEx(screen, 2, 5, "Copy apps to sd:/wiiu/vm/sd/apps/<name>/boot.dol");
      OSScreenPutFontEx(screen, 2, 6, "or programs to sd:/wiiu/vm, then press B.");
   } else {
      uint32_t first = 0;
      if (selected >= LAUNCHER_LIST_ROWS) {
         first = selected - LAUNCHER_LIST_ROWS + 1u;
      }
      char line[128];
      for (uint32_t row = 0; row < LAUNCHER_LIST_ROWS; row++) {
         const uint32_t index = first + row;
         if (index >= s_program_count) {
            break;
         }
         snprintf(line, sizeof(line), "%c %s", index == selected ? '>' : ' ',
                  s_programs[index].label);
         OSScreenPutFontEx(screen, 2, 4 + row, line);
      }
      /* What the selected app says about itself. */
      if (selected < s_program_count && s_programs[selected].app >= 0) {
         const wii_homebrew_meta *meta = &s_apps[s_programs[selected].app].meta;
         if (meta->coder[0] != '\0') {
            snprintf(line, sizeof(line), "by %.100s", meta->coder);
            OSScreenPutFontEx(screen, 2, 4 + LAUNCHER_LIST_ROWS, line);
         }
         if (meta->short_description[0] != '\0') {
            snprintf(line, sizeof(line), "%.100s", meta->short_description);
            OSScreenPutFontEx(screen, 2, 4 + LAUNCHER_LIST_ROWS + 1, line);
         }
      }
   }

   OSScreenPutFontEx(screen, 0, 18, "D-pad: choose   A: run   B: rescan   HOME: exit");
   if (s_last[0] != '\0') {
      OSScreenPutFontEx(screen, 0, 19, s_last);
   }

   OSScreenFlipBuffersEx(screen);
   if (log_frame) {
      s_frame_logged = true;
      log_line("menu: first frame drawn");
   }
}

static void
draw_menu(uint32_t selected)
{
   draw_screen(SCREEN_TV, selected);
   draw_screen(SCREEN_DRC, selected);
}

/* GamePad menu loop. Returns once ProcUI says the app must end. */
static void
menu_loop(void)
{
   uint32_t selected = 0;

   while (WHBProcIsRunning()) {
      VPADStatus status;
      VPADReadError error = VPAD_READ_SUCCESS;
      memset(&status, 0, sizeof(status));
      if (VPADRead(VPAD_CHAN_0, &status, 1, &error) > 0) {
         if (s_program_count > 0u) {
            if ((status.trigger & VPAD_BUTTON_DOWN) != 0u) {
               selected = (selected + 1u) % s_program_count;
            }
            if ((status.trigger & VPAD_BUTTON_UP) != 0u) {
               selected = (selected + s_program_count - 1u) % s_program_count;
            }
         }
         if ((status.trigger & VPAD_BUTTON_B) != 0u) {
            scan_programs();
            if (selected >= s_program_count) {
               selected = s_program_count > 0u ? s_program_count - 1u : 0u;
            }
         }
         if ((status.trigger & VPAD_BUTTON_A) != 0u && s_program_count > 0u) {
            const launcher_entry program = s_programs[selected];
            /* OSScreen and GX2 cannot both own the scanout. */
            screen_teardown();
            run_program(&program);
            if (!WHBProcIsRunning()) {
               break;
            }
            if (!screen_setup()) {
               /* No way left to show the menu; leave rather than run blind. */
               append_result("launcher: could not reopen the menu screen");
               break;
            }
            /* The run may have installed or removed apps (synced to the
             * card when the machine was destroyed). */
            scan_programs();
            if (selected >= s_program_count) {
               selected = s_program_count > 0u ? s_program_count - 1u : 0u;
            }
         }
      }

      if (s_screen_foreground && s_screen_allocated) { /* not while the HOME Menu has MEM1 */
         draw_menu(selected);
      }
      OSSleepTicks(OSMillisecondsToTicks(50));
   }
}

int
main(void)
{
   WHBProcInit();

   bool mounted = false;
   if (!WHBMountSdCard()) {
      snprintf(s_status, sizeof(s_status), "Cannot mount the SD card.");
   } else {
      mounted = true;
      log_open();
   }
   log_line("boot: mounted=%d", mounted ? 1 : 0);

   if (!screen_setup()) {
      log_line("boot: screen setup failed");
      append_result("launcher: screen setup failed");
      if (mounted) {
         WHBUnmountSdCard();
      }
      WHBProcShutdown();
      return 1;
   }

   if (mounted) {
      scan_programs();
   }

   menu_loop();
   screen_teardown();

   if (mounted) {
      WHBUnmountSdCard();
   }
   if (s_log) {
      fclose(s_log);
      s_log = NULL;
   }
   WHBProcShutdown();
   return 0;
}
