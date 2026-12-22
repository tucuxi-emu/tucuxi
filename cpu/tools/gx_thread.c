/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L

#include "gx_thread.h"

#include <string.h>

static void *
worker_main(void *arg)
{
   gx_thread *thread = arg;
   for (;;) {
      const bool worked = wii_gpu_worker_step(thread->gpu);
      pthread_mutex_lock(&thread->mutex);
      if (worked) {
         thread->steps++;
         pthread_cond_signal(&thread->progress);
      } else {
         while (!thread->woken && !thread->stop) {
            pthread_cond_wait(&thread->work, &thread->mutex);
         }
         if (!thread->woken && thread->stop) {
            pthread_mutex_unlock(&thread->mutex);
            return NULL;
         }
         /* Cleared before the next step looks at the ring. */
         thread->woken = false;
      }
      pthread_mutex_unlock(&thread->mutex);
   }
}

static void
wake(void *user)
{
   gx_thread *thread = user;
   pthread_mutex_lock(&thread->mutex);
   thread->woken = true;
   pthread_cond_signal(&thread->work);
   pthread_mutex_unlock(&thread->mutex);
}

/* Wait for a step since the last wait. The worker takes every byte handed
 * over before it sleeps, so a caller that still sees work pending is owed
 * one. */
static void
wait_progress(void *user)
{
   gx_thread *thread = user;
   pthread_mutex_lock(&thread->mutex);
   while (thread->steps == thread->seen) {
      pthread_cond_wait(&thread->progress, &thread->mutex);
   }
   thread->seen = thread->steps;
   pthread_mutex_unlock(&thread->mutex);
}

bool
gx_thread_start(gx_thread *thread, wii_gpu *gpu, uint32_t ring_size)
{
   if (ring_size > sizeof(thread->ring)) {
      return false;
   }
   thread->gpu = gpu;
   thread->woken = false;
   thread->stop = false;
   thread->steps = 0;
   thread->seen = 0;
   const wii_gpu_worker_hooks hooks = { wake, wait_progress, thread };
   if (!wii_gpu_worker_attach(gpu, thread->ring, ring_size, thread->staging,
                              sizeof(thread->staging), &hooks)) {
      return false;
   }
   pthread_mutex_init(&thread->mutex, NULL);
   pthread_cond_init(&thread->work, NULL);
   pthread_cond_init(&thread->progress, NULL);
   if (pthread_create(&thread->thread, NULL, worker_main, thread) != 0) {
      wii_gpu_worker_detach(gpu);
      return false;
   }
   return true;
}

void
gx_thread_stop(gx_thread *thread)
{
   wii_gpu_sync(thread->gpu);
   pthread_mutex_lock(&thread->mutex);
   thread->stop = true;
   pthread_cond_signal(&thread->work);
   pthread_mutex_unlock(&thread->mutex);
   pthread_join(thread->thread, NULL);
   wii_gpu_worker_detach(thread->gpu);
}
