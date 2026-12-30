/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file main.c
 * @brief Tucuxi launcher: pick a Wii program on the SD card and run it.
 *
 * Lists the homebrew apps on the guest's SD card (sd:/wiiu/vm/sd/apps, which
 * the guest sees as sd:/apps), named from their meta.xml as the Homebrew
 * Channel does, with the `.dol` files in sd:/wiiu/vm after them, and on
 * tabs of their own the channels installed in its NAND and the disc images in
 * sd:/wiiu/vm/discs. The one chosen
 * with the GamePad or a Wii Remote is handed to the VM host (vm_test): the
 * launcher writes a launch request (vm/launch.h) with the program's path and
 * argv (for an app, argv[0] = sd:/apps/<folder>/boot.dol and its meta.xml
 * arguments), then starts vm_test through Aroma's RPX loader. vm_test starts
 * the launcher again when the program stops (ADR 0013).
 *
 * The launcher itself is only this menu; it does not host the VM. What the
 * menu does and looks like is in menu.c and menu_draw.c, which run on the
 * host too. This file joins them to the console: the SD card, the
 * controllers, and GX2 through lib/'s canvas (ADR 0018).
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <coreinit/filesystem_fsa.h>
#include <coreinit/memory.h>
#include <coreinit/mutex.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <padscore/kpad.h>
#include <padscore/wpad.h>
#include <proc_ui/procui.h>
#include <vpad/input.h>
#include <whb/gfx.h>
#include <whb/proc.h>
#include <whb/sdcard.h>

#include "compat_loader.h"
#include "icon_loader.h"
#include "menu.h"
#include "nand_mover.h"
#include "wad_installer.h"
#include "vm/build.h"
#include "vm/canvas_gx2.h"
#include "vm/file.h"
#include "vm/config.h"
#include "vm/console_keys.h"
#include "vm/launch.h"
#include "vm/machine.h"
#include "vm/png.h"
#include "vm/ttf.h"
#include "vm/usb_files.h"
#include "wii/crypto.h"
#include "wii/di.h"
#include "wii/disc_scan.h"
#include "wii/homebrew.h"
#include "wii/title.h"

/** Folder under the SD mount path that is searched for programs. */
#define LAUNCHER_DIR "/wiiu/vm"
/** Where WADs are looked for, and the user's own dump of the console's keys. */
#define LAUNCHER_WADS LAUNCHER_DIR "/wads"
#define LAUNCHER_OTP VM_SD_OTP_FILE
/** Most programs one folder can list. */
#define LAUNCHER_MAX_PROGRAMS 64u
/** Longest program name, from FSDirectoryEntry.name. */
#define LAUNCHER_NAME_SIZE 256u
/** Longest host path. */
#define LAUNCHER_PATH_SIZE 512u
/** Side of the glyph texture: every size of both screens fits in it. */
#define LAUNCHER_GLYPH_SIDE 1024u
/** Image texture: the logo, and below it the icons in columns. Pictures are
 * kept one clear pixel apart, so that filtering does not mix them. */
#define LAUNCHER_IMAGE_WIDTH 1024u
#define LAUNCHER_IMAGE_HEIGHT 3200u
#define LAUNCHER_LOGO_SIDE 128u
#define LAUNCHER_ICON_COLUMNS 7u
#define LAUNCHER_ICON_STEP_X (MENU_ICON_WIDTH + 2u)
#define LAUNCHER_ICON_STEP_Y (MENU_ICON_HEIGHT + 2u)
#define LAUNCHER_ICONS_TOP (LAUNCHER_LOGO_SIDE + 8u)
/** The channels' pictures, below the icons, then those of the WADs. */
#define LAUNCHER_PICTURE_COLUMNS 5u
#define LAUNCHER_PICTURE_STEP_X (MENU_PICTURE_WIDTH + 2u)
#define LAUNCHER_PICTURE_STEP_Y (MENU_PICTURE_HEIGHT + 2u)
#define LAUNCHER_PICTURES_TOP 640u
_Static_assert(LAUNCHER_ICONS_TOP + (LAUNCHER_MAX_PROGRAMS + LAUNCHER_ICON_COLUMNS - 1u) /
                                       LAUNCHER_ICON_COLUMNS * LAUNCHER_ICON_STEP_Y <=
                  LAUNCHER_PICTURES_TOP,
               "every app's icon has a place in the image texture");
_Static_assert(LAUNCHER_PICTURES_TOP + (2u * LAUNCHER_MAX_PROGRAMS + LAUNCHER_PICTURE_COLUMNS - 1u) /
                                          LAUNCHER_PICTURE_COLUMNS * LAUNCHER_PICTURE_STEP_Y <=
                  LAUNCHER_IMAGE_HEIGHT,
               "every channel's picture has a place in the image texture");
_Static_assert(WAD_INSTALLER_MAX <= LAUNCHER_MAX_PROGRAMS, "every WAD has an entry");
/** Vertices for one screen; the busiest preview uses about 31000. */
#define LAUNCHER_VERTICES 48000u
/** The Tucuxi icon, in the bundle's content folder. */
#define LAUNCHER_LOGO "/vol/content/icon.png"

/** Boot/status log on the SD card; written from the main thread only. */
static FILE *s_log;

/** false while ProcUI has taken the foreground (HOME Menu, or exiting): the
 * screens and MEM1, where WHBGfx keeps its buffers, are not ours then. */
static bool s_foreground = true;
/** false until the menu's first frame was shown (for the log). */
static bool s_frame_logged;

/** Drawing. Textures and vertices are in MEM2 and outlast the HOME Menu. */
static vm_canvas_gx2 s_gx2;
static vm_ttf s_font;
static vm_canvas s_tv;
static vm_canvas s_drc;
static menu_images s_images;

/** One menu entry: a homebrew app, a title in the NAND or a loose DOL in
 *  sd:/wiiu/vm. */
typedef struct launcher_entry
{
   /** Index into s_apps, or -1. */
   int app;
   /** Index into s_titles, or -1. All four -1: a DOL in LAUNCHER_DIR. */
   int title;
   /** Index into s_discs, or -1. */
   int disc;
   /** Index into s_installer.files, or -1. */
   int wad;
   /** DOL file name in LAUNCHER_DIR when `app` is -1. */
   char file[LAUNCHER_NAME_SIZE];
   /** Path as the menu shows it. */
   char location[LAUNCHER_NAME_SIZE + 16u];
} launcher_entry;

/** Apps on the guest's SD card, sorted by name. */
static wii_homebrew_app s_apps[LAUNCHER_MAX_PROGRAMS];
static uint32_t s_app_count;
/** Installed titles (WiiWare), sorted by name. */
static wii_title s_titles[LAUNCHER_MAX_PROGRAMS];
static uint32_t s_title_count;
/** Disc images, sorted by name, and what the menu says about them. */
static wii_disc_file s_discs[LAUNCHER_MAX_PROGRAMS];
static uint32_t s_disc_count;
/** Where discs are, and which of these each is in. */
static const char *const s_disc_folders[] = { "sd:" VM_SD_DISCS_DIR, VM_USB_PREFIX "/wbfs",
                                              VM_USB_PREFIX VM_SD_DISCS_DIR };
