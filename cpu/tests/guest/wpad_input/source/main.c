/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * WPAD vIOS probe.
 *
 * Opens the host VM's /dev/wpad test transport, polls one Wii Remote slot and
 * stores the returned report at 0x80001000. This is a VM probe, not a real
 * Bluetooth HCI implementation; see docs/phase3.md for the transport scope.
 */

#include <gccore.h>
#include <ogc/ios.h>

#define WPAD_IOCTL_READ 0x01u

typedef struct wpad_wire_report
{
   u32 buttons;
   s16 accel[3];
   s16 ir[2];
   u16 extension_buttons;
   u8 connected;
   u8 ir_valid;
   u8 extension;
   s8 battery;
   u32 sequence;
   u32 buttons_down;
   u32 buttons_up;
} wpad_wire_report;

int
main(void)
{
   const s32 fd = IOS_Open("/dev/wpad", 0);
   wpad_wire_report report;
   for (u32 i = 0; i < sizeof(report); i++) {
      ((u8 *) &report)[i] = 0;
   }

   s32 result = -1;
   if (fd >= 0) {
      result = IOS_Ioctl(fd, WPAD_IOCTL_READ, NULL, 0,
                         &report, sizeof(report));
      IOS_Close(fd);
   }

   volatile u32 *out = (volatile u32 *) 0x80001000;
   out[0] = (u32) fd;
   out[1] = (u32) result;
   out[2] = report.buttons;
   out[3] = report.buttons_down;
   out[4] = (u32) (s32) report.accel[0];
   out[5] = (u32) (s32) report.accel[1];
   out[6] = (u32) (s32) report.accel[2];
   out[7] = report.connected;
   out[8] = report.sequence;

   /* The host and Wii U runners end the run at an sc with the exit marker
    * in r0 (WII_SC_EXIT_MARKER, "TUCX"); any other sc is a system call. */
   __asm__ volatile("lis 0, 0x5455\n\tori 0, 0, 0x4358\n\tsc" : : : "r0", "memory");

   for (;;) {
   }
   return 0;
}
