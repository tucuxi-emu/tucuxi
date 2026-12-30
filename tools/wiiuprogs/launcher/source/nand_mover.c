/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "nand_mover.h"

#include <stdio.h>
#include <string.h>

#include <coreinit/time.h>

#include "wii/nand.h"

/* Core 0: the menu draws on core 1. */
#define MOVER_CORE OS_THREAD_ATTRIB_AFFINITY_CPU0

static bool
progress(void *ctx, uint32_t clusters)
{
   nand_mover *mover = ctx;
   if (mover->total > 0) {
      const uint32_t percent = clusters < mover->total ? clusters * 100u / mover->total : 100u;
      __atomic_store_n(&mover->percent, percent, __ATOMIC_RELAXED);
   }
   return __atomic_load_n(&mover->stop, __ATOMIC_RELAXED) == 0;
}

static int
mover_main(int argc, void *argv)
{
   (void) argc;
   static wii_nand folder;
   nand_mover *mover = argv;
   const OSTime start = OSGetSystemTime();
   uint32_t inodes = 0;
   if (wii_nand_init(&folder, mover->folder)) {
      (void) wii_nand_get_usage(&folder, "/", &mover->total, &inodes);
   }
   mover->result = wii_nand_move_in(mover->file, mover->folder, progress, mover);
   mover->seconds = (uint32_t) OSTicksToSeconds(OSGetSystemTime() - start);
   __atomic_store_n(&mover->state,
                    mover->result == WII_FS_OK ? NAND_MOVER_DONE : NAND_MOVER_FAILED,
                    __ATOMIC_RELEASE);
   return 0;
}

bool
nand_mover_start(nand_mover *mover, const char *file, const char *folder)
{
   memset(mover, 0, sizeof(*mover));
   snprintf(mover->file, sizeof(mover->file), "%s", file);
   snprintf(mover->folder, sizeof(mover->folder), "%s", folder);
   if (!OSCreateThread(&mover->thread, mover_main, 1, (char *) mover,
                       mover->stack + sizeof(mover->stack), sizeof(mover->stack),
                       OSGetThreadPriority(OSGetCurrentThread()) + 1,
                       (OSThreadAttributes) MOVER_CORE)) {
      return false;
   }
   OSSetThreadName(&mover->thread, "tucuxi nand");
   mover->state = NAND_MOVER_MOVING;
   mover->started = true;
   OSResumeThread(&mover->thread);
   return true;
}

nand_mover_state
nand_mover_poll(nand_mover *mover, uint32_t *percent)
{
   *percent = __atomic_load_n(&mover->percent, __ATOMIC_RELAXED);
   return (nand_mover_state) __atomic_load_n(&mover->state, __ATOMIC_ACQUIRE);
}

void
nand_mover_stop(nand_mover *mover)
{
   if (!mover->started) {
      return;
   }
   __atomic_store_n(&mover->stop, 1u, __ATOMIC_RELAXED);
   int result = 0;
   OSJoinThread(&mover->thread, &result);
   mover->started = false;
}
