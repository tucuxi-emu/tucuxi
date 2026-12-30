/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "menu.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "menu_layout.h"

/* Seconds a direction is held before it repeats, and between repeats. */
#define REPEAT_FIRST 0.40f
#define REPEAT_NEXT 0.11f
/* Units a finger may move and still tap. */
#define TAP_SLOP 14.0f
/* How quickly things settle: the share left after a second is e^-rate. */
#define SETTLE_RATE 16.0f
/* Rows moved by a page. */
#define PAGE_ROWS 5u

static bool
inside(const vm_area *area, float x, float y)
{
   return x >= area->x && x < area->x + area->width && y >= area->y &&
          y < area->y + area->height;
}

static float
clamp(float value, float low, float high)
{
   return value < low ? low : value > high ? high : value;
}

/* Move towards a target, quickly at first; the same at any frame rate. */
static float
settle(float value, float target, float seconds)
{
   const float next = target + (value - target) * expf(-SETTLE_RATE * seconds);
   return fabsf(next - target) < 0.25f ? target : next;
}

static float
scroll_most(const menu *menu)
{
   const float height =
      (float) menu->count * menu_row_step(menu->tab) - MENU_ROW_GAP +
      2.0f * MENU_LIST_MARGIN;
   return height > menu_list_area.height ? height - menu_list_area.height : 0.0f;
}

static float
details_scroll_most(const menu *menu)
{
   const float height = (float) menu->line_count * MENU_LINE_STEP;
   return height > menu_description.height ? height - menu_description.height : 0.0f;
}

/* Scroll as little as shows the selected row and part of its neighbours. */
static void
show_selected(menu *menu)
{
   const float peek = menu_row_step(menu->tab) * 0.5f;
   const float top = (float) menu->selected * menu_row_step(menu->tab);
   const float bottom = top + menu_row_height(menu->tab) + 2.0f * MENU_LIST_MARGIN;
   if (menu->scroll_target > top - peek) {
      menu->scroll_target = top - peek;
   }
   if (menu->scroll_target < bottom + peek - menu_list_area.height) {
      menu->scroll_target = bottom + peek - menu_list_area.height;
   }
   menu->scroll_target = clamp(menu->scroll_target, 0.0f, scroll_most(menu));
}

void
menu_init(menu *menu)
{
   memset(menu, 0, sizeof(*menu));
}

uint32_t
menu_selected(const menu *menu)
{
   return menu->selected < menu->count ? menu->tabs[menu->tab].first + menu->selected
                                       : menu->total;
}

/* List a tab's items, at the place where it was left. */
static void
show_tab(menu *menu, menu_tab tab)
{
   const menu_tab_state *state = &menu->tabs[tab];
   menu->tab = tab;
   menu->items = state->count > 0 ? menu->all + state->first : menu->all;
   menu->count = state->count;
   menu->selected = state->selected;
   menu->scroll_target = state->scroll;
   show_selected(menu);
   menu->scroll = menu->scroll_target;
   menu->highlight = (float) menu->selected * menu_row_step(menu->tab);
}

static void
leave_tab(menu *menu)
{
   menu->tabs[menu->tab].selected = menu->selected;
   menu->tabs[menu->tab].scroll = menu->scroll_target;
}

static void
change_tab(menu *menu, menu_tab tab)
{
   if (tab != menu->tab) {
      leave_tab(menu);
      show_tab(menu, tab);
      menu->message[0] = '\0';
   }
}

/* The tab at the top that belongs to what is shown. */
static menu_tab
tab_at_top(const menu *menu)
{
   return menu->tab == MENU_PAGE_WADS ? MENU_TAB_NAND : menu->tab;
}

