/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file main.c
 * @brief Tucuxi launcher: pick a Wii program on the SD card and run it.
 *
 * Lists the homebrew apps on the guest's SD card (sd:/wiiu/vm/sd/apps, which
 * the guest sees as sd:/apps), named from their meta.xml as the Homebrew
 * Channel does, followed by the `.dol` files in sd:/wiiu/vm. The one chosen
 * with the GamePad or a Wii Remote is handed to the VM host (vm_test): the launcher writes a
 * launch request (vm/launch.h) with the program's path and argv (for an
 * app, argv[0] = sd:/apps/<folder>/boot.dol and its meta.xml arguments),
 * then starts vm_test through Aroma's RPX loader. vm_test starts the
 * launcher again when the program stops (ADR 0013).
 *
 * The launcher itself is only this menu, drawn with OSScreen; it does not
 * host the VM, so it never touches GX2.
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
#include <padscore/kpad.h>
#include <padscore/wpad.h>
#include <proc_ui/procui.h>
#include <vpad/input.h>
#include <whb/proc.h>
#include <whb/sdcard.h>

#include "vm/launch.h"
#include "vm/machine.h"
#include "wii/homebrew.h"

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
   /* The system takes MEM1 back while the HOME Menu is up; these give the
    * menu's buffers back and take them again (see screen_released()). */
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

/* Hand the chosen program to the VM host: write the launch request and
 * start vm_test, which comes back here when the program stops. On success
 * ProcUI asks this app to exit; the menu loop keeps running until it does. */
static bool
launch_program(const launcher_entry *program)
{
   static wii_launch_request request;
   memset(&request, 0, sizeof(request));
   const wii_homebrew_app *app = program->app >= 0 ? &s_apps[program->app] : NULL;
   const char *name = app ? app->meta.name : program->file;
   if (app) {
      snprintf(request.program, sizeof(request.program), "%s%s/apps/%s/%s",
               WHBGetSdCardMountPath(), VM_SD_CARD_DIR, app->folder, app->program);
      /* As the Homebrew Channel starts it: its own path, then meta.xml's
       * arguments. */
      char guest_path[WII_HOMEBREW_TEXT * 2u];
      const char *args[WII_LAUNCH_MAX_ARGS];
      const unsigned count = wii_homebrew_argv(app, guest_path, sizeof(guest_path), args);
      for (unsigned i = 0; i < count && i < WII_LAUNCH_MAX_ARGS; i++) {
         snprintf(request.args[i], sizeof(request.args[i]), "%s", args[i]);
      }
      request.arg_count = count < WII_LAUNCH_MAX_ARGS ? count : WII_LAUNCH_MAX_ARGS;
   } else {
      snprintf(request.program, sizeof(request.program), "%s%s/%s", WHBGetSdCardMountPath(),
               LAUNCHER_DIR, program->file);
   }
   snprintf(request.return_to, sizeof(request.return_to), "%s", VM_LAUNCH_MENU_BUNDLE);
   log_line("launch: %s (%s, %u arguments)", name, request.program, request.arg_count);

   if (!vm_launch_write(&request)) {
      snprintf(s_last, sizeof(s_last), "%.80s: cannot write sd:%s", name, VM_LAUNCH_FILE);
      log_line("launch: %s", s_last);
      return false;
   }
   char error[128];
   if (!vm_launch_bundle(VM_LAUNCH_VM_BUNDLE, error, sizeof(error))) {
      wii_launch_request unused;
      (void) vm_launch_take(&unused); /* do not leave it for a later vm_test */
      snprintf(s_last, sizeof(s_last), "%.80s: %.160s", name, error);
      log_line("launch: %s", s_last);
      return false;
   }
   snprintf(s_last, sizeof(s_last), "Starting %.200s...", name);
   log_line("launch: vm_test requested");
   return true;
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

/** What the player asked for since the last poll. */
enum
{
   MENU_UP = 1u << 0,
   MENU_DOWN = 1u << 1,
   MENU_RUN = 1u << 2,
   MENU_RESCAN = 1u << 3,
};

/** Wii Remotes the console can pair. */
#define LAUNCHER_REMOTES 4u
/** Samples one poll reads: a remote sends up to 200 a second. */
#define LAUNCHER_REMOTE_SAMPLES 16u

static uint32_t
poll_gamepad(void)
{
   VPADStatus status;
   VPADReadError error = VPAD_READ_SUCCESS;
   uint32_t actions = 0;
   memset(&status, 0, sizeof(status));
   if (VPADRead(VPAD_CHAN_0, &status, 1, &error) > 0) {
      actions |= (status.trigger & VPAD_BUTTON_UP) != 0u ? MENU_UP : 0u;
      actions |= (status.trigger & VPAD_BUTTON_DOWN) != 0u ? MENU_DOWN : 0u;
      actions |= (status.trigger & VPAD_BUTTON_A) != 0u ? MENU_RUN : 0u;
      actions |= (status.trigger & VPAD_BUTTON_B) != 0u ? MENU_RESCAN : 0u;
   }
   return actions;
}

/* Every connected Wii Remote, held upright. */
static uint32_t
poll_remotes(void)
{
   /* Buttons down at the last sample, inverted, so that zero means all: a
    * button held while a remote connects, or since the last program ended,
    * does not count as pressed until it is let go. */
   static uint32_t released[LAUNCHER_REMOTES];
   static KPADStatus samples[LAUNCHER_REMOTE_SAMPLES];
   uint32_t pressed = 0;

   for (uint32_t channel = 0; channel < LAUNCHER_REMOTES; channel++) {
      WPADExtensionType extension;
      if (WPADProbe((WPADChan) channel, &extension) != WPAD_ERROR_NONE) {
         released[channel] = 0;
         continue;
      }
      uint32_t count =
         KPADRead((KPADChan) channel, samples, LAUNCHER_REMOTE_SAMPLES);
      while (count-- > 0) { /* the newest sample comes first */
         if (samples[count].error == WPAD_ERROR_NONE) {
            pressed |= samples[count].hold & released[channel];
            released[channel] = ~samples[count].hold;
         }
      }
   }

   uint32_t actions = 0;
   actions |= (pressed & WPAD_BUTTON_UP) != 0u ? MENU_UP : 0u;
   actions |= (pressed & WPAD_BUTTON_DOWN) != 0u ? MENU_DOWN : 0u;
   actions |= (pressed & WPAD_BUTTON_A) != 0u ? MENU_RUN : 0u;
   actions |= (pressed & WPAD_BUTTON_B) != 0u ? MENU_RESCAN : 0u;
   return actions;
}

/* Menu loop. Returns once ProcUI says the app must end. */
static void
menu_loop(void)
{
   uint32_t selected = 0;
   /* Once vm_test is requested, wait for ProcUI to end this app. */
   bool launching = false;

   while (WHBProcIsRunning()) {
      const uint32_t actions = poll_gamepad() | poll_remotes();
      if (s_program_count > 0u) {
         if ((actions & MENU_DOWN) != 0u) {
            selected = (selected + 1u) % s_program_count;
         }
         if ((actions & MENU_UP) != 0u) {
            selected = (selected + s_program_count - 1u) % s_program_count;
         }
      }
      if ((actions & MENU_RESCAN) != 0u) {
         scan_programs();
         if (selected >= s_program_count) {
            selected = s_program_count > 0u ? s_program_count - 1u : 0u;
         }
      }
      if ((actions & MENU_RUN) != 0u && s_program_count > 0u && !launching) {
         launching = launch_program(&s_programs[selected]);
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

   KPADInit();
   menu_loop();
   KPADShutdown();
   log_line("exit: Wii Remotes released");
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
