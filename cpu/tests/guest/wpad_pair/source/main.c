/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * libogc WPAD pairing fixture.
 *
 * Brings up libogc's WPAD stack, waits for it to reach WPAD_STATE_ENABLED,
 * asks it to pair (WPAD_StartPairing drives an HCI inquiry, a remote name
 * request and a page), then polls slot 0 until a controller connects.
 *
 * Results are stored at 0x80001000 for run_guest to dump:
 *   [0] WPAD_Init result          [1] WPAD_GetStatus after the wait
 *   [2] WPAD_StartPairing result  [3] WPAD_Probe result
 *   [4] controller type           [5] data_present
 *   [6] held buttons              [7] accelerometer X
 * 0 is success; 0xEEEEEEEE means the step never completed.
 */

#include <gccore.h>
#include <wiiuse/wpad.h>

#define NOT_DONE 0xEEEEEEEEu
#define WAIT_SPINS 20000000u
#define PROBE_SPINS 40000000u

int
main(void)
{
   volatile u32 *out = (volatile u32 *) 0x80001000;
   for (u32 i = 0; i < 8; i++) {
      out[i] = NOT_DONE;
   }

   out[0] = (u32) WPAD_Init();

   /* WPAD_Init is asynchronous: wait for the Bluetooth bring-up to finish. */
   for (u32 spin = 0; spin < WAIT_SPINS && WPAD_GetStatus() != WPAD_STATE_ENABLED; spin++) {
   }
   out[1] = (u32) WPAD_GetStatus();

   if ((s32) out[1] == WPAD_STATE_ENABLED) {
      out[2] = (u32) WPAD_StartPairing();

      u32 type = 0;
      s32 probe = WPAD_ERR_NO_CONTROLLER;
      for (u32 spin = 0; spin < PROBE_SPINS; spin++) {
         probe = WPAD_Probe(0, &type);
         if (probe == WPAD_ERR_NONE) {
            break;
         }
      }
      out[3] = (u32) probe;
      out[4] = type;

      /* The link is up before the HIDP handshake finishes; scan until the
       * first data report arrives. */
      for (u32 spin = 0; spin < WAIT_SPINS; spin++) {
         WPAD_ScanPads();
         WPADData *data = WPAD_Data(0);
         if (data && data->data_present) {
            out[5] = data->data_present;
            out[6] = data->btns_h;
            out[7] = (u32) (s32) data->accel.x;
            break;
         }
      }
   }

   /* The host and Wii U runners end the run at an sc with the exit marker
    * in r0 (WII_SC_EXIT_MARKER, "TUCX"); any other sc is a system call. */
   __asm__ volatile("lis 0, 0x5455\n\tori 0, 0, 0x4358\n\tsc" : : : "r0", "memory");

   for (;;) {
   }
   return 0;
}
