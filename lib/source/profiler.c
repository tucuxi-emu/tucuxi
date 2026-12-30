/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/profiler.h"

#include <string.h>

#include <coreinit/time.h>

/** @brief Low word of a counter another core updates; one aligned load. */
static uint32_t
low_word(const uint64_t *counter)
{
   return ((const volatile uint32_t *) counter)[1];
}

static uint32_t
count(const volatile uint32_t *counter)
{
   return counter ? *counter : 0;
}

static int
profiler_main(int argc, void *argv)
{
   (void) argc;
   vm_profiler *profiler = argv;
   const wii_cpu *cpu = profiler->cpu;
   uint32_t random = 0x2545F491u;
   uint32_t instructions = low_word(&cpu->instructions);
   uint32_t ticks = low_word(&cpu->tb);
   uint32_t pictures = count(profiler->counters.pictures);
   uint32_t vertices = count(profiler->counters.vertices);
   uint32_t gpu_us = count(profiler->counters.gpu_us);
   uint32_t drawn = count(profiler->counters.drawn);
   OSTime start = OSGetSystemTime();
   bool running = true;

   while (running) {
      random ^= random << 13;
      random ^= random >> 17;
      random ^= random << 5;
      OSSleepTicks(OSMicrosecondsToTicks(700u + random % 601u));
      running = !__atomic_load_n(&profiler->stop, __ATOMIC_ACQUIRE);
      if (running) {
         if (count(profiler->counters.drawing)) {
            wii_profile_add(&profiler->profile, WII_PROFILE_DRAW, 0);
         } else {
            /* A phase that changed between the loads may be paired with the
             * next one's detail: read again, once. */
            uint32_t phase = cpu->mark.phase;
            uint32_t detail = cpu->mark.detail;
            if (cpu->mark.phase != phase) {
               phase = cpu->mark.phase;
               detail = cpu->mark.detail;
            }
            wii_profile_add(&profiler->profile, phase, detail);
         }
      }
      const OSTime now = OSGetSystemTime();
      if (!running || now - start >= (OSTime) OSSecondsToTicks(VM_PROFILER_WINDOW_SECONDS)) {
         const uint32_t next_instructions = low_word(&cpu->instructions);
         const uint32_t next_ticks = low_word(&cpu->tb);
         const uint32_t next_pictures = count(profiler->counters.pictures);
         const uint32_t next_vertices = count(profiler->counters.vertices);
         const uint32_t next_gpu_us = count(profiler->counters.gpu_us);
         const uint32_t next_drawn = count(profiler->counters.drawn);
         wii_profile_end_window(&profiler->profile, next_instructions - instructions,
                                next_ticks - ticks,
                                (uint32_t) OSTicksToMicroseconds(now - start),
                                next_pictures - pictures, next_vertices - vertices,
                                next_gpu_us - gpu_us, next_drawn - drawn);
         instructions = next_instructions;
         ticks = next_ticks;
         pictures = next_pictures;
         vertices = next_vertices;
         gpu_us = next_gpu_us;
         drawn = next_drawn;
         start = now;
      }
   }
   return 0;
}

bool
vm_profiler_start(vm_profiler *profiler, const wii_cpu *cpu,
                  const vm_profiler_counters *counters, unsigned core, int priority)
{
   if (!profiler || !cpu || !counters || core > 2u) {
      return false;
   }
   memset(&profiler->thread, 0, sizeof(profiler->thread));
   wii_profile_init(&profiler->profile);
   profiler->cpu = cpu;
   profiler->counters = *counters;
   profiler->stop = 0;
   profiler->started = OSCreateThread(
      &profiler->thread, profiler_main, 1, profiler, profiler->stack + sizeof(profiler->stack),
      sizeof(profiler->stack), priority,
      (OSThreadAttributes) (OS_THREAD_ATTRIB_AFFINITY_CPU0 << core));
   if (profiler->started) {
      OSSetThreadName(&profiler->thread, "tucuxi profiler");
      OSResumeThread(&profiler->thread);
   }
   return profiler->started;
}

void
vm_profiler_stop(vm_profiler *profiler)
{
   if (!profiler || !profiler->started) {
      return;
   }
   int result = 0;
   __atomic_store_n(&profiler->stop, 1u, __ATOMIC_RELEASE);
   OSJoinThread(&profiler->thread, &result);
   profiler->started = false;
}