void
menu_set_items(menu *menu, const menu_item *items, uint32_t count, const char *location)
{
   const bool opened = menu->all != NULL;
   leave_tab(menu);
   menu->all = items;
   menu->total = count;
   menu_tab tab = menu->tab;
   uint32_t next = 0;
   uint32_t in_tabs = 0;
   for (unsigned t = 0; t < MENU_LISTS; t++) {
      menu_tab_state *state = &menu->tabs[t];
      state->first = next;
      while (next < count && items[next].tab == (menu_tab) t) {
         if (location && strcmp(items[next].location, location) == 0) {
            tab = (menu_tab) t;
            state->selected = next - state->first;
            location = NULL;
         }
         next++;
      }
      state->count = next - state->first;
      in_tabs += t < MENU_TABS ? state->count : 0u;
      if (state->selected >= state->count) {
         state->selected = state->count > 0 ? state->count - 1u : 0;
      }
   }
   while (!opened && menu->tabs[tab].count == 0 && in_tabs > 0) {
      tab = (menu_tab) ((tab + 1u) % MENU_TABS);
   }
   menu->view = MENU_LIST;
   menu->details_shown = 0.0f;
   menu->lines_of = NULL;
   menu->line_count = 0;
   menu->touching = false;
   show_tab(menu, tab);
   menu->tab_highlight = (float) tab_at_top(menu) * MENU_TAB_STEP;
}

void
menu_items_changed(menu *menu)
{
   menu->lines_of = NULL; /* wrap the description again */
}

void
menu_starting(menu *menu)
{
   menu->view = MENU_STARTING;
   menu->message[0] = '\0';
}

void
menu_failed(menu *menu, const char *message)
{
   menu->view = MENU_LIST;
   menu->message_good = false;
   snprintf(menu->message, sizeof(menu->message), "%s", message);
}

void
menu_installing(menu *menu)
{
   menu->view = MENU_INSTALLING;
   menu->message[0] = '\0';
   menu->percent = 0;
   menu->stopping = false;
}

void
menu_installed(menu *menu, const char *message)
{
   menu_failed(menu, message);
   change_tab(menu, MENU_TAB_NAND);
   menu->message_good = true;
   snprintf(menu->message, sizeof(menu->message), "%s", message);
}

uint32_t
menu_stick(float x, float y, uint32_t previous)
{
   const bool vertical = fabsf(y) >= fabsf(x);
   const float value = vertical ? y : x;
   const uint32_t direction = vertical ? (y > 0.0f ? MENU_UP : MENU_DOWN)
                                       : (x > 0.0f ? MENU_RIGHT : MENU_LEFT);
   const float least = (previous & direction) != 0u ? 0.4f : 0.6f;
   return fabsf(value) >= least ? direction : 0u;
}

void
menu_visible_rows(const menu *menu, uint32_t *first, uint32_t *end)
{
   const float top = (menu->scroll - MENU_LIST_MARGIN - menu_row_height(menu->tab)) / menu_row_step(menu->tab);
   const float bottom = (menu->scroll - MENU_LIST_MARGIN + menu_list_area.height) / menu_row_step(menu->tab);
   *first = top > 0.0f ? (uint32_t) top : 0u;
   *end = bottom > 0.0f ? (uint32_t) bottom + 1u : 0u;
   if (*end > menu->count) {
      *end = menu->count;
   }
   if (*first > *end) {
      *first = *end;
   }
}

uint32_t
menu_next_icon(const menu *menu, const bool *tried)
{
   uint32_t first;
   uint32_t end;
   menu_visible_rows(menu, &first, &end);
   first += menu->tabs[menu->tab].first;
   /* From the first row on the screen to the end, then from the start. */
   for (uint32_t i = 0; i < menu->total; i++) {
      const uint32_t index = (first + i) % menu->total;
      if ((menu->all[index].app || menu->all[index].channel) && !tried[index]) {
         return index;
      }
   }
   return menu->total;
}

static float
settings_scroll_most(void)
{
   const float whole = menu_setting_top(wii_config_keys() - 1u) + MENU_SETTING_STEP;
   return whole > menu_settings_area.height ? whole - menu_settings_area.height : 0.0f;
}

/* Scroll so that the selected setting is on the page, with its heading. */
static void
show_setting(menu *menu)
{
   const float top = menu_setting_top(menu->setting);
   const float above = wii_config_heading(menu->setting) ? top - MENU_SETTING_STEP : top;
   if (menu->settings_scroll_target > above) {
      menu->settings_scroll_target = above;
   }
   if (menu->settings_scroll_target < top + MENU_SETTING_STEP - menu_settings_area.height) {
      menu->settings_scroll_target = top + MENU_SETTING_STEP - menu_settings_area.height;
   }
   menu->settings_scroll_target =
      clamp(menu->settings_scroll_target, 0.0f, settings_scroll_most());
}

