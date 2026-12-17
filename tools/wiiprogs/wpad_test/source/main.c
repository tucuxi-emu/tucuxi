/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * wpad_test: shows, on screen, exactly which Wii Remote buttons the guest
 * sees. It brings up libogc's WPAD stack, pairs with the first remote it
 * finds (Tucuxi's default SYSCONF lists no paired remote, so the guest must
 * ask), then every retrace draws:
 *
 *   - the WPAD stack's state and each slot's connection;
 *   - one box per slot 0 button, lit while held, with a count of presses;
 *   - the raw held mask and the last button pressed.
 *
 * The counts make a short tap visible after it is released. It never exits:
 * HOME is shown like any other button.
 *
 * Only what changed is redrawn (the clock once a second), so the guest spends
 * most of each frame idle, as a game waiting for the retrace does. That keeps
 * the measured input latency about input, not about console text drawing.
 */

#include <gccore.h>
#include <stdio.h>
#include <wiiuse/wpad.h>

#define LEFT 3
#define BUTTON_ROW 12
#define PAIR_RETRY_SECONDS 10u

static void *s_xfb;
static GXRModeObj *s_mode;

typedef struct button
{
   u32 mask;
   const char *name;
   unsigned presses;
   int shown; /* -1 before the first draw, then whether it was shown held */
   unsigned shown_presses;
} button;

static button s_buttons[] = {
   { WPAD_BUTTON_UP, "UP", 0, -1, 0 },       { WPAD_BUTTON_DOWN, "DOWN", 0, -1, 0 },
   { WPAD_BUTTON_LEFT, "LEFT", 0, -1, 0 },   { WPAD_BUTTON_RIGHT, "RIGHT", 0, -1, 0 },
   { WPAD_BUTTON_A, "A", 0, -1, 0 },         { WPAD_BUTTON_B, "B", 0, -1, 0 },
   { WPAD_BUTTON_1, "1", 0, -1, 0 },         { WPAD_BUTTON_2, "2", 0, -1, 0 },
   { WPAD_BUTTON_PLUS, "+", 0, -1, 0 },      { WPAD_BUTTON_MINUS, "-", 0, -1, 0 },
   { WPAD_BUTTON_HOME, "HOME", 0, -1, 0 },
};
#define BUTTON_COUNT (sizeof(s_buttons) / sizeof(s_buttons[0]))

/* ANSI: move to (row, column), both 1-based in libogc's console. */
static void
move_to(int row, int column)
{
   printf("\x1b[%d;%dH", row, column);
}

static void
colour(int foreground)
{
   printf("\x1b[%dm", 30 + foreground);
}

static void
clear_line(void)
{
   printf("\x1b[K");
}

static const char *
state_name(s32 state)
{
   switch (state) {
   case WPAD_STATE_DISABLED:
      return "disabled";
   case WPAD_STATE_ENABLING:
      return "starting";
   case WPAD_STATE_ENABLED:
      return "ready";
   default:
      return "unknown";
   }
}

static void
draw_static(void)
{
   printf("\x1b[2J");
   move_to(2, LEFT);
   colour(6);
   printf("Tucuxi WPAD test");
   colour(7);
   move_to(3, LEFT);
   printf("Press buttons on Wii Remote 1 (on Tucuxi: the GamePad).");
   move_to(BUTTON_ROW - 1, LEFT);
   colour(3);
   printf("Wii Remote 1 buttons          held   presses");
   colour(7);
}

