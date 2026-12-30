/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/profile.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "wii/recomp.h"

static const char *const k_names[WII_PROFILE_PHASES] = {
   "other", "native", "helper", "memory", "dispatch", "interpret",
   "compile", "devices", "gx", "publish", "wait", "draw",
};

/** @brief Append formatted text, keeping @p out terminated. */
static size_t
append(char *out, size_t size, size_t used, const char *fmt, ...)
{
   va_list args;

   if (used + 1u >= size) {
      return used;
   }
   va_start(args, fmt);
   const int written = vsnprintf(out + used, size - used, fmt, args);
   va_end(args);
   if (written < 0) {
      return used;
   }
   return (size_t) written < size - used ? used + (size_t) written : size - 1u;
}

void
wii_profile_init(wii_profile *profile)
{
   memset(profile, 0, sizeof(*profile));
}

void
wii_profile_add(wii_profile *profile, uint32_t phase, uint32_t detail)
{
   uint32_t key = detail;

   if (phase >= WII_PROFILE_PHASES) {
      phase = WII_PROFILE_OTHER;
   }
   profile->samples[phase]++;
   profile->current.samples[phase]++;
   if (phase == WII_PROFILE_HELPER) {
      key = wii_recomp_op_key(detail);
   } else if (phase != WII_PROFILE_NATIVE && phase != WII_PROFILE_MEMORY) {
      return;
   }

   uint32_t index = ((key ^ (phase << 28)) * 0x9E3779B1u) >> 18;
   for (unsigned probe = 0; probe < 64u; probe++) {
      wii_profile_slot *slot = &profile->slots[index];

      if (slot->count == 0) {
         slot->phase = phase;
         slot->key = key;
         slot->detail = detail;
      }
      if (slot->phase == phase && slot->key == key) {
         slot->count++;
         return;
      }
      index = (index + 1u) & (WII_PROFILE_SLOTS - 1u);
   }
   profile->dropped++;
}

void
wii_profile_end_window(wii_profile *profile, uint32_t instructions,
                       uint32_t ticks, uint32_t wall_us, uint32_t pictures,
                       uint32_t vertices, uint32_t gpu_us, uint32_t drawn)
{
   profile->current.instructions = instructions;
   profile->current.ticks = ticks;
   profile->current.wall_us = wall_us;
   profile->current.pictures = pictures;
   profile->current.vertices = vertices;
   profile->current.gpu_us = gpu_us;
   profile->current.drawn = drawn;
   if (profile->window_count < WII_PROFILE_WINDOWS) {
      profile->windows[profile->window_count++] = profile->current;
   }
   memset(&profile->current, 0, sizeof(profile->current));
}

/** @brief Append each phase's share of @p samples, leaving out empty ones. */
static size_t
append_shares(char *out, size_t size, size_t used, const uint32_t *samples)
{
   uint64_t total = 0;

   for (unsigned i = 0; i < WII_PROFILE_PHASES; i++) {
      total += samples[i];
   }
   for (unsigned i = 0; i < WII_PROFILE_PHASES; i++) {
      if (samples[i] != 0) {
         const unsigned share = (unsigned) (samples[i] * 1000ull / total);
         used = append(out, size, used, " %s=%u.%u%%", k_names[i],
                       share / 10u, share % 10u);
      }
   }
   return append(out, size, used, "\n");
}

/** @brief Append the commonest details of @p phase, as shares of all samples. */
static size_t
append_details(const wii_profile *profile, uint32_t phase, unsigned top,
               uint64_t total, char *out, size_t size, size_t used)
{
   uint32_t last_count = UINT32_MAX;
   uint32_t last_index = 0;

   used = append(out, size, used, "profile_%s", k_names[phase]);
   for (unsigned n = 0; n < top; n++) {
      const wii_profile_slot *best = NULL;
      uint32_t best_index = 0;

      /* The next in order of count, then of position. */
      for (uint32_t i = 0; i < WII_PROFILE_SLOTS; i++) {
         const wii_profile_slot *slot = &profile->slots[i];

         if (slot->count == 0 || slot->phase != phase ||
             slot->count > last_count ||
             (slot->count == last_count && i <= last_index)) {
            continue;
         }
         if (!best || slot->count > best->count) {
            best = slot;
            best_index = i;
         }
      }
      if (!best) {
         break;
      }
      last_count = best->count;
      last_index = best_index;
      const unsigned share = (unsigned) (best->count * 10000ull / total);
      if (phase == WII_PROFILE_HELPER) {
         used = append(out, size, used, " %s", wii_recomp_name(best->detail));
      } else {
         used = append(out, size, used, " %08X", (unsigned) best->key);
      }
      used = append(out, size, used, "=%u.%02u%%", share / 100u, share % 100u);
   }
   return append(out, size, used, "\n");
}

size_t
wii_profile_report(const wii_profile *profile, unsigned top, char *out,
                   size_t size)
{
   uint64_t total = 0;
   uint32_t start_s = 0;
   uint64_t start_us = 0;
   size_t used = 0;

   if (size == 0) {
      return 0;
   }
   out[0] = '\0';
   if (top > 32u) {
      top = 32u;
   }
   for (unsigned i = 0; i < WII_PROFILE_PHASES; i++) {
      total += profile->samples[i];
   }
   used = append(out, size, used, "profile samples=%llu dropped=%u\n",
                 (unsigned long long) total, (unsigned) profile->dropped);
   if (total == 0) {
      return used;
   }
   used = append(out, size, used, "profile_total");
   used = append_shares(out, size, used, profile->samples);
   used = append_details(profile, WII_PROFILE_HELPER, top, total, out, size, used);
   used = append_details(profile, WII_PROFILE_MEMORY, top, total, out, size, used);
   used = append_details(profile, WII_PROFILE_NATIVE, top, total, out, size, used);
   for (unsigned i = 0; i < profile->window_count; i++) {
      const wii_profile_window *window = &profile->windows[i];
      const uint32_t us = window->wall_us ? window->wall_us : 1u;
      /* us = ticks * 4 / 243 */
      const unsigned speed = (unsigned) (window->ticks * 400ull / 243u / us);
      const unsigned mips = (unsigned) (window->instructions * 10ull / us);

      start_s = (uint32_t) (start_us / 1000000u);
      used = append(out, size, used, "window at_s=%u ms=%u pictures=%u vertices=%u speed=%u%% mips=%u.%u",
                    (unsigned) start_s, (unsigned) (window->wall_us / 1000u),
                    (unsigned) window->pictures, (unsigned) window->vertices, speed, mips / 10u,
                    mips % 10u);
      if (window->drawn != 0) {
         const unsigned gpu = window->gpu_us / window->drawn / 100u;
         used = append(out, size, used, " gpu_ms=%u.%u", gpu / 10u, gpu % 10u);
      }
      used = append_shares(out, size, used, window->samples);
      start_us += window->wall_us;
   }
   return used;
}