static uint8_t s_disc_folder[LAUNCHER_MAX_PROGRAMS];
static char s_disc_texts[LAUNCHER_MAX_PROGRAMS][2][256];
/** Titles, then apps, then the DOLs in LAUNCHER_DIR sorted by name, then the
 *  discs, then the WADs once their page was opened. */
static launcher_entry s_programs[5u * LAUNCHER_MAX_PROGRAMS];
static uint32_t s_program_count;
/** The same programs as the menu shows them, and whose icons were read. */
static menu_item s_items[5u * LAUNCHER_MAX_PROGRAMS];
static bool s_icon_tried[5u * LAUNCHER_MAX_PROGRAMS];
/** Counts scans, so that an icon read for an older list is not used. */
static uint32_t s_scan;
static icon_loader s_loader;
/** Where the NAND is, and where versions up to 0.5.0 had it. */
static char s_nand_file[LAUNCHER_PATH_SIZE];
static char s_nand_folder[LAUNCHER_PATH_SIZE];
/** Whether the NAND is still in a folder, and what moves it into its file. */
static bool s_nand_in_folder;
static nand_mover s_mover;
/** Held by whoever has the NAND open: the Wii U opens it only once. */
static OSMutex s_nand_mutex;
/** The WADs that can be installed; whether they are in the list; and whether
 *  one waits for the icon thread to let go of the NAND. */
static wad_installer s_installer;
static bool s_wads_listed;
static bool s_install_waits;
static char s_wad_texts[WAD_INSTALLER_MAX][2][512];
/** How well the apps run: the list in use, and what each app's details say
 * with it (the result's notes, then the app's own description). */
static compat_loader s_compat;
static const compat_list *s_ratings;
static char s_descriptions[LAUNCHER_MAX_PROGRAMS]
                          [sizeof(((compat_entry *) 0)->notes) + 64u +
                           sizeof(((wii_homebrew_app *) 0)->meta.long_description)];
static menu s_menu;
/** DOL file names found in LAUNCHER_DIR, before they join s_programs. */
static char s_files[LAUNCHER_MAX_PROGRAMS][LAUNCHER_NAME_SIZE];
static int
compare_names(const void *a, const void *b)
{
   return strcasecmp((const char *) a, (const char *) b);
}