void
menu_settings(menu *menu, const wii_config *settings, const wii_config *general)
{
   menu->view = MENU_SETTINGS;
   menu->settings = *settings;
   menu->general = *general;
   menu->settings_changed = false;
   menu->setting = 0;
   menu->settings_scroll = 0.0f;
   menu->settings_scroll_target = 0.0f;
}

static menu_target
settings_hit(const menu *menu, float x, float y)
{
   menu_target target = { MENU_TARGET_NONE, 0 };
   if (!inside(&menu_panel, x, y)) {
      target.kind = MENU_TARGET_OUTSIDE;
      return target;
   }
   if (!inside(&menu_settings_area, x, y)) {
      return target;
   }
   const float at = y - menu_settings_area.y + menu->settings_scroll;
   for (uint32_t key = 0; key < wii_config_keys(); key++) {
      const float top = menu_setting_top(key);
      if (at >= top && at < top + MENU_SETTING_STEP) {
         const float end = MENU_VALUE_LEFT + MENU_VALUE_WIDTH;
         target.index = key;
         target.kind = x >= MENU_VALUE_LEFT && x < MENU_VALUE_LEFT + MENU_ARROW_WIDTH
                          ? MENU_TARGET_LESS
                       : x >= end - MENU_ARROW_WIDTH && x < end ? MENU_TARGET_MORE
                                                                : MENU_TARGET_SETTING;
      }
   }
   return target;
}

static void
change_setting(menu *menu, bool forward)
{
   wii_config_step(&menu->settings, menu->setting, forward);
   menu->settings_changed = true;
}

/* Back to the details; the caller writes what changed. */
static menu_event
leave_settings(menu *menu)
{
   menu->view = MENU_DETAILS;
   const bool changed = menu->settings_changed;
   menu->settings_changed = false;
   return changed ? MENU_SAVE : MENU_NONE;
}

menu_target
menu_hit(const menu *menu, float x, float y)
{
   menu_target target = { MENU_TARGET_NONE, 0 };
   if (menu->view == MENU_SETTINGS) {
      return settings_hit(menu, x, y);
   }
   if (menu->view == MENU_DETAILS) {
      const vm_area start = menu_button_area(menu->tab, MENU_BUTTON_START);
      const vm_area settings = menu_button_area(menu->tab, MENU_BUTTON_SETTINGS);
      const vm_area back = menu_button_area(menu->tab, MENU_BUTTON_BACK);
      if (inside(&start, x, y)) {
         target.kind = MENU_TARGET_START;
      } else if (menu->tab != MENU_PAGE_WADS && inside(&settings, x, y)) {
         target.kind = MENU_TARGET_SETTINGS;
      } else if (inside(&back, x, y)) {
         target.kind = MENU_TARGET_BACK;
      } else if (!inside(&menu_panel, x, y)) {
         target.kind = MENU_TARGET_OUTSIDE;
      }
      return target;
   }
   if (menu->view != MENU_LIST) {
      return target;
   }
   if (inside(&menu_rescan_hint, x, y)) {
      target.kind = MENU_TARGET_RESCAN;
   } else if (menu->tab == MENU_TAB_NAND && inside(&menu_add_hint, x, y)) {
      target.kind = MENU_TARGET_ADD;
   } else if (inside(&menu_tab_bar, x, y)) {
      const uint32_t tab = (uint32_t) ((x - menu_tab_bar.x) / MENU_TAB_STEP);
      if (x - menu_tab_bar.x - (float) tab * MENU_TAB_STEP < MENU_TAB_WIDTH) {
         target.kind = MENU_TARGET_TAB;
         target.index = tab;
      }
   } else if (inside(&menu_list_area, x, y) && x >= MENU_ROW_LEFT &&
              x < MENU_ROW_LEFT + MENU_ROW_WIDTH) {
      const float at = y - menu_list_area.y - MENU_LIST_MARGIN + menu->scroll;
      if (at >= 0.0f) {
         const uint32_t row = (uint32_t) (at / menu_row_step(menu->tab));
         if (row < menu->count && at - (float) row * menu_row_step(menu->tab) < menu_row_height(menu->tab)) {
            target.kind = MENU_TARGET_ROW;
            target.index = row;
         }
      }
   }
   return target;
}

