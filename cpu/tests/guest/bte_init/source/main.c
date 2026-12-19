/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * libbte controller bring-up fixture.
 *
 * Runs libogc's own Bluetooth host stack against the VM's emulated dongle
 * (/dev/usb/oh1/57e/305), in the order WPAD_Init uses: BTE_Init, InitCore,
 * ApplyPatch, InitSub, then ReadStoredLinkKey. WPAD_Init itself also needs
 * SYSCONF through /dev/fs, so this fixture drives BTE directly.
 *
 * Results are stored at 0x80001000 for run_guest to dump:
 *   [0] InitCore result     [1] ApplyPatch result
 *   [2] InitSub result      [3] ReadStoredLinkKey result
 * 0 is success for [0]-[2]. ReadStoredLinkKey reports the number of keys
 * read instead: 1, the virtual remote run_guest pairs with the controller.
 * 0xEEEEEEEE means the callback never arrived.
 */

#include <gccore.h>
#include <bte/bte.h>

#define NOT_DONE 0xEEEEEEEEu
#define WAIT_SPINS 20000000u

static volatile s32 s_result;
static volatile u32 s_done;

static s32
finished(s32 result, void *userdata)
{
   (void) userdata;
   s_result = result;
   s_done = 1;
   return 0;
}

/* Wait for the BTE callback, which runs from the IPC interrupt. */
static u32
wait_result(void)
{
   for (u32 spin = 0; !s_done && spin < WAIT_SPINS; spin++) {
   }
   return s_done ? (u32) s_result : NOT_DONE;
}

static void
arm(void)
{
   s_done = 0;
   s_result = -1;
}

int
main(void)
{
   static struct linkkey_info keys[16];
   volatile u32 *out = (volatile u32 *) 0x80001000;

   for (u32 i = 0; i < 4; i++) {
      out[i] = NOT_DONE;
   }

   BTE_Init();

   arm();
   if (BTE_InitCore(finished) >= 0) {
      out[0] = wait_result();
   }

   if (out[0] == 0) {
      arm();
      if (BTE_ApplyPatch(finished) >= 0) {
         out[1] = wait_result();
      }
   }

   if (out[1] == 0) {
      arm();
      if (BTE_InitSub(finished) >= 0) {
         out[2] = wait_result();
      }
   }

   if (out[2] == 0) {
      arm();
      if (BTE_ReadStoredLinkKey(keys, 16, finished) >= 0) {
         out[3] = wait_result();
      }
   }

   /* The host and Wii U runners end the run at an sc with the exit marker
    * in r0 (WII_SC_EXIT_MARKER, "TUCX"); any other sc is a system call. */
   __asm__ volatile("lis 0, 0x5455\n\tori 0, 0, 0x4358\n\tsc" : : : "r0", "memory");

   for (;;) {
   }
   return 0;
}