static void
log_open(void)
{
   char path[LAUNCHER_PATH_SIZE];
   snprintf(path, sizeof(path), "%s/launcher" VM_BUILD_SUFFIX ".log", WHBGetSdCardMountPath());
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

/* ProcUI: the system takes the screens and MEM1 while the HOME Menu is up.
 * WHBGfx's own callbacks give its buffers back and take them again; these
 * only note it, so that the menu does not draw in between. */
static uint32_t
screen_released(void *context)
{
   (void) context;
   s_foreground = false;
   return 0;
}

static uint32_t
screen_acquired(void *context)
{
   (void) context;
   s_foreground = true;
   s_frame_logged = false;
   return 0;
}

/* Copy a picture into the image texture. */
static void
put_image(const uint8_t *rgba, uint32_t x, uint32_t y, uint32_t width, uint32_t height,
          float uv[4])
{
   vm_canvas_texture *images = &s_gx2.images;
   for (uint32_t row = 0; row < height; row++) {
      memcpy(images->pixels + (y + row) * images->pitch + x * 4u, rgba + row * width * 4u,
             width * 4u);
   }
   images->changed = true;
   uv[0] = (float) x / (float) images->width;
   uv[1] = (float) y / (float) images->height;
   uv[2] = (float) (x + width) / (float) images->width;
   uv[3] = (float) (y + height) / (float) images->height;
}

/* The menu works without its logo. */
static void
load_logo(void)
{
   static uint8_t pixels[LAUNCHER_LOGO_SIDE * LAUNCHER_LOGO_SIDE * 4u];
   size_t size = 0;
   uint8_t *png = vm_read_file(LAUNCHER_LOGO, &size);
   s_images.has_logo =
      png && vm_png_fit(png, size, LAUNCHER_LOGO_SIDE, LAUNCHER_LOGO_SIDE, pixels);
   free(png);
   if (s_images.has_logo) {
      put_image(pixels, 0, 0, LAUNCHER_LOGO_SIDE, LAUNCHER_LOGO_SIDE, s_images.logo_uv);
   }
   log_line("screen: logo=%d", s_images.has_logo ? 1 : 0);
}

/* Free what the menu draws with. Runs after ProcUI has released the
 * foreground on exit, so nothing here may touch the screens or call GX2:
 * writing the display registers then crashed the console on HOME. */
static void
screen_teardown(void)
{
   log_line("screen: teardown foreground=%d", s_foreground ? 1 : 0);
   vm_ttf_free(&s_font);
   vm_canvas_gx2_free_vertices(s_tv.vertices);
   vm_canvas_gx2_free_vertices(s_drc.vertices);
   vm_canvas_gx2_free(&s_gx2);
   WHBGfxShutdown();
}

/* Set GX2 up for the menu, with the console's own font. */
static bool
screen_setup(void)
{
   log_line("screen: setup enter");
   ProcUIRegisterCallback(PROCUI_CALLBACK_ACQUIRE, screen_acquired, NULL, 100);
   ProcUIRegisterCallback(PROCUI_CALLBACK_RELEASE, screen_released, NULL, 100);
   if (!WHBGfxInit()) {
      log_line("screen: WHBGfxInit failed");
      return false;
   }
   char error[256] = "";
   const OSTime start = OSGetSystemTime();
   if (!vm_canvas_gx2_init(&s_gx2, LAUNCHER_GLYPH_SIDE, LAUNCHER_IMAGE_WIDTH,
                           LAUNCHER_IMAGE_HEIGHT, error, sizeof(error))) {
      log_line("screen: %s", error);
      WHBGfxShutdown();
      return false;
   }
   log_line("screen: canvas ready in %u ms",
            (unsigned) OSTicksToMilliseconds(OSGetSystemTime() - start));

   void *font = NULL;
   uint32_t font_size = 0;
   const bool have_font =
      OSGetSharedData(OS_SHAREDDATATYPE_FONT_STANDARD, 0, &font, &font_size) &&
      vm_ttf_init(&s_font, font, font_size, s_gx2.glyphs.pixels, s_gx2.glyphs.width,
                  s_gx2.glyphs.height, s_gx2.glyphs.pitch);
   log_line("screen: system font %u bytes, usable=%d", font_size, have_font ? 1 : 0);

   vm_canvas_init(&s_tv, vm_canvas_gx2_alloc_vertices(LAUNCHER_VERTICES), LAUNCHER_VERTICES);
   vm_canvas_init(&s_drc, vm_canvas_gx2_alloc_vertices(LAUNCHER_VERTICES), LAUNCHER_VERTICES);
   if (!have_font || !s_tv.vertices || !s_drc.vertices) {
      log_line("screen: no %s", have_font ? "memory for vertices" : "font");
      screen_teardown();
      return false;
   }
   load_logo();
   log_line("screen: configured");
   return true;
}

/* Describe one entry for the menu. */
static void
add_program(int app, int title, const char *file)
{
   launcher_entry *entry = &s_programs[s_program_count];
   menu_item *item = &s_items[s_program_count];
   s_icon_tried[s_program_count] = false;
   s_program_count++;
   memset(item, 0, sizeof(*item));
   entry->app = app;
   entry->title = title;
   entry->disc = -1;
   entry->wad = -1;
   snprintf(entry->file, sizeof(entry->file), "%s", file);
   if (app >= 0) {
      const wii_homebrew_app *found = &s_apps[app];
      snprintf(entry->location, sizeof(entry->location), "sd:/apps/%s", found->folder);
      item->tab = MENU_TAB_SD;
      item->app = true;
      item->name = found->meta.name;
      item->version = found->meta.version;
      item->author = found->meta.coder;
      item->summary = found->meta.short_description;
      item->description = found->meta.long_description;
   } else if (title >= 0) {
      const wii_title *found = &s_titles[title];
      snprintf(entry->location, sizeof(entry->location), "NAND title %s", found->code);
      item->tab = MENU_TAB_NAND;
      item->channel = true;
      item->name = found->name;
      item->version = "";
      item->author = "";
      item->summary = "Installed title (WiiWare)";
      item->description = "";
   } else {
      snprintf(entry->location, sizeof(entry->location), "sd:%s/%s", LAUNCHER_DIR, file);
      item->tab = MENU_TAB_SD;
      item->name = entry->file;
      item->version = "";
      item->author = "";
      item->summary = "Program in sd:" LAUNCHER_DIR;
      item->description = "";
   }
   item->location = entry->location;
}

/* Describe one disc for the menu. */
static void
add_disc(uint32_t index)
{
   const wii_disc_file *disc = &s_discs[index];
   char *summary = s_disc_texts[index][0];
   char *text = s_disc_texts[index][1];
   const size_t size = sizeof(s_disc_texts[index][0]);
   add_program(-1, -1, "");
   launcher_entry *entry = &s_programs[s_program_count - 1u];
   menu_item *item = &s_items[s_program_count - 1u];
   entry->disc = (int) index;
   snprintf(entry->location, sizeof(entry->location), "%s/%.239s",
            s_disc_folders[s_disc_folder[index]], disc->path);
   item->tab = MENU_TAB_DISCS;
   item->name = disc->name;
   item->summary = summary;
   item->description = text;
   if (disc->result != WII_DISC_OK) {
      snprintf(summary, size, "Cannot be started: %s", wii_disc_result_text(disc->result));
      snprintf(text, size, "An image that is in parts needs all of them in the same folder.");
      return;
   }
   const char *region = wii_disc_region_name(disc->info.region);
   const unsigned megabytes = (unsigned) ((disc->bytes + 0xFFFFFu) >> 20);
   const bool usb = vm_usb_files_has(entry->location);
   snprintf(summary, size, "%s%s%s, %u MB, on the %s", disc->info.id,
            region[0] != '\0' ? ", " : "", region, megabytes, usb ? "USB drive" : "SD card");
   snprintf(text, size, "On the disc: %s\nDisc %u, version %u", disc->info.name,
            (unsigned) disc->info.number + 1u, (unsigned) disc->info.version);
}

/* Describe one WAD for the menu. */
static void
add_wad(uint32_t index)
{
   const wad_file *wad = &s_installer.files[index];
   char *summary = s_wad_texts[index][0];
   char *text = s_wad_texts[index][1];
   const size_t size = sizeof(s_wad_texts[index][0]);
   add_program(-1, -1, "");
   launcher_entry *entry = &s_programs[s_program_count - 1u];
   menu_item *item = &s_items[s_program_count - 1u];
   entry->wad = (int) index;
   snprintf(entry->location, sizeof(entry->location), "sd:%s/%.200s", LAUNCHER_WADS, wad->file);
   item->tab = MENU_PAGE_WADS;
   item->channel = wad->result == WII_WAD_OK;
   item->name = wad->name;
   item->summary = summary;
   item->description = text;
   item->action = !wad->installed ? "Install"
                  : wad->installed_version == wad->version ? "Install again"
                                                           : "Change version";
   if (wad->result == WII_WAD_NO_KEY) {
      snprintf(summary, size, "Cannot be installed: the console's keys are not available");
      snprintf(text, size,
               "To install a WAD, Tucuxi reads a key from this console with Aroma's Mocha, and "
               "that did not work.\n\nYour own dump of the keys works too: sd:%s", LAUNCHER_OTP);
   } else if (wad->result != WII_WAD_OK) {
      snprintf(summary, size, "Cannot be installed: %s", wii_wad_result_text(wad->result));
      snprintf(text, size, "%s cannot be installed: %s.", wad->file,
               wii_wad_result_text(wad->result));
   } else {
      const unsigned megabytes = (unsigned) ((wad->bytes + 0xFFFFFu) >> 20);
      if (!wad->installed) {
         snprintf(summary, size, "Not installed, %u MB", megabytes);
         snprintf(text, size, "%s, version %u, %u MB.\n\nIt goes into the Wii's NAND, and is "
                  "then on the NAND tab. The WAD is not needed any more after that.", wad->code,
                  (unsigned) wad->version, megabytes);
      } else {
         snprintf(summary, size, "Installed, version %u%s", (unsigned) wad->installed_version,
                  wad->installed_version == wad->version ? "" : "; the WAD has another");
         snprintf(text, size, "%s, version %u, %u MB. Version %u is installed.\n\nInstalling "
                  "replaces the channel and keeps its saves.", wad->code,
                  (unsigned) wad->version, megabytes, (unsigned) wad->installed_version);
      }
   }
}

/* The NAND's titles. It is closed again at once: the program that is started
 * opens it next. */
static void
scan_nand(void)
{
   static wii_nand nand;
   const OSTime start = OSGetSystemTime();
   OSLockMutex(&s_nand_mutex);
   const wii_nand_store store = wii_nand_open_store(&nand, s_nand_file, s_nand_folder);
   s_nand_in_folder = store == WII_NAND_STORE_FOLDER;
   s_title_count = 0;
   if (store > WII_NAND_STORE_DAMAGED) {
      s_title_count = wii_title_scan(&nand, s_titles, LAUNCHER_MAX_PROGRAMS);
      wii_nand_close_all(&nand);
   } else if (store != WII_NAND_STORE_NONE) {
      snprintf(s_menu.status, sizeof(s_menu.status), "The Wii's NAND %s: sd:%s",
               store == WII_NAND_STORE_BUSY ? "could not be opened" : "is damaged",
               VM_SD_NAND_FILE);
   }
   OSUnlockMutex(&s_nand_mutex);
   log_line("scan: nand store=%d ms=%u", (int) store,
            (unsigned) OSTicksToMilliseconds(OSGetSystemTime() - start));
}

/* The apps on the guest's card, then the DOL files in sd:/wiiu/vm. */
static void
scan_card(void)
{
   char card[LAUNCHER_PATH_SIZE];
   snprintf(card, sizeof(card), "%s%s", WHBGetSdCardMountPath(), VM_SD_CARD_DIR);
   s_app_count = wii_homebrew_scan(card, s_apps, LAUNCHER_MAX_PROGRAMS);
   for (uint32_t i = 0; i < s_app_count; i++) {
      add_program((int) i, -1, "");
   }
   uint32_t file_count = 0;

   FSAClientHandle client = FSAAddClient(NULL);
   if (client < 0) {
      snprintf(s_menu.status, sizeof(s_menu.status), "FSA client failed (%d)", (int) client);
      log_line("scan: FSA client failed (%d)", (int) client);
      return;
   }

   char dir[LAUNCHER_PATH_SIZE];
   snprintf(dir, sizeof(dir), "%s%s", WHBGetSdCardMountPath(), LAUNCHER_DIR);

   FSADirectoryHandle handle = 0;
   FSError error = FSAOpenDir(client, dir, &handle);
   if (error != FS_ERROR_OK) {
      const char *text = FSAGetStatusStr(error);
      snprintf(s_menu.status, sizeof(s_menu.status), "Cannot open sd:%s: %s", LAUNCHER_DIR,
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
      add_program(-1, -1, s_files[i]);
   }
   if (truncated) { /* the tabs show how many there are */
      snprintf(s_menu.status, sizeof(s_menu.status), "sd:%s has more programs than are listed",
               LAUNCHER_DIR);
   }
   log_line("scan: apps=%u titles=%u files=%u truncated=%d", s_app_count, s_title_count,
            file_count, truncated ? 1 : 0);
}

/* The path of one of s_disc_folders, or of an image in it. */
static void
disc_path(char *path, size_t size, unsigned folder, const char *file)
{
   const char *root = s_disc_folders[folder];
   const bool usb = vm_usb_files_has(root);
   snprintf(path, size, "%s%s%s%s", usb ? "" : WHBGetSdCardMountPath(), usb ? root : root + 3,
            file[0] != '\0' ? "/" : "", file);
}

/* Look for a USB drive again: it may have been changed. */
static void
mount_usb(void)
{
   const OSTime start = OSGetSystemTime();
   wii_drive_format format;
   const vm_usb_result result = vm_usb_files_mount(&format);
   if (result == VM_USB_FORMAT) {
      snprintf(s_menu.status, sizeof(s_menu.status),
               "The USB drive is %s: only FAT32 and exFAT can be read",
               wii_drive_format_name(format));
   }
   log_line("scan: usb=%d format=%s ms=%u", (int) result, wii_drive_format_name(format),
            (unsigned) OSTicksToMilliseconds(OSGetSystemTime() - start));
}

/* Up to 0.6.0 a disc's settings went by its file's name. */
static void
move_disc_settings(const wii_disc_file *disc)
{
   char from[WII_CONFIG_TITLE_ID_MAX];
   char to[WII_CONFIG_TITLE_ID_MAX];
   if (disc->result == WII_DISC_OK && wii_config_title_id(disc->path, from, sizeof(from)) &&
       wii_config_disc_title_id(disc->info.id, to, sizeof(to)) &&
       vm_config_move_title(from, to)) {
      log_line("settings: %s is now %s", from, to);
   }
}

static void
scan_discs(void)
{
   const OSTime start = OSGetSystemTime();
   s_disc_count = 0;
   for (unsigned i = 0; i < sizeof(s_disc_folders) / sizeof(s_disc_folders[0]); i++) {
      char folder[LAUNCHER_PATH_SIZE];
      disc_path(folder, sizeof(folder), i, "");
      const uint32_t found = wii_disc_scan(folder, s_discs + s_disc_count,
                                           LAUNCHER_MAX_PROGRAMS - s_disc_count);
      memset(s_disc_folder + s_disc_count, (int) i, found);
      s_disc_count += found;
   }
   for (uint32_t i = 0; i < s_disc_count; i++) {
      add_disc(i);
      move_disc_settings(&s_discs[i]);
   }
   log_line("scan: discs=%u ms=%u", s_disc_count,
            (unsigned) OSTicksToMilliseconds(OSGetSystemTime() - start));
}

static void
scan_programs(void)
{
   s_program_count = 0;
   s_scan++;
   s_menu.status[0] = '\0';

   /* In the order of the tabs. */
   scan_nand();
   for (uint32_t i = 0; i < s_title_count; i++) {
      add_program(-1, (int) i, "");
   }
   scan_card();
   mount_usb();
   scan_discs();
   for (uint32_t i = 0; s_wads_listed && i < s_installer.count; i++) {
      add_wad(i);
   }
}

/* Give each app its rating, once there is a list. Loose DOLs get none: only
 * the file's name is known. */
static void
rate_programs(void)
{
   static const compat_entry untested = { .status = COMPAT_UNTESTED };
   if (!s_ratings) {
      return;
   }
   for (uint32_t i = 0; i < s_program_count; i++) {
      const int app = s_programs[i].app;
      if (app < 0) {
         continue;
      }
      const wii_homebrew_app *found = &s_apps[app];
      const compat_entry *entry = compat_find(s_ratings, found->folder, found->meta.name);
      const char *text = found->meta.long_description[0] != '\0'
                            ? found->meta.long_description
                            : found->meta.short_description;
      s_items[i].rating = entry ? entry : &untested;
      s_items[i].description = found->meta.long_description;
      if (entry && entry->notes[0] != '\0') {
         snprintf(s_descriptions[app], sizeof(s_descriptions[app]), "In Tucuxi: %s%s%s",
                  entry->notes, text[0] != '\0' ? "\n\n" : "", text);
         s_items[i].description = s_descriptions[app];
      }
   }
   menu_items_changed(&s_menu);
}

/* Take the compatibility list when the loader has it: first the copy from
 * the SD card, then the current one from the site. */
static void
load_ratings(void)
{
   static bool cached_seen;
   static bool downloaded_seen;
   if (!cached_seen && compat_result_ready(&s_compat.cached)) {
      cached_seen = true;
      log_line("ratings: SD card copy: %s", s_compat.cached.message);
      if (s_compat.cached.loaded) {
         s_ratings = &s_compat.cached.list;
         rate_programs();
      }
   }
   if (!downloaded_seen && compat_result_ready(&s_compat.downloaded)) {
      downloaded_seen = true;
      log_line("ratings: download: %s", s_compat.downloaded.message);
      if (s_compat.downloaded.loaded) {
         s_ratings = &s_compat.downloaded.list;
         rate_programs();
      }
   }
}

/** Where the menu notes what it started, to open there again. */
#define LAUNCHER_LAST_FILE LAUNCHER_DIR "/menu" VM_BUILD_SUFFIX ".txt"

static void
write_last(const char *location)
{
   char path[LAUNCHER_PATH_SIZE];
   snprintf(path, sizeof(path), "%s%s", WHBGetSdCardMountPath(), LAUNCHER_LAST_FILE);
   FILE *file = fopen(path, "w");
   if (file) {
      fprintf(file, "%s\n", location);
      fclose(file);
   }
}

static void
read_last(char *location, size_t size)
{
   char path[LAUNCHER_PATH_SIZE];
   snprintf(path, sizeof(path), "%s%s", WHBGetSdCardMountPath(), LAUNCHER_LAST_FILE);
   location[0] = '\0';
   FILE *file = fopen(path, "r");
   if (file) {
      if (fgets(location, (int) size, file)) {
         location[strcspn(location, "\r\n")] = '\0';
      }
      fclose(file);
   }
}

/* Scan, and show the result with the same program selected as before: at
 * first, the one that was started last. */
static void
rescan(void)
{
   static char selected[sizeof(s_programs[0].location)];
   if (!s_menu.all) {
      read_last(selected, sizeof(selected));
   } else {
      selected[0] = '\0';
   }
   if (s_menu.selected < s_menu.count) {
      snprintf(selected, sizeof(selected), "%s", s_menu.items[s_menu.selected].location);
   }
   scan_programs();
   rate_programs();
   menu_set_items(&s_menu, s_items, s_program_count, selected);
}

/* An icon that was read goes to its place in the image texture. */
static void
place_icon(const launcher_entry *program, menu_item *item, const uint8_t *pixels)
{
   if (program->app >= 0) {
      const uint32_t slot = (uint32_t) program->app;
      put_image(pixels, slot % LAUNCHER_ICON_COLUMNS * LAUNCHER_ICON_STEP_X,
                LAUNCHER_ICONS_TOP + slot / LAUNCHER_ICON_COLUMNS * LAUNCHER_ICON_STEP_Y,
                MENU_ICON_WIDTH, MENU_ICON_HEIGHT, item->icon_uv);
      item->has_icon = true;
   } else if (program->title >= 0 || program->wad >= 0) {
      const uint32_t slot = program->title >= 0 ? (uint32_t) program->title
                                                : LAUNCHER_MAX_PROGRAMS + (uint32_t) program->wad;
      put_image(pixels, slot % LAUNCHER_PICTURE_COLUMNS * LAUNCHER_PICTURE_STEP_X,
                LAUNCHER_PICTURES_TOP + slot / LAUNCHER_PICTURE_COLUMNS * LAUNCHER_PICTURE_STEP_Y,
                MENU_PICTURE_WIDTH, MENU_PICTURE_HEIGHT, item->icon_uv);
      item->has_icon = true;
   }
}

/* The icon asked for with @p ticket has arrived; none if @p pixels is NULL. */
static void
take_icon(uint32_t ticket, const uint8_t *pixels)
{
   const uint32_t index = ticket & 0xFFFFu;
   if (ticket >> 16 == (s_scan & 0xFFFFu) && index < s_program_count && pixels) {
      place_icon(&s_programs[index], &s_items[index], pixels);
   }
}

/* Take the icon that was read, and ask for the next. */
static void
load_icons(void)
{
   const char *card = WHBGetSdCardMountPath();
   uint32_t ticket;
   const uint8_t *pixels;
   if (icon_loader_take(&s_loader, &ticket, &pixels)) {
      take_icon(ticket, pixels);
      icon_loader_done(&s_loader);
   }
   if (s_install_waits || s_menu.view == MENU_INSTALLING) {
      return; /* the NAND is being changed */
   }
   const uint32_t next = menu_next_icon(&s_menu, s_icon_tried);
   if (next < s_menu.total) {
      const uint32_t mark = (s_scan & 0xFFFFu) << 16 | next;
      if (s_programs[next].wad >= 0) {
         if (wad_installer_begin(&s_installer, WAD_JOB_PICTURE, (uint32_t) s_programs[next].wad,
                                 mark)) {
            s_icon_tried[next] = true;
         }
         return;
      }
      if (s_programs[next].title >= 0) {
         if (icon_loader_request_channel(&s_loader, s_titles[s_programs[next].title].id, mark)) {
            s_icon_tried[next] = true;
         }
         return;
      }
      char path[LAUNCHER_PATH_SIZE];
      snprintf(path, sizeof(path), "%s%s/apps/%s/icon.png", card, VM_SD_CARD_DIR,
               s_apps[s_programs[next].app].folder);
      if (icon_loader_request(&s_loader, path, mark)) {
         s_icon_tried[next] = true;
      }
   }
}

/* A NAND from an older version goes into its file while the menu runs. */
static void
move_nand(void)
{
   if (s_nand_in_folder && !s_mover.started) {
      s_nand_in_folder = false; /* after an error, again with the next scan */
      log_line("nand: moving started=%d",
               nand_mover_start(&s_mover, s_nand_file, s_nand_folder) ? 1 : 0);
   }
   if (!s_mover.started) {
      return;
   }
   uint32_t percent;
   const nand_mover_state state = nand_mover_poll(&s_mover, &percent);
   if (state == NAND_MOVER_MOVING) {
      snprintf(s_menu.notice, sizeof(s_menu.notice),
               "Moving the Wii's NAND into one file: %u%%", (unsigned) percent);
      return;
   }
   nand_mover_stop(&s_mover);
   s_menu.notice[0] = '\0';
   log_line("nand: moved result=%d clusters=%u seconds=%u", (int) s_mover.result,
            (unsigned) s_mover.total, (unsigned) s_mover.seconds);
   if (state == NAND_MOVER_DONE) {
      rescan();
   } else {
      char message[MENU_MESSAGE_SIZE];
      snprintf(message, sizeof(message),
               "The Wii's NAND was not moved into one file (error %d); its folder is still used",
               (int) s_mover.result);
      s_menu.message_good = false;
      snprintf(s_menu.message, sizeof(s_menu.message), "%s", message);
   }
}

/* The page for adding channels was opened. */
static void
list_wads(void)
{
   char folder[LAUNCHER_PATH_SIZE];
   char dump[LAUNCHER_PATH_SIZE];
   snprintf(folder, sizeof(folder), "%s%s", WHBGetSdCardMountPath(), LAUNCHER_WADS);
   snprintf(dump, sizeof(dump), "%s%s", WHBGetSdCardMountPath(), LAUNCHER_OTP);
   if (s_wads_listed) { /* from the last time */
      s_wads_listed = false;
      rescan();
   }
   if (!wad_installer_start(&s_installer, folder, dump, s_nand_file, &s_nand_mutex)) {
      log_line("wads: no thread");
      menu_failed(&s_menu, "The WADs cannot be read: no memory for it");
      return;
   }
   s_menu.looking = true;
}

/* Start the install that was chosen, once nothing else uses the NAND. */
static void
begin_install(void)
{
   const launcher_entry *program = &s_programs[menu_selected(&s_menu)];
   if (!icon_loader_idle(&s_loader) || !wad_installer_idle(&s_installer)) {
      return; /* again with the next frame */
   }
   s_install_waits = false;
   if (!wad_installer_begin(&s_installer, WAD_JOB_INSTALL, (uint32_t) program->wad, 0)) {
      menu_failed(&s_menu, "The installer does not answer");
   }
}

static void
choose_install(void)
{
   const launcher_entry *program = &s_programs[menu_selected(&s_menu)];
   const wad_file *wad = &s_installer.files[program->wad];
   char message[MENU_MESSAGE_SIZE];
   if (wad->result != WII_WAD_OK) {
      snprintf(message, sizeof(message), "%.80s: %s", wad->name, wii_wad_result_text(wad->result));
      menu_failed(&s_menu, message);
      return;
   }
   if (s_nand_in_folder || s_mover.started) {
      menu_failed(&s_menu, "Wait until the Wii's NAND is in one file");
      return;
   }
   log_line("wads: installing %s version %u", wad->code, (unsigned) wad->version);
   s_install_waits = true;
   menu_installing(&s_menu);
}

static void
finish_install(void)
{
   const wad_file *wad = &s_installer.files[s_installer.index];
   const wii_wad_result result = s_installer.result;
   char message[MENU_MESSAGE_SIZE];
   log_line("wads: %s result=%d seconds=%u", wad->code, (int) result,
            (unsigned) s_installer.seconds);
   snprintf(message, sizeof(message), "%.80s: %s", wad->name, wii_wad_result_text(result));
   if (result != WII_WAD_OK) {
      menu_failed(&s_menu, message);
      return;
   }
   char location[sizeof(s_programs[0].location)];
   snprintf(location, sizeof(location), "NAND title %s", wad->code);
   s_wads_listed = false;
   scan_programs();
   rate_programs();
   menu_set_items(&s_menu, s_items, s_program_count, location);
   menu_installed(&s_menu, message);
}

/* What the WAD thread has done, and what it does next. */
static void
follow_installer(void)
{
   const wad_job finished = wad_installer_finished(&s_installer);
   if (finished == WAD_JOB_LIST) {
      s_menu.looking = false;
      s_wads_listed = true;
      log_line("wads: %u listed, more=%d keys=%d seconds=%u", (unsigned) s_installer.count,
               s_installer.more ? 1 : 0, s_installer.keys ? 1 : 0,
               (unsigned) s_installer.seconds);
      rescan();
      if (s_installer.more) {
         snprintf(s_menu.status, sizeof(s_menu.status), "sd:%s has more WADs than are listed",
                  LAUNCHER_WADS);
      }
   } else if (finished == WAD_JOB_PICTURE) {
      take_icon(s_installer.ticket, s_installer.loaded ? s_installer.pixels : NULL);
   } else if (finished == WAD_JOB_INSTALL) {
      finish_install();
   }
   if (finished != WAD_JOB_NONE) {
      wad_installer_done(&s_installer);
   }
   if (s_menu.looking) {
      (void) wad_installer_begin(&s_installer, WAD_JOB_LIST, 0, 0);
   }
   if (s_install_waits) {
      begin_install();
   }
   if (s_menu.view == MENU_INSTALLING) {
      s_menu.percent = wad_installer_percent(&s_installer);
   }
}

/* Append one line to sd:/launcher.txt; the SD card is mounted while the menu
 * runs. */
static void
append_result(const char *line)
{
   char path[LAUNCHER_PATH_SIZE];
   snprintf(path, sizeof(path), "%s/launcher" VM_BUILD_SUFFIX ".txt", WHBGetSdCardMountPath());
   FILE *file = fopen(path, "a");
   if (!file) {
      return;
   }
   fprintf(file, "%s\n", line);
   fclose(file);
}

/* The path the VM host loads a program from. */
static void
program_path(const launcher_entry *program, char *path, size_t size)
{
   if (program->app >= 0) {
      const wii_homebrew_app *app = &s_apps[program->app];
      snprintf(path, size, "%s%s/apps/%s/%s", WHBGetSdCardMountPath(), VM_SD_CARD_DIR,
               app->folder, app->program);
   } else if (program->title >= 0) {
      snprintf(path, size, WII_TITLE_NAND_PREFIX "%s", s_titles[program->title].program);
   } else if (program->disc >= 0) {
      disc_path(path, size, s_disc_folder[program->disc], s_discs[program->disc].path);
   } else {
      snprintf(path, size, "%s%s/%s", WHBGetSdCardMountPath(), LAUNCHER_DIR, program->file);
   }
}

/* What the selected program's settings are kept under. */
static bool
settings_id(char *id, size_t size)
{
   const launcher_entry *program = &s_programs[menu_selected(&s_menu)];
   if (program->disc >= 0) {
      return wii_config_disc_title_id(s_discs[program->disc].info.id, id, size);
   }
   char path[LAUNCHER_PATH_SIZE * 2u];
   program_path(program, path, sizeof(path));
   return wii_config_title_id(path, id, size);
}

/* Open the settings page, with what the files on the card say now. */
static void
open_settings(void)
{
   static wii_config general;
   static wii_config own;
   static wii_config_warnings warnings;
   char id[WII_CONFIG_TITLE_ID_MAX];
   if (!settings_id(id, sizeof(id))) {
      menu_failed(&s_menu, "This program cannot have settings of its own");
      return;
   }
   (void) vm_config_load(&general, &warnings);
   own = general;
   const vm_config_status status = vm_config_load_title(&own, id, &warnings);
   log_line("settings: %s file=%s warnings=%u", id, vm_config_status_name(status),
            warnings.count);
   menu_settings(&s_menu, &own, &general);
}

static void
save_settings(void)
{
   char id[WII_CONFIG_TITLE_ID_MAX] = "";
   const bool saved =
      settings_id(id, sizeof(id)) &&
      vm_config_save_title(&s_menu.settings, &s_menu.general, id,
                           s_menu.items[s_menu.selected].name);
   log_line("settings: %s %s", id, saved ? "saved" : "NOT SAVED");
   if (!saved) {
      menu_failed(&s_menu, "The settings could not be written to sd:" VM_CONFIG_TITLES_DIR);
   }
}

/* Whether the game on a disc can be read, with the console's keys if it needs
 * them. Told here, since the VM host has no page to say why not. */
static wii_disc_result
check_disc(const char *path)
{
   static uint8_t otp[WII_OTP_SIZE] __attribute__((aligned(0x40)));
   static wii_di di;
   if (!wii_di_init(&di, path)) {
      return WII_DISC_MISSING;
   }
   char dump[LAUNCHER_PATH_SIZE];
   snprintf(dump, sizeof(dump), "%s%s", WHBGetSdCardMountPath(), LAUNCHER_OTP);
   if (di.info.encrypted && console_keys_read(otp, dump)) {
      wii_disc_keys keys;
      wii_disc_keys_from_otp(&keys, otp);
      wii_di_set_keys(&di, &keys);
      wii_wipe(&keys, sizeof(keys));
   }
   wii_wipe(otp, sizeof(otp));
   const wii_disc_result result = wii_di_open_partition(&di, di.info.game);
   wii_di_close(&di); /* and wipes its keys */
   return result;
}

/* Hand the chosen program to the VM host: write the launch request and
 * start vm_test, which comes back here when the program stops. On success
 * ProcUI asks this app to exit; the menu loop keeps running until it does. */
static void
launch_program(const launcher_entry *program)
{
   static char message[MENU_MESSAGE_SIZE];
   static wii_launch_request request;
   memset(&request, 0, sizeof(request));
   const wii_homebrew_app *app = program->app >= 0 ? &s_apps[program->app] : NULL;
   const char *name = s_items[program - s_programs].name;
   program_path(program, request.program, sizeof(request.program));
   if (program->disc >= 0) {
      wii_disc_result result = s_discs[program->disc].result; /* as listed */
      if (result == WII_DISC_OK) {
         result = check_disc(request.program);
      }
      if (result != WII_DISC_OK) {
         snprintf(message, sizeof(message), "%.80s: %s", name, wii_disc_result_text(result));
         log_line("launch: %s", message);
         menu_failed(&s_menu, message);
         return;
      }
   }
   if (app) {
      /* As the Homebrew Channel starts it: its own path, then meta.xml's
       * arguments. */
      char guest_path[WII_HOMEBREW_TEXT * 2u];
      const char *args[WII_LAUNCH_MAX_ARGS];
      const unsigned count = wii_homebrew_argv(app, guest_path, sizeof(guest_path), args);
      for (unsigned i = 0; i < count && i < WII_LAUNCH_MAX_ARGS; i++) {
         snprintf(request.args[i], sizeof(request.args[i]), "%s", args[i]);
      }
      request.arg_count = count < WII_LAUNCH_MAX_ARGS ? count : WII_LAUNCH_MAX_ARGS;
   }
   snprintf(request.return_to, sizeof(request.return_to), "%s", VM_LAUNCH_MENU_BUNDLE);
   log_line("launch: %s (%s, %u arguments)", name, request.program, request.arg_count);

   if (!vm_launch_write(&request)) {
      snprintf(message, sizeof(message), "%.80s: cannot write sd:%s", name, VM_LAUNCH_FILE);
      log_line("launch: %s", message);
      menu_failed(&s_menu, message);
      return;
   }
   char error[128];
   if (!vm_launch_bundle(VM_LAUNCH_VM_BUNDLE, error, sizeof(error))) {
      wii_launch_request unused;
      (void) vm_launch_take(&unused); /* do not leave it for a later vm_test */
      snprintf(message, sizeof(message), "%.80s: %.160s", name, error);
      log_line("launch: %s", message);
      menu_failed(&s_menu, message);
      return;
   }
   write_last(program->location);
   menu_starting(&s_menu);
   log_line("launch: vm_test requested");
}

/* Describe the menu for one screen, in that screen's pixels. */
static void
describe(vm_canvas *canvas, const GX2ColorBuffer *target)
{
   vm_canvas_begin(canvas, &s_font.font, target->surface.width, target->surface.height,
                   MENU_WIDTH, MENU_HEIGHT);
   menu_draw(&s_menu, canvas, &s_images);
}

/* Draw the menu on both screens. WHBGfxBeginRender() waits for the retrace
 * and paces the menu; the GPU is idle after WHBGfxFinishRender(), so the
 * textures and vertices may be written from there on. */
static void
draw_menu(void)
{
   vm_ttf_begin_frame(&s_font);
   describe(&s_drc, WHBGfxGetDRCColourBuffer());
   describe(&s_tv, WHBGfxGetTVColourBuffer());
   s_gx2.glyphs.changed |= s_font.changed;
   s_font.changed = false;

   WHBGfxBeginRender();
   WHBGfxBeginRenderDRC();
   WHBGfxClearColor(0.0f, 0.0f, 0.0f, 1.0f);
   vm_canvas_gx2_draw(&s_gx2, &s_drc);
   WHBGfxFinishRenderDRC();
   WHBGfxBeginRenderTV();
   WHBGfxClearColor(0.0f, 0.0f, 0.0f, 1.0f);
   vm_canvas_gx2_draw(&s_gx2, &s_tv);
   WHBGfxFinishRenderTV();
   WHBGfxFinishRender();

   if (!s_frame_logged) {
      s_frame_logged = true;
      log_line("menu: first frame drawn, tv=%ux%u drc=%ux%u vertices=%u dropped=%u", s_tv.width,
               s_tv.height, s_drc.width, s_drc.height, s_tv.used, s_tv.dropped + s_drc.dropped);
   }
}

/** Wii Remotes the console can pair. */
#define LAUNCHER_REMOTES 4u
/** Samples one poll reads: a remote sends up to 200 a second. */
#define LAUNCHER_REMOTE_SAMPLES 16u

/** A controller's button and what it is in the menu. */
typedef struct button_map
{
   uint32_t button;
   uint32_t action;
} button_map;

static uint32_t
map_buttons(uint32_t buttons, const button_map *map, unsigned count)
{
   uint32_t actions = 0;
   for (unsigned i = 0; i < count; i++) {
      actions |= (buttons & map[i].button) != 0u ? map[i].action : 0u;
   }
   return actions;
}

static void
poll_gamepad(menu_input *input)
{
   static const button_map map[] = {
      { VPAD_BUTTON_UP, MENU_UP },       { VPAD_BUTTON_DOWN, MENU_DOWN },
      { VPAD_BUTTON_LEFT, MENU_LEFT },   { VPAD_BUTTON_RIGHT, MENU_RIGHT },
      { VPAD_BUTTON_A, MENU_ACCEPT },    { VPAD_BUTTON_B, MENU_CANCEL },
      { VPAD_BUTTON_PLUS, MENU_QUICK },  { VPAD_BUTTON_X, MENU_QUICK },
      { VPAD_BUTTON_L, MENU_TAB_LEFT },  { VPAD_BUTTON_R, MENU_TAB_RIGHT },
      { VPAD_BUTTON_Y, MENU_ADD },       { VPAD_BUTTON_MINUS, MENU_ADD },
      { VPAD_BUTTON_ZL, MENU_PAGE_UP },  { VPAD_BUTTON_ZR, MENU_PAGE_DOWN },
   };
   const unsigned map_size = sizeof(map) / sizeof(map[0]);
   /* The state at the last sample; a poll without a new one keeps it. */
   static uint32_t held;
   static uint32_t stick;
   static bool touching;
   static VPADTouchData touch;

   VPADStatus status;
   VPADReadError error = VPAD_READ_SUCCESS;
   memset(&status, 0, sizeof(status));
   if (VPADRead(VPAD_CHAN_0, &status, 1, &error) > 0) {
      const uint32_t direction = menu_stick(status.leftStick.x, status.leftStick.y, stick);
      input->pressed |= map_buttons(status.trigger, map, map_size) | (direction & ~stick);
      stick = direction;
      held = map_buttons(status.hold, map, map_size) | direction;
      touching = status.tpNormal.touched != 0;
      if (touching && status.tpNormal.validity == VPAD_VALID) {
         VPADGetTPCalibratedPointEx(VPAD_CHAN_0, VPAD_TP_1280X720, &touch, &status.tpNormal);
      }
   } else if (error == VPAD_READ_INVALID_CONTROLLER) {
      held = 0;
      stick = 0;
      touching = false;
   }
   input->held |= held;
   input->touching = touching;
   input->touch_x = (float) touch.x;
   input->touch_y = (float) touch.y;
}

/* Every connected Wii Remote, held upright. */
static void
poll_remotes(menu_input *input)
{
   static const button_map map[] = {
      { WPAD_BUTTON_UP, MENU_UP },     { WPAD_BUTTON_DOWN, MENU_DOWN },
      { WPAD_BUTTON_LEFT, MENU_LEFT }, { WPAD_BUTTON_RIGHT, MENU_RIGHT },
      { WPAD_BUTTON_A, MENU_ACCEPT },  { WPAD_BUTTON_B, MENU_CANCEL },
      { WPAD_BUTTON_PLUS, MENU_QUICK }, { WPAD_BUTTON_MINUS, MENU_ADD },
   };
   const unsigned map_size = sizeof(map) / sizeof(map[0]);
   /* Buttons down at the last sample, inverted, so that zero means all: a
    * button held while a remote connects, or since the last program ended,
    * does not count as pressed until it is let go. */
   static uint32_t released[LAUNCHER_REMOTES];
   static uint32_t held[LAUNCHER_REMOTES];
   static KPADStatus samples[LAUNCHER_REMOTE_SAMPLES];

   for (uint32_t channel = 0; channel < LAUNCHER_REMOTES; channel++) {
      WPADExtensionType extension;
      if (WPADProbe((WPADChan) channel, &extension) != WPAD_ERROR_NONE) {
         released[channel] = 0;
         held[channel] = 0;
         continue;
      }
      uint32_t pressed = 0;
      uint32_t count =
         KPADRead((KPADChan) channel, samples, LAUNCHER_REMOTE_SAMPLES);
      while (count-- > 0) { /* the newest sample comes first */
         if (samples[count].error == WPAD_ERROR_NONE) {
            pressed |= samples[count].hold & released[channel];
            held[channel] = samples[count].hold;
            released[channel] = ~samples[count].hold;
         }
      }
      input->pressed |= map_buttons(pressed, map, map_size);
      input->held |= map_buttons(held[channel], map, map_size);
   }
}

/* Menu loop. Returns once ProcUI says the app must end. */
static void
menu_loop(void)
{
   OSTime last = OSGetSystemTime();
   while (WHBProcIsRunning()) {
      if (!s_foreground) { /* the HOME Menu has the screens and MEM1 */
         OSSleepTicks(OSMillisecondsToTicks(10));
         continue;
      }
      menu_input input;
      memset(&input, 0, sizeof(input));
      poll_gamepad(&input);
      poll_remotes(&input);

      const OSTime now = OSGetSystemTime();
      const float seconds = (float) OSTicksToMicroseconds(now - last) / 1000000.0f;
      last = now;
      switch (menu_update(&s_menu, &input, seconds)) {
      case MENU_START:
         launch_program(&s_programs[menu_selected(&s_menu)]);
         break;
      case MENU_RESCAN:
         rescan();
         break;
      case MENU_LIST_WADS:
         list_wads();
         break;
      case MENU_INSTALL:
         choose_install();
         break;
      case MENU_CONFIGURE:
         open_settings();
         break;
      case MENU_SAVE:
         save_settings();
         break;
      case MENU_STOP:
         if (s_install_waits) { /* it has not begun */
            s_install_waits = false;
            menu_failed(&s_menu, wii_wad_result_text(WII_WAD_STOPPED));
         } else {
            wad_installer_cancel(&s_installer);
         }
         break;
      case MENU_NONE:
      default:
         break;
      }
      load_icons();
      load_ratings();
      move_nand();
      follow_installer();
      draw_menu();
   }
}

int
main(void)
{
   WHBProcInit();
   OSInitMutex(&s_nand_mutex);
   menu_init(&s_menu);
   s_menu.version = VM_BUILD_VERSION;

   bool mounted = false;
   if (!WHBMountSdCard()) {
      snprintf(s_menu.status, sizeof(s_menu.status), "Cannot mount the SD card.");
   } else {
      mounted = true;
      log_open();
   }
   log_line("boot: version=%s mounted=%d", VM_BUILD_VERSION, mounted ? 1 : 0);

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
      snprintf(s_nand_file, sizeof(s_nand_file), "%s%s", WHBGetSdCardMountPath(),
               VM_SD_NAND_FILE);
      snprintf(s_nand_folder, sizeof(s_nand_folder), "%s%s", WHBGetSdCardMountPath(),
               VM_SD_NAND_DIR);
      rescan();
      if (!icon_loader_start(&s_loader, s_nand_file, s_nand_folder, &s_nand_mutex)) {
         log_line("boot: no icon thread"); /* the menu shows its own tiles */
      }
      char path[LAUNCHER_PATH_SIZE];
      snprintf(path, sizeof(path), "%s%s", WHBGetSdCardMountPath(), COMPAT_CACHE_FILE);
      if (!compat_loader_start(&s_compat, path)) {
         log_line("boot: no ratings thread");
      }
   }

   KPADInit();
   menu_loop();
   if (s_menu.view == MENU_SETTINGS && s_menu.settings_changed) {
      save_settings(); /* HOME, with the page still open */
   }
   KPADShutdown();
   log_line("exit: Wii Remotes released");
   wad_installer_stop(&s_installer); /* all four before the card goes away */
   log_line("exit: WAD thread ended");
   nand_mover_stop(&s_mover);
   log_line("exit: NAND thread ended");
   compat_loader_stop(&s_compat);
   log_line("exit: ratings thread ended");
   icon_loader_stop(&s_loader);
   log_line("exit: icon thread ended");
   screen_teardown();
   vm_usb_files_unmount();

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