static void
open_details(menu *menu)
{
   menu->view = MENU_DETAILS;
   menu->focused = MENU_BUTTON_START;
   menu->details_scroll = 0.0f;
   menu->details_scroll_target = 0.0f;
   menu->message[0] = '\0';
   /* Another program's description may have the same address after a rescan;
    * wrapping it again costs little. */
   menu->lines_of = NULL;
   menu->line_count = 0;
}

/* Directions that act now: pressed ones at once, a held one again and again
 * after a pause. A direction held since before the menu started, or since
 * another one took over, does nothing until it is pressed. */
static uint32_t
repeat(menu *menu, const menu_input *input, float seconds, bool *again)
{
   const uint32_t pressed = input->pressed & MENU_DIRECTIONS;
   *again = false;
   if (pressed != 0u) {
      menu->repeat_button = pressed & (~pressed + 1u); /* one of them */
      menu->repeat_wait = REPEAT_FIRST;
      return menu->repeat_button;
   }
   if ((input->held & menu->repeat_button) == 0u) {
      menu->repeat_button = 0;
      return 0;
   }
   menu->repeat_wait -= seconds;
   if (menu->repeat_wait > 0.0f) {
      return 0;
   }
   menu->repeat_wait = REPEAT_NEXT;
   *again = true;
   return menu->repeat_button;
}

/* Up and down go round at the ends, but a held button stops there. */
static void
move_selection(menu *menu, uint32_t direction, bool again)
{
   const uint32_t last = menu->count - 1u;
   uint32_t selected = menu->selected;
   if (direction == MENU_UP) {
      selected = selected > 0 ? selected - 1u : again ? 0u : last;
   } else if (direction == MENU_DOWN) {
      selected = selected < last ? selected + 1u : again ? last : 0u;
   } else if (direction == MENU_PAGE_UP) {
      selected = selected > PAGE_ROWS ? selected - PAGE_ROWS : 0u;
   } else if (direction == MENU_PAGE_DOWN) {
      selected = last - selected > PAGE_ROWS ? selected + PAGE_ROWS : last;
   }
   if (selected != menu->selected) {
      menu->selected = selected;
      menu->message[0] = '\0';
   }
   show_selected(menu);
}

/* The details' first button. */
static menu_event
act(const menu *menu)
{
   return menu->tab == MENU_PAGE_WADS ? MENU_INSTALL : MENU_START;
}

/* B in a list: back from the WAD page, else look at the card again. */
static menu_event
leave_or_rescan(menu *menu)
{
   if (menu->tab == MENU_PAGE_WADS) {
      change_tab(menu, MENU_TAB_NAND);
      return MENU_NONE;
   }
   return MENU_RESCAN;
}

static menu_event
open_wads(menu *menu)
{
   change_tab(menu, MENU_PAGE_WADS);
   return MENU_LIST_WADS;
}

/* A finished tap. */
static menu_event
tap(menu *menu, menu_target target)
{
   switch (target.kind) {
   case MENU_TARGET_ROW:
      if (target.index == menu->selected) {
         open_details(menu);
      } else {
         menu->selected = target.index;
         menu->message[0] = '\0';
         show_selected(menu);
      }
      return MENU_NONE;
   case MENU_TARGET_TAB:
      change_tab(menu, (menu_tab) target.index);
      return MENU_NONE;
   case MENU_TARGET_START:
      return act(menu);
   case MENU_TARGET_SETTINGS:
      return MENU_CONFIGURE;
   case MENU_TARGET_LESS:
   case MENU_TARGET_MORE:
      menu->setting = target.index;
      show_setting(menu);
      change_setting(menu, target.kind == MENU_TARGET_MORE);
      return MENU_NONE;
   case MENU_TARGET_SETTING:
      menu->setting = target.index;
      show_setting(menu);
      return MENU_NONE;
   case MENU_TARGET_OUTSIDE:
      if (menu->view == MENU_SETTINGS) {
         return leave_settings(menu);
      }
      menu->view = MENU_LIST;
      return MENU_NONE;
   case MENU_TARGET_BACK:
      menu->view = MENU_LIST;
      return MENU_NONE;
   case MENU_TARGET_RESCAN:
      return leave_or_rescan(menu);
   case MENU_TARGET_ADD:
      return open_wads(menu);
   case MENU_TARGET_NONE:
   default:
      return MENU_NONE;
   }
}

