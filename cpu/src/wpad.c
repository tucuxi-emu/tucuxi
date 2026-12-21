/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/wpad.h"

#include <stdlib.h>
#include <string.h>

static bool
valid_slot(const wii_wpad *wpad, unsigned slot)
{
   return wpad != NULL && slot < WII_WPAD_MAX_SLOTS;
}

static void
touch(wii_wpad_slot *slot)
{
   slot->sequence++;
}

void
wii_wpad_init(wii_wpad *wpad)
{
   if (!wpad) {
      return;
   }
   memset(wpad, 0, sizeof(*wpad));
   for (unsigned slot = 0; slot < WII_WPAD_MAX_SLOTS; slot++) {
      wpad->slots[slot].battery = -1;
   }
}

bool
wii_wpad_set_connected(wii_wpad *wpad, unsigned slot, bool connected)
{
   if (!valid_slot(wpad, slot)) {
      return false;
   }

   wii_wpad_slot *state = &wpad->slots[slot];
   if (state->connected == connected) {
      return true;
   }

   state->connected = connected;
   if (connected) {
      state->buttons = 0;
      state->last_buttons = 0;
      state->accel[0] = 0;
      state->accel[1] = 0;
      state->accel[2] = 0;
      state->ir_valid = false;
      state->ir[0] = 0;
      state->ir[1] = 0;
      state->extension = WII_WPAD_EXT_NONE;
      state->extension_buttons = 0;
      state->battery = -1;
   } else {
      state->buttons = 0;
      state->last_buttons = 0;
      state->ir_valid = false;
      state->extension = WII_WPAD_EXT_NONE;
      state->extension_buttons = 0;
   }
   touch(state);
   return true;
}

bool
wii_wpad_set_buttons(wii_wpad *wpad, unsigned slot, uint32_t buttons)
{
   if (!valid_slot(wpad, slot) || !wpad->slots[slot].connected) {
      return false;
   }

   wii_wpad_slot *state = &wpad->slots[slot];
   if (state->buttons != buttons) {
      state->buttons = buttons;
      touch(state);
   }
   return true;
}

bool
wii_wpad_set_accel(wii_wpad *wpad, unsigned slot,
                   int16_t x, int16_t y, int16_t z)
{
   if (!valid_slot(wpad, slot) || !wpad->slots[slot].connected) {
      return false;
   }

   wii_wpad_slot *state = &wpad->slots[slot];
   if (state->accel[0] != x || state->accel[1] != y || state->accel[2] != z) {
      state->accel[0] = x;
      state->accel[1] = y;
      state->accel[2] = z;
      touch(state);
   }
   return true;
}

bool
wii_wpad_set_ir(wii_wpad *wpad, unsigned slot, bool valid,
                int16_t x, int16_t y)
{
   if (!valid_slot(wpad, slot) || !wpad->slots[slot].connected) {
      return false;
   }

   wii_wpad_slot *state = &wpad->slots[slot];
   if (state->ir_valid != valid || state->ir[0] != x || state->ir[1] != y) {
      state->ir_valid = valid;
      state->ir[0] = x;
      state->ir[1] = y;
      touch(state);
   }
   return true;
}

bool
wii_wpad_set_extension(wii_wpad *wpad, unsigned slot,
                       wii_wpad_extension extension, uint32_t buttons)
{
   if (!valid_slot(wpad, slot) || !wpad->slots[slot].connected ||
       extension > WII_WPAD_EXT_CLASSIC) {
      return false;
   }

   wii_wpad_slot *state = &wpad->slots[slot];
   if (state->extension != extension || state->extension_buttons != buttons) {
      state->extension = extension;
      state->extension_buttons = buttons;
      touch(state);
   }
   return true;
}

bool
wii_wpad_set_battery(wii_wpad *wpad, unsigned slot, int8_t percent)
{
   if (!valid_slot(wpad, slot) || !wpad->slots[slot].connected ||
       percent < -1 || percent > 100) {
      return false;
   }

   wii_wpad_slot *state = &wpad->slots[slot];
   if (state->battery != percent) {
      state->battery = percent;
      touch(state);
   }
   return true;
}

bool
wii_wpad_read(wii_wpad *wpad, unsigned slot, wii_wpad_report *report)
{
   if (!valid_slot(wpad, slot) || !report) {
      return false;
   }

   wii_wpad_slot *state = &wpad->slots[slot];
   memset(report, 0, sizeof(*report));
   report->connected = state->connected;
   report->sequence = state->sequence;
   if (!state->connected) {
      state->last_buttons = 0;
      return true;
   }

   report->buttons = state->buttons;
   report->buttons_down = state->buttons & ~state->last_buttons;
   report->buttons_up = state->last_buttons & ~state->buttons;
   state->last_buttons = state->buttons;
   report->accel[0] = state->accel[0];
   report->accel[1] = state->accel[1];
   report->accel[2] = state->accel[2];
   report->ir_valid = state->ir_valid;
   report->ir[0] = state->ir[0];
   report->ir[1] = state->ir[1];
   report->extension = state->extension;
   report->extension_buttons = state->extension_buttons;
   report->battery = state->battery;
   return true;
}

bool
wii_wpad_schedule_parse(wii_wpad_schedule *schedule, const char *text)
{
   if (!schedule || !text) {
      return false;
   }
   memset(schedule, 0, sizeof(*schedule));
   while (*text) {
      char *end = NULL;
      if (schedule->count >= WII_WPAD_SCHEDULE_MAX || *text == '-' || *text == '@') {
         return false;
      }
      const unsigned long long buttons = strtoull(text, &end, 16);
      if (end == text || *end != '@' || buttons > 0xFFFFFFFFull) {
         return false;
      }
      text = end + 1;
      if (*text < '0' || *text > '9') {
         return false;
      }
      const unsigned long long at = strtoull(text, &end, 10);
      if (schedule->count > 0 && at < schedule->entry[schedule->count - 1].at) {
         return false;
      }
      schedule->entry[schedule->count].buttons = (uint32_t)buttons;
      schedule->entry[schedule->count].at = at;
      schedule->count++;
      text = end;
      if (*text == ',') {
         text++;
         if (!*text) {
            return false;
         }
      } else if (*text) {
         return false;
      }
   }
   return schedule->count > 0;
}

bool
wii_wpad_schedule_apply(wii_wpad_schedule *schedule, wii_wpad *wpad,
                        unsigned slot, uint64_t instructions)
{
   bool applied = false;
   while (schedule && schedule->next < schedule->count &&
          schedule->entry[schedule->next].at <= instructions) {
      applied |= wii_wpad_set_buttons(wpad, slot, schedule->entry[schedule->next].buttons);
      schedule->next++;
   }
   return applied;
}

bool
wii_home_button_update(wii_home_button *home, bool down, uint64_t now_ms, bool *guest_home)
{
   bool stop = false;
   if (home) {
      if (down && !home->down) {
         home->down = true;
         home->held = false;
         home->pressed_at = now_ms;
      } else if (down && !home->held && now_ms - home->pressed_at >= WII_HOME_HOLD_MS) {
         home->held = true;
         stop = true;
      } else if (!down && home->down) {
         home->down = false;
         if (!home->held) {
            home->pulse_until = now_ms + WII_HOME_PULSE_MS;
         }
      }
   }
   if (guest_home) {
      *guest_home = home && now_ms < home->pulse_until;
   }
   return stop;
}
