/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/runner.h"

#include <string.h>

#include <coreinit/time.h>

/* Never let the guest's clock run ahead of real time. Idle skipping
 * (wii_cpu_set_idle) can move it a whole field at once, so a guest with
 * little to do would otherwise run its frames, timers and input polling
 * faster than the wall clock. A guest that falls more than this far behind
 * (it has more work than the CPU can run in real time) is not made to catch
 * up: the anchor moves, so a later idle stretch does not sprint. */
#define PACE_MAX_BEHIND_US 50000

static void
pace(vm_runner *runner, const wii_cpu *cpu)
{
   const OSTime now = OSGetSystemTime();
   /* The 60.75 MHz timebase: µs = ticks / 60.75 = ticks * 4 / 243. */
   const int64_t guest_us = (int64_t) ((cpu->tb - runner->pace_tb) * 4u / 243u);
   const int64_t wall_us = (int64_t) OSTicksToMicroseconds(now - runner->pace_time);
   const int64_t ahead_us = guest_us - wall_us;
   if (ahead_us > 1000) {
      OSSleepTicks(OSMicrosecondsToTicks(ahead_us));
      runner->pace_sleep += OSGetSystemTime() - now;
   } else if (ahead_us < -PACE_MAX_BEHIND_US) {
      runner->pace_time = now - OSMicrosecondsToTicks(PACE_MAX_BEHIND_US);
      runner->pace_tb = cpu->tb;
   }
}

/** Lowest application thread priority (0 is the highest). */
#define VM_RUNNER_LOWEST_PRIORITY 31

static int
guest_main(int argc, void *argv)
{
   (void) argc;
   vm_runner *runner = argv;
   vm_machine *machine = runner->machine;
   vm_display *display = runner->display;

   vm_perf perf;
   vm_perf_start(&perf, &machine->cpu);
   runner->pace_time = OSGetSystemTime();
   runner->pace_tb = machine->cpu.tb;
   wii_halt_reason reason;
   do {
      const OSTime frame_start = OSGetSystemTime();
      reason = vm_display_run_frame(display, machine, &perf);
      runner->frame_time += OSGetSystemTime() - frame_start;
      char rate[96];
      if (runner->interval &&
          vm_perf_interval(&perf, &machine->cpu, wii_gpu_frames(&display->gpu),
                           __atomic_load_n(&display->presented, __ATOMIC_ACQUIRE), rate,
                           sizeof(rate))) {
         const OSTime callback_start = OSGetSystemTime();
         runner->interval(runner->ctx, rate);
         runner->callback_time += OSGetSystemTime() - callback_start;
      }
      /* Waits for a free slot when the display is behind. */
      wii_profile_enter(&machine->cpu.mark, WII_PROFILE_PUBLISH);
      vm_display_publish(display, &runner->stop);
      wii_profile_enter(&machine->cpu.mark, WII_PROFILE_WAIT);
      pace(runner, &machine->cpu);
      wii_profile_enter(&machine->cpu.mark, WII_PROFILE_OTHER);
   } while (reason == WII_HALT_STEP_LIMIT && display->executed < runner->max_steps &&
            !__atomic_load_n(&runner->stop, __ATOMIC_ACQUIRE));

   perf.refreshes = __atomic_load_n(&display->presented, __ATOMIC_ACQUIRE);
   if (runner->done) {
      runner->done(runner->ctx, reason, &perf);
   }
   __atomic_store_n(&runner->reason, (uint32_t) reason, __ATOMIC_RELEASE);
   __atomic_store_n(&runner->running, 0u, __ATOMIC_RELEASE);
   return 0;
}

bool
vm_runner_start(vm_runner *runner, vm_machine *machine, vm_display *display, unsigned core,
                uint64_t max_steps, vm_runner_interval_fn interval, vm_runner_done_fn done,
                void *ctx)
{
   if (core > 2u) {
      return false;
   }
   memset(&runner->thread, 0, sizeof(runner->thread));
   runner->machine = machine;
   runner->display = display;
   runner->max_steps = max_steps;
   runner->interval = interval;
   runner->done = done;
   runner->ctx = ctx;
   runner->reason = WII_HALT_NONE;
   runner->stop = 0;
   runner->running = 1;
   runner->started = false;
   runner->callback_time = 0;
   runner->frame_time = 0;
   runner->pace_sleep = 0;

   /* One step below the caller (a larger number). With the recompiler the
    * guest must run on the codegen core, core 1, which is also the main
    * thread's; at equal priority a guest slower than real time never sleeps
    * and the main thread, which reads the GamePad (HOME), runs ProcUI and
    * presents, only got the CPU when the scheduler switched to it. Lower,
    * the guest takes whatever time the main thread leaves. */
   int priority = OSGetThreadPriority(OSGetCurrentThread()) + 1;
   if (priority > VM_RUNNER_LOWEST_PRIORITY) {
      priority = VM_RUNNER_LOWEST_PRIORITY;
   }
   if (!OSCreateThread(&runner->thread, guest_main, 1, runner,
                       runner->stack + sizeof(runner->stack), sizeof(runner->stack), priority,
                       (OSThreadAttributes) (OS_THREAD_ATTRIB_AFFINITY_CPU0 << core))) {
      runner->running = 0;
      return false;
   }
   OSSetThreadName(&runner->thread, "tucuxi guest");
   runner->started = true;
   OSResumeThread(&runner->thread);
   return true;
}

bool
vm_runner_running(const vm_runner *runner)
{
   return __atomic_load_n(&runner->running, __ATOMIC_ACQUIRE) != 0;
}

wii_halt_reason
vm_runner_reason(const vm_runner *runner)
{
   return (wii_halt_reason) __atomic_load_n(&runner->reason, __ATOMIC_ACQUIRE);
}

void
vm_runner_stop(vm_runner *runner)
{
   __atomic_store_n(&runner->stop, 1u, __ATOMIC_RELEASE);
}

void
vm_runner_join(vm_runner *runner)
{
   if (!runner->started) {
      return;
   }
   vm_runner_stop(runner);
   int result = 0;
   OSJoinThread(&runner->thread, &result);
   runner->started = false;
}