/* Follow the finger: a drag scrolls, a touch that stays put is a tap. */
static menu_event
update_touch(menu *menu, const menu_input *input)
{
   if (!input->touching) {
      /* Still on the same thing? A button may have changed the view. */
      const menu_target target = menu_hit(menu, menu->touch_x, menu->touch_y);
      const bool tapped = menu->touching && !menu->dragging &&
                          target.kind == menu->touched.kind &&
                          target.index == menu->touched.index;
      menu->touching = false;
      return tapped ? tap(menu, target) : MENU_NONE;
   }
   if (!menu->touching) {
      menu->touching = true;
      menu->dragging = false;
      menu->touch_start_y = input->touch_y;
      menu->touch_x = input->touch_x;
      menu->touch_y = input->touch_y;
      menu->touched = menu_hit(menu, input->touch_x, input->touch_y);
      return MENU_NONE;
   }
   if (!menu->dragging && fabsf(input->touch_y - menu->touch_start_y) > TAP_SLOP) {
      menu->dragging = true;
   }
   if (menu->dragging) {
      const float moved = menu->touch_y - input->touch_y;
      if (menu->view == MENU_DETAILS) {
         menu->details_scroll_target =
            clamp(menu->details_scroll_target + moved, 0.0f, details_scroll_most(menu));
         menu->details_scroll = menu->details_scroll_target;
      } else if (menu->view == MENU_SETTINGS) {
         menu->settings_scroll_target =
            clamp(menu->settings_scroll_target + moved, 0.0f, settings_scroll_most());
         menu->settings_scroll = menu->settings_scroll_target;
      } else {
         menu->scroll_target = clamp(menu->scroll_target + moved, 0.0f, scroll_most(menu));
         menu->scroll = menu->scroll_target;
      }
   }
   menu->touch_x = input->touch_x;
   menu->touch_y = input->touch_y;
   return MENU_NONE;
}

static menu_event
update_list(menu *menu, const menu_input *input, uint32_t direction, bool again)
{
   if ((input->pressed & MENU_CANCEL) != 0u) {
      return leave_or_rescan(menu);
   }
   if ((input->pressed & MENU_ADD) != 0u && menu->tab == MENU_TAB_NAND) {
      return open_wads(menu);
   }
   /* The tabs go round too. Holding the button does not run through them. */
   if ((direction == MENU_LEFT && !again) || (input->pressed & MENU_TAB_LEFT) != 0u) {
      change_tab(menu, (menu_tab) ((tab_at_top(menu) + MENU_TABS - 1u) % MENU_TABS));
      return MENU_NONE;
   }
   if ((direction == MENU_RIGHT && !again) || (input->pressed & MENU_TAB_RIGHT) != 0u) {
      change_tab(menu, (menu_tab) ((tab_at_top(menu) + 1u) % MENU_TABS));
      return MENU_NONE;
   }
   if (menu->count == 0) {
      return MENU_NONE;
   }
   if (direction != 0u) {
      move_selection(menu, direction, again);
   }
   /* A WAD is not installed without a look at what it is. */
   const bool quick = (input->pressed & MENU_QUICK) != 0u;
   if (quick && menu->tab != MENU_PAGE_WADS) {
      return MENU_START;
   }
   if (quick || (input->pressed & MENU_ACCEPT) != 0u) {
      open_details(menu);
   }
   return MENU_NONE;
}

