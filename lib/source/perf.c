/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/perf.h"

#include <stdio.h>
#include <string.h>

void
vm_perf_start(vm_perf *perf, const wii_cpu *cpu)
{
   memset(perf, 0, sizeof(*perf));
   perf->start = OSGetSystemTime();
   perf->first_instruction = cpu->instructions;
   perf->log_at = perf->start + OSSecondsToTicks(2);
   perf->log_wall = perf->start;
   perf->log_instructions = cpu->instructions;
}

/* Millions of instructions per second over `ticks`, times 100. */
static uint32_t
mips_x100(uint64_t instructions, OSTime ticks)
{
   const uint64_t us = (uint64_t) OSTicksToMicroseconds(ticks);
   return us ? (uint32_t) (instructions * 100u / us) : 0;
}

void
vm_perf_summary(const vm_perf *perf, const wii_cpu *cpu, uint32_t frames, char *out,
                size_t size)
{
   const OSTime wall = OSGetSystemTime() - perf->start;
   const uint64_t instructions = cpu->instructions - perf->first_instruction;
   const uint64_t wall_us = (uint64_t) OSTicksToMicroseconds(wall);
   const uint64_t guest_us = (uint64_t) OSTicksToMicroseconds(perf->guest);
   const uint32_t mips = mips_x100(instructions, perf->guest);
   const uint32_t fps = wall_us ? (uint32_t) ((uint64_t) frames * 100000000u / wall_us) : 0;
   const uint32_t busy = wall_us ? (uint32_t) (guest_us * 10000u / wall_us) : 0;
   const uint32_t per_frame = frames ? (uint32_t) (instructions / frames) : 0;
   snprintf(out, size,
            "perf instructions=%llu guest_ms=%llu wall_ms=%llu mips=%u.%02u "
            "guest_fps=%u.%02u instructions_per_frame=%u interpreter_busy=%u.%02u%% "
            "refreshes=%u\n",
            (unsigned long long) instructions, (unsigned long long) (guest_us / 1000u),
            (unsigned long long) (wall_us / 1000u), mips / 100u, mips % 100u, fps / 100u,
            fps % 100u, per_frame, busy / 100u, busy % 100u, perf->refreshes);
}

bool
vm_perf_interval(vm_perf *perf, const wii_cpu *cpu, uint32_t frames, char *out,
                 size_t size)
{
   const OSTime now = OSGetSystemTime();
   if (now < perf->log_at) {
      return false;
   }
   const uint32_t mips = mips_x100(cpu->instructions - perf->log_instructions,
                                   perf->guest - perf->log_guest);
   const uint64_t wall_us = (uint64_t) OSTicksToMicroseconds(now - perf->log_wall);
   const uint32_t fps =
      wall_us ? (uint32_t) ((uint64_t) (frames - perf->log_frames) * 100000000u / wall_us) : 0;
   snprintf(out, size, "mips=%u.%02u guest_fps=%u.%02u frames=%u", mips / 100u, mips % 100u,
            fps / 100u, fps % 100u, frames);
   perf->log_at = now + OSSecondsToTicks(2);
   perf->log_instructions = cpu->instructions;
   perf->log_guest = perf->guest;
   perf->log_frames = frames;
   perf->log_wall = now;
   return true;
}
