/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/wpad.h"

#include <math.h>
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
      state->accel[2] = WII_WPAD_ACCEL_1G;
      state->ir_valid = false;
      state->ir[0] = 0;
      state->ir[1] = 0;
      memset(state->dots, 0, sizeof(state->dots));
      state->extension = WII_WPAD_EXT_NONE;
      state->extension_buttons = 0;
      state->battery = -1;
   } else {
      state->buttons = 0;
      state->last_buttons = 0;
      state->ir_valid = false;
      memset(state->dots, 0, sizeof(state->dots));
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

static bool
same_dot(const wii_wpad_ir_dot *a, const wii_wpad_ir_dot *b)
{
   return a->visible == b->visible && a->x == b->x && a->y == b->y && a->size == b->size;
}

bool
wii_wpad_set_ir_dots(wii_wpad *wpad, unsigned slot,
                     const wii_wpad_ir_dot dots[WII_WPAD_IR_DOTS])
{
   if (!valid_slot(wpad, slot) || !wpad->slots[slot].connected || !dots) {
      return false;
   }

   wii_wpad_slot *state = &wpad->slots[slot];
   bool changed = false;
   int first = -1;
   for (int i = 0; i < WII_WPAD_IR_DOTS; i++) {
      wii_wpad_ir_dot dot = {0};
      if (dots[i].visible && dots[i].x < WII_WPAD_IR_WIDTH &&
          dots[i].y < WII_WPAD_IR_HEIGHT) {
         dot.visible = true;
         dot.x = dots[i].x;
         dot.y = dots[i].y;
         dot.size = dots[i].size & 0x0Fu;
         first = first < 0 ? i : first;
      }
      if (!same_dot(&state->dots[i], &dot)) {
         state->dots[i] = dot;
         changed = true;
      }
   }
   state->ir_valid = first >= 0;
   state->ir[0] = first >= 0 ? (int16_t) state->dots[first].x : 0;
   state->ir[1] = first >= 0 ? (int16_t) state->dots[first].y : 0;
   if (changed) {
      touch(state);
   }
   return true;
}

/* A typical dot from a sensor bar a few metres away. */
#define DOT_SIZE 3u

bool
wii_wpad_set_ir(wii_wpad *wpad, unsigned slot, bool valid,
                int16_t x, int16_t y)
{
   wii_wpad_ir_dot dots[WII_WPAD_IR_DOTS] = {{0}};
   if (valid && x >= 0 && y >= 0) {
      dots[0].visible = true;
      dots[0].x = (uint16_t) x;
      dots[0].y = (uint16_t) y;
      dots[0].size = DOT_SIZE;
   }
   return wii_wpad_set_ir_dots(wpad, slot, dots);
}

/* What libogc expects the camera to see on a 4:3 screen with the sensor bar
 * above it, as the default SYSCONF says (IPL.AR and BT.BAR): how far the bar
 * moves across the view from one edge of the screen to the other, and how far
 * from the middle it is when the remote points at the screen's middle. */
#define POINTER_SPAN_X 560.0f
#define POINTER_SPAN_Y 420.0f
#define POINTER_BAR_ABOVE 110.0f
#define POINTER_BAR_WIDTH 200.0f /* between the bar's two ends */

bool
wii_wpad_set_pointer(wii_wpad *wpad, unsigned slot, bool visible, float x, float y)
{
   if (!valid_slot(wpad, slot) || !wpad->slots[slot].connected) {
      return false;
   }
   wii_wpad_ir_dot dots[WII_WPAD_IR_DOTS] = {{0}};
   if (visible) {
      const wii_wpad_slot *state = &wpad->slots[slot];
      const float centre_x = (WII_WPAD_IR_WIDTH - 1) * 0.5f;
      const float centre_y = (WII_WPAD_IR_HEIGHT - 1) * 0.5f;
      /* The camera's x falls as the remote turns right, and its y grows as
       * the remote turns down (see wii_wpad_ir_dot). */
      const float bar_x = (0.5f - x) * POINTER_SPAN_X;
      const float bar_y = (y - 0.5f) * POINTER_SPAN_Y + POINTER_BAR_ABOVE;
      const float roll = atan2f((float) state->accel[0], (float) state->accel[2]);
      const float c = cosf(roll);
      const float s = sinf(roll);
      for (int i = 0; i < 2; i++) {
         const float dx = bar_x + (i ? 0.5f : -0.5f) * POINTER_BAR_WIDTH;
         const float px = centre_x + dx * c - bar_y * s;
         const float py = centre_y + dx * s + bar_y * c;
         if (px >= 0.0f && px <= (float) (WII_WPAD_IR_WIDTH - 1) && py >= 0.0f &&
             py <= (float) (WII_WPAD_IR_HEIGHT - 1)) {
            dots[i].visible = true;
            dots[i].x = (uint16_t) (px + 0.5f);
            dots[i].y = (uint16_t) (py + 0.5f);
            dots[i].size = DOT_SIZE;
         }
      }
   }
   return wii_wpad_set_ir_dots(wpad, slot, dots);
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
      if (state->extension != extension) {
         state->stick[0] = 0;
         state->stick[1] = 0;
         state->extension_accel[0] = 0;
         state->extension_accel[1] = 0;
         state->extension_accel[2] = WII_WPAD_NUNCHUK_ACCEL_1G;
      }
      state->extension = extension;
      state->extension_buttons = buttons;
      touch(state);
   }
   return true;
}

bool
wii_wpad_set_nunchuk(wii_wpad *wpad, unsigned slot, const wii_wpad_nunchuk *nunchuk)
{
   if (!nunchuk ||
       !wii_wpad_set_extension(wpad, slot, WII_WPAD_EXT_NUNCHUK, nunchuk->buttons)) {
      return false;
   }

   wii_wpad_slot *state = &wpad->slots[slot];
   if (memcmp(state->stick, nunchuk->stick, sizeof(state->stick)) != 0 ||
       memcmp(state->extension_accel, nunchuk->accel, sizeof(state->extension_accel)) != 0) {
      memcpy(state->stick, nunchuk->stick, sizeof(state->stick));
      memcpy(state->extension_accel, nunchuk->accel, sizeof(state->extension_accel));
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