static menu_event
update_details(menu *menu, const menu_input *input, uint32_t direction)
{
   const bool wad = menu->tab == MENU_PAGE_WADS;
   if (direction == MENU_LEFT && menu->focused > MENU_BUTTON_START) {
      menu->focused = wad ? MENU_BUTTON_START : (menu_button) (menu->focused - 1);
   } else if (direction == MENU_RIGHT && menu->focused < MENU_BUTTON_BACK) {
      menu->focused = wad ? MENU_BUTTON_BACK : (menu_button) (menu->focused + 1);
   } else if ((direction & (MENU_LEFT | MENU_RIGHT)) != 0u) {
      /* No further. */
   } else if (direction != 0u) {
      const bool up = direction == MENU_UP || direction == MENU_PAGE_UP;
      const float step = up ? -2.0f * MENU_LINE_STEP : 2.0f * MENU_LINE_STEP;
      menu->details_scroll_target =
         clamp(menu->details_scroll_target + step, 0.0f, details_scroll_most(menu));
   }
   if ((input->pressed & MENU_CANCEL) != 0u) {
      menu->view = MENU_LIST;
      return MENU_NONE;
   }
   if ((input->pressed & MENU_QUICK) != 0u) {
      return act(menu);
   }
   if ((input->pressed & MENU_ACCEPT) != 0u) {
      if (menu->focused == MENU_BUTTON_START) {
         return act(menu);
      }
      if (menu->focused == MENU_BUTTON_SETTINGS) {
         return MENU_CONFIGURE;
      }
      menu->view = MENU_LIST;
   }
   return MENU_NONE;
}

static menu_event
update_settings(menu *menu, const menu_input *input, uint32_t direction, bool again)
{
   if ((input->pressed & MENU_CANCEL) != 0u) {
      return leave_settings(menu);
   }
   if ((input->pressed & MENU_ADD) != 0u &&
       !wii_config_equal(&menu->settings, &menu->general, menu->setting)) {
      wii_config_copy(&menu->settings, &menu->general, menu->setting);
      menu->settings_changed = true;
   }
   const uint32_t last = wii_config_keys() - 1u;
   if (direction == MENU_UP) {
      menu->setting = menu->setting > 0 ? menu->setting - 1u : again ? 0u : last;
   } else if (direction == MENU_DOWN) {
      menu->setting = menu->setting < last ? menu->setting + 1u : again ? last : 0u;
   } else if (direction == MENU_PAGE_UP) {
      menu->setting = menu->setting > PAGE_ROWS ? menu->setting - PAGE_ROWS : 0u;
   } else if (direction == MENU_PAGE_DOWN) {
      menu->setting = last - menu->setting > PAGE_ROWS ? menu->setting + PAGE_ROWS : last;
   }
   if ((direction & (MENU_LEFT | MENU_RIGHT)) != 0u) {
      change_setting(menu, direction == MENU_RIGHT);
   } else if ((input->pressed & MENU_ACCEPT) != 0u) {
      change_setting(menu, true);
   }
   if (direction != 0u) {
      show_setting(menu);
   }
   return MENU_NONE;
}

menu_event
menu_update(menu *menu, const menu_input *input, float seconds)
{
   /* A stall (an SD card read) must not make everything jump. */
   seconds = clamp(seconds, 0.0f, 0.1f);
   menu->time += (double) seconds;

   menu_event event = MENU_NONE;
   if (menu->view == MENU_INSTALLING) {
      menu->touching = false;
      if ((input->pressed & MENU_CANCEL) != 0u && !menu->stopping) {
         menu->stopping = true;
         event = MENU_STOP;
      }
   } else if (menu->view != MENU_STARTING) {
      bool again = false;
      const uint32_t direction = repeat(menu, input, seconds, &again);
      event = update_touch(menu, input);
      if (event == MENU_NONE) {
         event = menu->view == MENU_DETAILS    ? update_details(menu, input, direction)
                 : menu->view == MENU_SETTINGS ? update_settings(menu, input, direction, again)
                                            : update_list(menu, input, direction, again);
      }
   }

   menu->scroll = settle(menu->scroll, menu->scroll_target, seconds);
   menu->highlight =
      settle(menu->highlight, (float) menu->selected * menu_row_step(menu->tab), seconds);
   menu->tab_highlight =
      settle(menu->tab_highlight, (float) tab_at_top(menu) * MENU_TAB_STEP, seconds);
   menu->details_scroll = settle(menu->details_scroll, menu->details_scroll_target, seconds);
   menu->settings_scroll = settle(menu->settings_scroll, menu->settings_scroll_target, seconds);
   const float change = seconds * 7.0f;
   menu->details_shown = clamp(
      menu->details_shown + (menu->view == MENU_DETAILS || menu->view == MENU_SETTINGS ? change : -change), 0.0f, 1.0f);
   return event;
}