static void
draw_status(unsigned frame, unsigned rate, bool pairing)
{
   static unsigned shown_seconds = ~0u;
   static s32 shown_state = -1;
   static int shown_pairing = -1;
   static int shown_slots[4] = { -1, -1, -1, -1 };

   const s32 state = WPAD_GetStatus();
   if (frame / rate != shown_seconds || state != shown_state ||
       (int) pairing != shown_pairing) {
      shown_seconds = frame / rate;
      shown_state = state;
      shown_pairing = pairing;
      move_to(5, LEFT);
      printf("Running: %4us   WPAD: %-8s %s", shown_seconds, state_name(state),
             pairing ? "(searching for remotes)" : "");
      clear_line();
   }

   for (int chan = 0; chan < 4; chan++) {
      u32 type = 0;
      const bool connected = WPAD_Probe(chan, &type) == WPAD_ERR_NONE;
      if ((int) connected == shown_slots[chan]) {
         continue;
      }
      shown_slots[chan] = connected;
      move_to(7 + chan, LEFT);
      printf("Slot %d: ", chan + 1);
      colour(connected ? 2 : 1);
      printf("%s", connected ? "connected" : "not connected");
      colour(7);
      clear_line();
   }
}

static void
draw_buttons(u32 held, u32 down, const char **last)
{
   static u32 shown_held = ~0u;
   static const char *shown_last;

   for (unsigned i = 0; i < BUTTON_COUNT; i++) {
      button *b = &s_buttons[i];
      if (down & b->mask) {
         b->presses++;
         *last = b->name;
      }
      const bool on = (held & b->mask) != 0;
      if ((int) on == b->shown && b->presses == b->shown_presses) {
         continue;
      }
      b->shown = on;
      b->shown_presses = b->presses;
      move_to(BUTTON_ROW + (int) i, LEFT);
      printf("  %-6s ", b->name);
      colour(on ? 2 : 7);
      printf("%s", on ? "[########]" : "[        ]");
      colour(7);
      printf("    %s   %5u", on ? "YES" : " no", b->presses);
   }
   if (held == shown_held && *last == shown_last) {
      return;
   }
   shown_held = held;
   shown_last = *last;
   move_to(BUTTON_ROW + (int) BUTTON_COUNT + 1, LEFT);
   printf("Held mask: 0x%08X   Last pressed: %-6s", (unsigned) held, *last);
   clear_line();
}

int
main(int argc, char **argv)
{
   (void) argc;
   (void) argv;

   VIDEO_Init();
   s_mode = VIDEO_GetPreferredMode(NULL);
   s_xfb = MEM_K0_TO_K1(SYS_AllocateFramebuffer(s_mode));
   console_init(s_xfb, 20, 20, s_mode->fbWidth, s_mode->xfbHeight,
                s_mode->fbWidth * VI_DISPLAY_PIX_SZ);
   VIDEO_Configure(s_mode);
   VIDEO_SetNextFramebuffer(s_xfb);
   VIDEO_SetBlack(false);
   VIDEO_Flush();
   VIDEO_WaitVSync();
   if (s_mode->viTVMode & VI_NON_INTERLACE) {
      VIDEO_WaitVSync();
   }

   draw_static();
   WPAD_Init();

   const unsigned rate = (s_mode->viTVMode >> 2) == VI_PAL ? 50u : 60u;
   const char *last = "-";
   unsigned frame = 0;
   unsigned pair_frame = 0;
   bool pairing = false;
   for (;;) {
      /* Pair once WPAD is up, and again every few seconds while slot 1
       * stays empty. */
      u32 type = 0;
      const bool connected = WPAD_Probe(0, &type) == WPAD_ERR_NONE;
      if (connected) {
         pairing = false;
      } else if (WPAD_GetStatus() == WPAD_STATE_ENABLED &&
                 (!pairing || frame - pair_frame >= PAIR_RETRY_SECONDS * rate)) {
         WPAD_StartPairing();
         pairing = true;
         pair_frame = frame;
      }

      WPAD_ScanPads();
      draw_status(frame, rate, pairing);
      draw_buttons(connected ? WPAD_ButtonsHeld(0) : 0, connected ? WPAD_ButtonsDown(0) : 0,
                   &last);
      fflush(stdout);

      VIDEO_WaitVSync();
      frame++;
   }
   return 0;
}
