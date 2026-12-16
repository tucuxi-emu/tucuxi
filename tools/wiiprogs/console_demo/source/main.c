/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * console_demo: a libogc console program that shows Tucuxi running Wii
 * homebrew. It prints through libogc's framebuffer console and updates a
 * frame counter, a clock and a bouncing marker every retrace, so a still
 * picture and a running program look different. It needs no input and
 * never exits.
 */

#include <gccore.h>
#include <stdio.h>
#include <stdlib.h>

#define BOX_LEFT 2
#define BOX_WIDTH 56
#define BOX_ROW 14

static void *s_xfb;
static GXRModeObj *s_mode;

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
draw_static(void)
{
   printf("\x1b[2J");
   move_to(3, BOX_LEFT + 1);
   colour(6);
   printf("Tucuxi console demo");
   colour(7);
   move_to(5, BOX_LEFT + 1);
   printf("This is an unmodified libogc program for the Wii.");
   move_to(6, BOX_LEFT + 1);
   printf("Its text is drawn into the Wii's framebuffer and");
   move_to(7, BOX_LEFT + 1);
   printf("scanned out by Tucuxi's video interface.");
   move_to(9, BOX_LEFT + 1);
   printf("TV mode: %ux%u, %s", s_mode->fbWidth, s_mode->xfbHeight,
          (s_mode->viTVMode & VI_NON_INTERLACE) ? "progressive" : "interlaced");
   move_to(BOX_ROW - 1, BOX_LEFT + 1);
   colour(3);
   for (int i = 0; i < BOX_WIDTH; i++) {
      putchar('-');
   }
   move_to(BOX_ROW + 1, BOX_LEFT + 1);
   for (int i = 0; i < BOX_WIDTH; i++) {
      putchar('-');
   }
   colour(7);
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

   unsigned frame = 0;
   int position = 0;
   int direction = 1;
   for (;;) {
      const unsigned rate = (s_mode->viTVMode >> 2) == VI_PAL ? 50u : 60u;
      const unsigned seconds = frame / rate;

      move_to(11, BOX_LEFT + 1);
      printf("Frames: %8u   Time: %02u:%02u", frame, seconds / 60u, seconds % 60u);

      move_to(BOX_ROW, BOX_LEFT + 1 + position);
      putchar(' ');
      position += direction;
      if (position <= 0 || position >= BOX_WIDTH - 1) {
         direction = -direction;
      }
      move_to(BOX_ROW, BOX_LEFT + 1 + position);
      colour(2 + (int) ((frame / 30u) % 5u));
      putchar('*');
      colour(7);
      fflush(stdout);

      VIDEO_WaitVSync();
      frame++;
   }
   return 0;
}
