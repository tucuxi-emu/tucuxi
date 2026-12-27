/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * file_manager: a small file manager for the Wii's SD card. This file is the
 * Wii's side of it: the video console, the Wii Remote and the card. The
 * screens are in app.c and the file operations in files.c.
 *
 * It keeps to what Tucuxi has been tested with: libogc's text console, its
 * Wii Remote library and libfat. On the Wii U it stands in for the larger
 * file managers until one of those runs (issue 133).
 */

#include <fat.h>
#include <gccore.h>
#include <ogc/lwp_watchdog.h>
#include <sdcard/wiisd_io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wiiuse/wpad.h>

#include "app.h"

#define PAIR_RETRY_SECONDS 10u
/* A margin for televisions that cut off the edges; the console is two columns
 * and a row larger than the picture, so that it never wraps or scrolls. */
#define MARGIN 32
#define REPEAT_DELAY 24u
#define REPEAT_EVERY 4u

static fm_app s_app;
static fm_cell s_shown[FM_ROWS][FM_COLUMNS];
static volatile bool s_reset;     /* the console's Reset button */
static volatile bool s_power_off; /* its Power button, or the remote's */
static u32 s_worked; /* when the picture was last updated during work */

static const struct
{
   u32 wpad;
   unsigned button;
} k_buttons[] = {
   { WPAD_BUTTON_UP, FM_UP },     { WPAD_BUTTON_DOWN, FM_DOWN },
   { WPAD_BUTTON_LEFT, FM_LEFT }, { WPAD_BUTTON_RIGHT, FM_RIGHT },
   { WPAD_BUTTON_A, FM_A },       { WPAD_BUTTON_B, FM_B },
   { WPAD_BUTTON_PLUS, FM_PLUS }, { WPAD_BUTTON_HOME, FM_HOME },
};

static void
on_reset(u32 irq, void *ctx)
{
   (void) irq;
   (void) ctx;
   s_reset = true;
}

static void
on_power(void)
{
   s_power_off = true;
}

static void
on_remote_power(s32 channel)
{
   (void) channel;
   s_power_off = true;
}

static unsigned
translate(u32 held)
{
   unsigned buttons = 0;

   for (size_t i = 0; i < sizeof(k_buttons) / sizeof(k_buttons[0]); i++) {
      if (held & k_buttons[i].wpad) {
         buttons |= k_buttons[i].button;
      }
   }
   return buttons;
}

/* Print the cells that changed. */
static void
show(fm_app *app)
{
   fm_app_draw(app);
   for (int row = 0; row < FM_ROWS; row++) {
      int next = -1; /* the column the cursor is at */
      const fm_cell *last = NULL;

      for (int column = 0; column < FM_COLUMNS; column++) {
         const fm_cell *cell = &app->cells[row][column];
         if (memcmp(cell, &s_shown[row][column], sizeof(*cell)) == 0) {
            continue;
         }
         if (next != column) {
            printf("\x1b[%d;%dH", row + 1, column + 1);
         }
         if (!last || last->colour != cell->colour ||
             last->background != cell->background) {
            printf("\x1b[%d;%dm", 90 + cell->colour, 40 + cell->background);
         }
         putchar(cell->character);
         s_shown[row][column] = *cell;
         last = cell;
         next = column + 1;
      }
   }
   fflush(stdout);
}

/* During a long operation: show it a few times a second, stop it on B, and
 * when the console is to be reset or switched off. */
static bool
working(void *ctx, fm_app *app)
{
   (void) ctx;
   const u32 now = gettick();

   if (s_reset || s_power_off) {
      return false;
   }
   if (diff_msec(s_worked, now) < 200) {
      return true;
   }
   s_worked = now;
   show(app);
   WPAD_ScanPads();
   return (WPAD_ButtonsHeld(0) & WPAD_BUTTON_B) == 0;
}

int
main(void)
{
   VIDEO_Init();
   GXRModeObj *mode = VIDEO_GetPreferredMode(NULL);
   void *xfb = MEM_K0_TO_K1(SYS_AllocateFramebuffer(mode));
   VIDEO_ClearFrameBuffer(mode, xfb, COLOR_BLACK);
   /* libogc takes the left and top margins off the size it is given. */
   console_init(xfb, MARGIN, MARGIN, mode->fbWidth - MARGIN,
                mode->xfbHeight - MARGIN, mode->fbWidth * VI_DISPLAY_PIX_SZ);
   VIDEO_Configure(mode);
   VIDEO_SetNextFramebuffer(xfb);
   VIDEO_SetBlack(false);
   VIDEO_Flush();
   VIDEO_WaitVSync();
   if (mode->viTVMode & VI_NON_INTERLACE) {
      VIDEO_WaitVSync();
   }

   printf("\x1b[2J");
   for (int row = 0; row < FM_ROWS; row++) {
      for (int column = 0; column < FM_COLUMNS; column++) {
         const fm_cell blank = { ' ', FM_WHITE, FM_BLACK };
         s_shown[row][column] = blank;
      }
   }
   WPAD_Init();
   /* Leave the card in order however the program is ended. */
   SYS_SetResetCallback(on_reset);
   SYS_SetPowerCallback(on_power);
   WPAD_SetPowerButtonCallback(on_remote_power);

   const bool mounted = fatMountSimple("sd", &__io_wiisd);
   if (mounted) {
      fm_app_init(&s_app, "sd:/");
      s_app.working = working;
   } else {
      printf("\x1b[3;1HNo SD card was found. Press HOME to leave.");
      fflush(stdout);
   }

   const unsigned rate = (mode->viTVMode >> 2) == VI_PAL ? 50u : 60u;
   unsigned pair_wait = 0;
   unsigned held_before = 0;
   unsigned held_frames = 0;
   while (!s_app.quit && !s_reset && !s_power_off) {
      /* Look for a remote, and again every few seconds until there is one. */
      u32 type = 0;
      const bool connected = WPAD_Probe(0, &type) == WPAD_ERR_NONE;
      if (connected) {
         pair_wait = 0;
      } else if (WPAD_GetStatus() == WPAD_STATE_ENABLED) {
         if (pair_wait == 0) {
            WPAD_StartPairing();
            pair_wait = PAIR_RETRY_SECONDS * rate;
         }
         pair_wait--;
      }

      WPAD_ScanPads();
      const unsigned held = connected ? translate(WPAD_ButtonsHeld(0)) : 0;
      unsigned pressed = held & ~held_before;
      held_frames = held != 0 && held == held_before ? held_frames + 1u : 0;
      if (held_frames >= REPEAT_DELAY &&
          (held_frames - REPEAT_DELAY) % REPEAT_EVERY == 0) {
         pressed |= held & (FM_UP | FM_DOWN | FM_LEFT | FM_RIGHT);
      }
      held_before = held;

      if (pressed != 0) {
         if (mounted) {
            fm_app_press(&s_app, pressed);
         } else {
            s_app.quit = (pressed & FM_HOME) != 0;
         }
      }
      if (mounted) {
         static bool drawn;
         if (pressed != 0 || !drawn) {
            show(&s_app);
            drawn = true;
         }
      }
      VIDEO_WaitVSync();
   }

   if (mounted) {
      fm_app_free(&s_app);
      fatUnmount("sd");
   }
   if (s_power_off) {
      SYS_ResetSystem(SYS_POWEROFF, 0, 0);
   }
   printf("\x1b[2J");
   return 0;
}
