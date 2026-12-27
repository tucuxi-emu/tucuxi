/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/gx_worker.h"

#include <string.h>

static int
gx_worker_main(int argc, void *argv)
{
   (void) argc;
   vm_gx_worker *worker = argv;

   for (;;) {
      const OSTime start = OSGetSystemTime();
      if (wii_gpu_worker_step(worker->gpu)) {
         worker->busy += OSGetSystemTime() - start;
         OSSignalEvent(&worker->progress);
         continue;
      }
      if (__atomic_load_n(&worker->stop, __ATOMIC_ACQUIRE)) {
         return 0;
      }
      /* Auto reset, and a signal with nobody waiting stays: a hand-over
       * between the step and here is not missed. */
      OSWaitEvent(&worker->work);
   }
}

static void
wake(void *user)
{
   vm_gx_worker *worker = user;
   const OSTime start = OSGetSystemTime();
   OSSignalEvent(&worker->work);
   worker->waking += OSGetSystemTime() - start;
}

static void
wait_progress(void *user)
{
   vm_gx_worker *worker = user;
   const uint32_t phase = worker->mark->phase;

   wii_profile_enter(worker->mark, WII_PROFILE_WAIT);
   OSWaitEvent(&worker->progress);
   worker->mark->phase = phase;
}

bool
vm_gx_worker_start(vm_gx_worker *worker, wii_gpu *gpu, wii_profile_mark *mark, unsigned core)
{
   if (!worker || !gpu || !mark || core > 2u || worker->started) {
      return false;
   }
   memset(&worker->thread, 0, sizeof(worker->thread));
   OSInitEvent(&worker->work, FALSE, OS_EVENT_MODE_AUTO);
   OSInitEvent(&worker->progress, FALSE, OS_EVENT_MODE_AUTO);
   worker->gpu = gpu;
   worker->mark = mark;
   worker->stop = 0;
   worker->core = core;
   worker->busy = 0;
   worker->waking = 0;

   const wii_gpu_worker_hooks hooks = { wake, wait_progress, worker };
   if (!wii_gpu_worker_attach(gpu, worker->ring, sizeof(worker->ring), worker->staging,
                              sizeof(worker->staging), &hooks)) {
      return false;
   }
   if (!OSCreateThread(&worker->thread, gx_worker_main, 1, worker,
                       worker->stack + sizeof(worker->stack), sizeof(worker->stack),
                       OSGetThreadPriority(OSGetCurrentThread()),
                       (OSThreadAttributes) (OS_THREAD_ATTRIB_AFFINITY_CPU0 << core))) {
      wii_gpu_worker_detach(gpu);
      return false;
   }
   OSSetThreadName(&worker->thread, "tucuxi gx");
   worker->started = true;
   worker->ran = true;
   OSResumeThread(&worker->thread);
   return true;
}

void
vm_gx_worker_stop(vm_gx_worker *worker)
{
   if (!worker || !worker->started) {
      return;
   }
   wii_gpu_sync(worker->gpu);
   __atomic_store_n(&worker->stop, 1u, __ATOMIC_RELEASE);
   OSSignalEvent(&worker->work);
   int result = 0;
   OSJoinThread(&worker->thread, &result);
   wii_gpu_worker_detach(worker->gpu);
   worker->started = false;
}
