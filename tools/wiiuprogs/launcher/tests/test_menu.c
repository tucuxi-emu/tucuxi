/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <stdio.h>
#include <string.h>

#include "../source/menu.h"
#include "../source/menu_layout.h"
#include "test_font.h"

#define FRAME (1.0f / 60.0f)
#define ITEMS 20u

static menu s_menu;
static menu_item s_items[ITEMS];
static char s_locations[ITEMS][32];

static void
open_menu(uint32_t count)
{
   for (uint32_t i = 0; i < ITEMS; i++) {
      snprintf(s_locations[i], sizeof(s_locations[i]), "sd:/apps/%u", (unsigned) i);
      s_items[i] = (menu_item) { .name = "Name", .version = "1", .author = "Someone",
                                 .summary = "Summary", .description = "",
                                 .location = s_locations[i], .app = i < 15u };
   }
   menu_init(&s_menu);
   menu_set_items(&s_menu, s_items, count, NULL);
}

static menu_event
press(uint32_t buttons)
{
   const menu_input down = { .pressed = buttons, .held = buttons };
   const menu_input up = { .held = 0 };
   const menu_event event = menu_update(&s_menu, &down, FRAME);
   (void) menu_update(&s_menu, &up, FRAME);
   return event;
}

static void
wait(float seconds, uint32_t held)
{
   const menu_input input = { .held = held };
   for (float t = 0.0f; t < seconds; t += FRAME) {
      (void) menu_update(&s_menu, &input, FRAME);
   }
}

static menu_event
touch(float x, float y, float to_y)
{
   menu_input input = { .touching = true, .touch_x = x, .touch_y = y };
   (void) menu_update(&s_menu, &input, FRAME);
   for (int i = 1; i <= 10; i++) {
      input.touch_y = y + (to_y - y) * (float) i / 10.0f;
      (void) menu_update(&s_menu, &input, FRAME);
   }
   input.touching = false;
   return menu_update(&s_menu, &input, FRAME);
}

static float
row_y(uint32_t row)
{
   return menu_list_area.y + MENU_LIST_MARGIN + (float) row * menu_row_step(s_menu.tab) - s_menu.scroll +
          menu_row_height(s_menu.tab) * 0.5f;
}

WII_TEST(menu_up_and_down_go_round)
{
   open_menu(3);
   press(MENU_UP);
   WII_CHECK_U32(s_menu.selected, 2);
   press(MENU_DOWN);
   WII_CHECK_U32(s_menu.selected, 0);
   press(MENU_DOWN);
   WII_CHECK_U32(s_menu.selected, 1);
}

WII_TEST(menu_zl_and_zr_move_a_page)
{
   open_menu(12);
   press(MENU_PAGE_DOWN);
   WII_CHECK_U32(s_menu.selected, 5);
   press(MENU_PAGE_DOWN);
   press(MENU_PAGE_DOWN);
   WII_CHECK_U32(s_menu.selected, 11);
   press(MENU_PAGE_UP);
   WII_CHECK_U32(s_menu.selected, 6);
   press(MENU_PAGE_UP);
   press(MENU_PAGE_UP);
   WII_CHECK_U32(s_menu.selected, 0);
}

/* `titles` items on the NAND's tab, then those on the SD card's. */
static void
open_tabs(uint32_t titles, uint32_t count, const char *location)
{
   open_menu(0);
   for (uint32_t i = 0; i < count; i++) {
      s_items[i].tab = i < titles ? MENU_TAB_NAND : MENU_TAB_SD;
      s_items[i].app = i >= titles;
   }
   menu_init(&s_menu);
   menu_set_items(&s_menu, s_items, count, location);
}

WII_TEST(menu_tabs_list_their_own_items)
{
   open_tabs(3, 15, NULL);
   WII_CHECK_U32(s_menu.tab, MENU_TAB_NAND);
   WII_CHECK_U32(s_menu.count, 3);
   press(MENU_DOWN);
   WII_CHECK_U32(menu_selected(&s_menu), 1);

   press(MENU_RIGHT);
   WII_CHECK_U32(s_menu.tab, MENU_TAB_SD);
   WII_CHECK_U32(s_menu.count, 12);
   WII_CHECK_U32(menu_selected(&s_menu), 3);
   WII_CHECK(s_menu.items == s_items + 3);
   press(MENU_UP); /* round, in this tab */
   WII_CHECK_U32(menu_selected(&s_menu), 14);
   WII_CHECK(press(MENU_QUICK) == MENU_START);

   /* Round, and each tab is where it was left. */
   press(MENU_TAB_RIGHT);
   WII_CHECK_U32(s_menu.tab, MENU_TAB_DISCS);
   WII_CHECK_U32(s_menu.count, 0);
   press(MENU_TAB_RIGHT);
   WII_CHECK_U32(menu_selected(&s_menu), 1);
   press(MENU_LEFT);
   press(MENU_LEFT);
   WII_CHECK_U32(menu_selected(&s_menu), 14);
   press(MENU_TAB_LEFT);
   WII_CHECK_U32(menu_selected(&s_menu), 1);
   /* Not behind the details. */
   press(MENU_ACCEPT);
   press(MENU_TAB_RIGHT);
   WII_CHECK_U32(menu_selected(&s_menu), 1);
   WII_CHECK(s_menu.view == MENU_DETAILS);
}

WII_TEST(menu_starts_and_configures_discs)
{
   open_tabs(2, 6, NULL);
   s_items[4].tab = s_items[5].tab = MENU_TAB_DISCS;
   s_items[4].app = s_items[5].app = false;
   menu_init(&s_menu);
   menu_set_items(&s_menu, s_items, 6, s_locations[5]); /* started last */
   WII_CHECK_U32(s_menu.tab, MENU_TAB_DISCS);
   WII_CHECK_U32(s_menu.count, 2);
   WII_CHECK_U32(menu_selected(&s_menu), 5);
   WII_CHECK_U32(press(MENU_ADD), MENU_NONE); /* channels are added, not discs */
   WII_CHECK_U32(press(MENU_QUICK), MENU_START);
   bool tried[6] = { false }; /* no picture is asked for */
   WII_CHECK(menu_next_icon(&s_menu, tried) < 4u);
   press(MENU_ACCEPT);
   press(MENU_RIGHT);
   WII_CHECK_U32(press(MENU_ACCEPT), MENU_CONFIGURE);
}

WII_TEST(menu_held_direction_changes_one_tab)
{
   open_tabs(4, 12, NULL);
   const menu_input down = { .pressed = MENU_RIGHT, .held = MENU_RIGHT };
   (void) menu_update(&s_menu, &down, FRAME);
   for (int i = 0; i < 6; i++) { /* it would go back and forth */
      wait(0.5f, MENU_RIGHT);
      WII_CHECK_U32(s_menu.tab, MENU_TAB_SD);
   }
}

WII_TEST(menu_tab_can_be_empty)
{
   /* The first list opens where there is something. */
   open_tabs(0, 5, NULL);
   WII_CHECK_U32(s_menu.tab, MENU_TAB_SD);
   WII_CHECK_U32(menu_selected(&s_menu), 0);

   press(MENU_LEFT);
   WII_CHECK_U32(s_menu.tab, MENU_TAB_NAND);
   WII_CHECK_U32(s_menu.count, 0);
   WII_CHECK_U32(menu_selected(&s_menu), 5); /* none */
   WII_CHECK(press(MENU_QUICK) == MENU_NONE);
   WII_CHECK(press(MENU_ACCEPT) == MENU_NONE);
   WII_CHECK(s_menu.view == MENU_LIST);
   WII_CHECK(press(MENU_CANCEL) == MENU_RESCAN);
   /* A rescan stays there, and shows what it found. */
   menu_set_items(&s_menu, s_items, 5, "");
   WII_CHECK_U32(s_menu.tab, MENU_TAB_NAND);
   WII_CHECK_U32(s_menu.count, 0);
   s_items[0].tab = MENU_TAB_NAND;
   menu_set_items(&s_menu, s_items, 5, "");
   WII_CHECK_U32(menu_selected(&s_menu), 0);
   WII_CHECK_U32(s_menu.count, 1);
}

WII_TEST(menu_opens_at_the_program_started_last)
{
   open_tabs(4, 12, s_locations[6]);
   WII_CHECK_U32(s_menu.tab, MENU_TAB_SD);
   WII_CHECK_U32(menu_selected(&s_menu), 6);
   open_tabs(4, 12, "sd:/apps/gone");
   WII_CHECK_U32(menu_selected(&s_menu), 0);
}

WII_TEST(menu_tap_changes_the_tab)
{
   open_tabs(4, 12, NULL);
   const float y = menu_tab_bar.y + 20.0f;
   touch(menu_tab_bar.x + MENU_TAB_STEP + 30.0f, y, y);
   WII_CHECK_U32(s_menu.tab, MENU_TAB_SD);
   touch(menu_tab_bar.x + 2.0f * MENU_TAB_STEP + 30.0f, y, y);
   WII_CHECK_U32(s_menu.tab, MENU_TAB_DISCS);
   touch(menu_tab_bar.x + 30.0f, y, y);
   WII_CHECK_U32(s_menu.tab, MENU_TAB_NAND);
   /* Between them. */
   WII_CHECK(menu_hit(&s_menu, menu_tab_bar.x + MENU_TAB_WIDTH + 4.0f, y).kind ==
             MENU_TARGET_NONE);
}

WII_TEST(menu_loads_icons_from_another_tab)
{
   open_tabs(3, 6, NULL);
   bool tried[ITEMS] = { false };
   WII_CHECK_U32(menu_next_icon(&s_menu, tried), 3);
   tried[3] = tried[4] = tried[5] = true;
   WII_CHECK_U32(menu_next_icon(&s_menu, tried), 6);
}

WII_TEST(menu_held_direction_repeats_and_stops_at_the_end)
{
   open_menu(ITEMS);
   const menu_input down = { .pressed = MENU_DOWN, .held = MENU_DOWN };
   (void) menu_update(&s_menu, &down, FRAME);
   wait(0.3f, MENU_DOWN);
   WII_CHECK_U32(s_menu.selected, 1); /* not yet */
   wait(0.4f, MENU_DOWN);
   WII_CHECK(s_menu.selected >= 3u && s_menu.selected <= 5u);
   wait(5.0f, MENU_DOWN);
   WII_CHECK_U32(s_menu.selected, ITEMS - 1u);
   wait(1.0f, 0);
   WII_CHECK_U32(s_menu.selected, ITEMS - 1u);
}

WII_TEST(menu_ignores_a_button_held_since_before_it_opened)
{
   open_menu(ITEMS);
   wait(2.0f, MENU_DOWN | MENU_ACCEPT);
   WII_CHECK_U32(s_menu.selected, 0);
   WII_CHECK(s_menu.view == MENU_LIST);
}

WII_TEST(menu_keeps_the_selected_row_on_the_screen)
{
   open_menu(ITEMS);
   for (uint32_t i = 0; i < 2u * ITEMS; i++) {
      press(i < ITEMS + 3u ? MENU_DOWN : MENU_UP);
      wait(1.0f, 0);
      const float top = row_y(s_menu.selected) - menu_row_height(s_menu.tab) * 0.5f;
      WII_CHECK(top >= menu_list_area.y);
      WII_CHECK(top + menu_row_height(s_menu.tab) <= menu_list_area.y + menu_list_area.height);
      uint32_t first;
      uint32_t end;
      menu_visible_rows(&s_menu, &first, &end);
      WII_CHECK(first <= s_menu.selected && s_menu.selected < end && end <= ITEMS);
   }
}

WII_TEST(menu_shows_the_details_before_starting)
{
   open_menu(3);
   press(MENU_DOWN);
   WII_CHECK(press(MENU_ACCEPT) == MENU_NONE);
   WII_CHECK(s_menu.view == MENU_DETAILS);
   WII_CHECK(press(MENU_ACCEPT) == MENU_START);
   WII_CHECK_U32(s_menu.selected, 1);

   /* Back, by B or by its button. */
   WII_CHECK(press(MENU_CANCEL) == MENU_NONE);
   WII_CHECK(s_menu.view == MENU_LIST);
   press(MENU_ACCEPT);
   press(MENU_RIGHT);
   press(MENU_RIGHT);
   WII_CHECK(press(MENU_ACCEPT) == MENU_NONE);
   WII_CHECK(s_menu.view == MENU_LIST);
   /* The details open on Start again. */
   press(MENU_ACCEPT);
   WII_CHECK(press(MENU_ACCEPT) == MENU_START);
}

WII_TEST(menu_starts_at_once_with_plus)
{
   open_menu(3);
   WII_CHECK(press(MENU_QUICK) == MENU_START);
   press(MENU_ACCEPT);
   WII_CHECK(press(MENU_QUICK) == MENU_START);
}

WII_TEST(menu_takes_no_input_while_starting)
{
   open_menu(3);
   menu_starting(&s_menu);
   WII_CHECK(press(MENU_QUICK) == MENU_NONE);
   WII_CHECK(press(MENU_CANCEL) == MENU_NONE);
   WII_CHECK(touch(300.0f, row_y(1), row_y(1)) == MENU_NONE);
   WII_CHECK_U32(s_menu.selected, 0);
   menu_failed(&s_menu, "no loader");
   WII_CHECK(strcmp(s_menu.message, "no loader") == 0);
   press(MENU_DOWN);
   WII_CHECK_U32(s_menu.selected, 1);
   WII_CHECK(s_menu.message[0] == '\0');
}

WII_TEST(menu_with_nothing_to_run_only_rescans)
{
   open_menu(0);
   WII_CHECK(press(MENU_ACCEPT) == MENU_NONE);
   WII_CHECK(press(MENU_QUICK) == MENU_NONE);
   press(MENU_DOWN);
   press(MENU_RIGHT);
   WII_CHECK_U32(s_menu.selected, 0);
   WII_CHECK(s_menu.view == MENU_LIST);
   WII_CHECK(press(MENU_CANCEL) == MENU_RESCAN);
   WII_CHECK(menu_hit(&s_menu, 300.0f, 200.0f).kind == MENU_TARGET_NONE);
}

WII_TEST(menu_rescan_keeps_the_same_program_selected)
{
   open_menu(6);
   press(MENU_DOWN);
   press(MENU_DOWN);
   static menu_item fewer[3];
   fewer[0] = s_items[2];
   fewer[1] = s_items[4];
   fewer[2] = s_items[5];
   menu_set_items(&s_menu, fewer, 3, s_items[2].location);
   WII_CHECK_U32(s_menu.selected, 0);
   /* Gone: the last one there is. */
   s_menu.selected = 2;
   menu_set_items(&s_menu, fewer, 1, "sd:/apps/gone");
   WII_CHECK_U32(s_menu.selected, 0);
   menu_set_items(&s_menu, fewer, 0, "sd:/apps/gone");
   WII_CHECK_U32(s_menu.selected, 0);
}

WII_TEST(menu_tap_selects_then_opens_then_starts)
{
   open_menu(ITEMS);
   WII_CHECK(touch(300.0f, row_y(2), row_y(2)) == MENU_NONE);
   WII_CHECK_U32(s_menu.selected, 2);
   WII_CHECK(s_menu.view == MENU_LIST);
   wait(1.0f, 0);
   WII_CHECK(touch(300.0f, row_y(2), row_y(2)) == MENU_NONE);
   WII_CHECK(s_menu.view == MENU_DETAILS);
   /* Beside the panel closes it, inside it does nothing. */
   WII_CHECK(touch(640.0f, 300.0f, 300.0f) == MENU_NONE);
   WII_CHECK(s_menu.view == MENU_DETAILS);
   WII_CHECK(touch(20.0f, 300.0f, 300.0f) == MENU_NONE);
   WII_CHECK(s_menu.view == MENU_LIST);
   press(MENU_ACCEPT);
   const vm_area start = menu_button_area(s_menu.tab, MENU_BUTTON_START);
   const vm_area back = menu_button_area(s_menu.tab, MENU_BUTTON_BACK);
   WII_CHECK(touch(start.x + 20.0f, start.y + 20.0f, start.y + 20.0f) == MENU_START);
   WII_CHECK(touch(back.x + 20.0f, back.y + 20.0f, back.y + 20.0f) == MENU_NONE);
   WII_CHECK(s_menu.view == MENU_LIST);
   WII_CHECK(touch(menu_rescan_hint.x + 20.0f, MENU_HINTS_Y, MENU_HINTS_Y) == MENU_RESCAN);
}

WII_TEST(menu_drag_scrolls_without_selecting)
{
   open_menu(ITEMS);
   touch(300.0f, 550.0f, 250.0f);
   WII_CHECK_U32(s_menu.selected, 0);
   WII_CHECK(s_menu.scroll > 250.0f && s_menu.scroll < 350.0f);
   touch(300.0f, 200.0f, 5000.0f);
   WII_CHECK(s_menu.scroll == 0.0f);
   for (int i = 0; i < 20; i++) {
      touch(300.0f, 550.0f, 130.0f);
   }
   uint32_t first;
   uint32_t end;
   menu_visible_rows(&s_menu, &first, &end);
   WII_CHECK_U32(end, ITEMS);
   WII_CHECK(row_y(ITEMS - 1u) < menu_list_area.y + menu_list_area.height);
}

WII_TEST(menu_tap_does_nothing_when_a_button_changed_the_view)
{
   open_menu(3);
   menu_input input = { .touching = true, .touch_x = 300.0f, .touch_y = row_y(0) };
   (void) menu_update(&s_menu, &input, FRAME);
   input.pressed = MENU_ACCEPT;
   (void) menu_update(&s_menu, &input, FRAME);
   input.pressed = 0;
   input.touching = false;
   WII_CHECK(menu_update(&s_menu, &input, FRAME) == MENU_NONE);
   WII_CHECK(s_menu.view == MENU_DETAILS);
}

WII_TEST(menu_stick_has_a_dead_zone_and_keeps_its_direction)
{
   WII_CHECK_U32(menu_stick(0.3f, -0.5f, 0), 0);
   WII_CHECK_U32(menu_stick(0.1f, -0.7f, 0), MENU_DOWN);
   WII_CHECK_U32(menu_stick(0.1f, -0.5f, MENU_DOWN), MENU_DOWN);
   WII_CHECK_U32(menu_stick(0.1f, -0.3f, MENU_DOWN), 0);
   WII_CHECK_U32(menu_stick(0.0f, 1.0f, 0), MENU_UP);
   WII_CHECK_U32(menu_stick(0.9f, 0.4f, 0), MENU_RIGHT);
   WII_CHECK_U32(menu_stick(-0.9f, 0.4f, MENU_UP), MENU_LEFT);
}

WII_TEST(menu_loads_the_icons_on_the_screen_first)
{
   open_menu(ITEMS); /* the last five are not apps... */
   s_items[17].channel = true; /* ...but one is a channel */
   bool tried[ITEMS] = { false };
   press(MENU_PAGE_DOWN);
   press(MENU_PAGE_DOWN);
   wait(1.0f, 0);
   uint32_t first;
   uint32_t end;
   menu_visible_rows(&s_menu, &first, &end);
   WII_CHECK(first > 0);
   uint32_t asked = 0;
   uint32_t next;
   while ((next = menu_next_icon(&s_menu, tried)) < ITEMS) {
      WII_CHECK((s_items[next].app || s_items[next].channel) && !tried[next]);
      WII_CHECK(asked >= end - first || (next >= first && next < end));
      tried[next] = true;
      asked++;
   }
   WII_CHECK_U32(asked, 16);
   open_menu(0);
   WII_CHECK_U32(menu_next_icon(&s_menu, tried), 0);
}

/* The ratings can arrive while the details are open. */
WII_TEST(menu_wraps_a_changed_description_again)
{
   static vm_canvas_vertex vertices[48000];
   static char description[64] = "short";
   vm_canvas canvas;
   const menu_images images = { .has_logo = false };
   open_menu(ITEMS);
   s_items[0].description = description;
   press(MENU_ACCEPT);
   vm_canvas_init(&canvas, vertices, 48000);
   vm_canvas_begin(&canvas, &s_font, 1280, 720, MENU_WIDTH, MENU_HEIGHT);
   menu_draw(&s_menu, &canvas, &images);
   WII_CHECK_U32(s_menu.line_count, 1);
   strcpy(description, "now\nin\nthree"); /* the same pointer */
   menu_items_changed(&s_menu);
   vm_canvas_begin(&canvas, &s_font, 1280, 720, MENU_WIDTH, MENU_HEIGHT);
   menu_draw(&s_menu, &canvas, &images);
   WII_CHECK_U32(s_menu.line_count, 3);
}

/* The longest texts there can be, on every screen: all of it fits in the
 * console's vertex memory, and no text leaves the picture. */
WII_TEST(menu_draws_the_longest_texts_within_the_picture)
{
   static vm_canvas_vertex vertices[48000];
   static char wide[128];
   static char description[2048];
   memset(wide, 'W', sizeof(wide) - 1u);
   memset(description, 'W', sizeof(description) - 1u);
   static compat_entry rating = { .status = COMPAT_UNTESTED };
   memset(rating.speed, 'W', sizeof(rating.speed) - 1u);
   memset(rating.build, 'W', sizeof(rating.build) - 1u);
   open_menu(ITEMS);
   for (uint32_t i = 0; i < ITEMS; i++) {
      s_items[i].name = s_items[i].version = s_items[i].author = s_items[i].summary = wide;
      s_items[i].description = description;
      s_items[i].rating = &rating;
   }
   memset(s_menu.status, 'W', sizeof(s_menu.status) - 1u);
   s_menu.version = wide;
   const menu_images images = { .has_logo = true };
   static const uint32_t sizes[3][2] = { { 854, 480 }, { 1280, 720 }, { 1920, 1080 } };
   vm_canvas canvas;
   vm_canvas_init(&canvas, vertices, 48000);
   for (unsigned step = 0; step < 5u; step++) {
      if (step == 1u) {
         press(MENU_ACCEPT);
         wait(1.0f, 0);
      } else if (step == 2u) {
         static char message[MENU_MESSAGE_SIZE];
         memset(message, 'W', sizeof(message) - 1u);
         menu_failed(&s_menu, message);
         wait(1.0f, 0);
      } else if (step == 3u) {
         menu_starting(&s_menu);
      } else if (step == 4u) {
         menu_installing(&s_menu);
         s_menu.percent = 100;
      }
      for (unsigned size = 0; size < 3u; size++) {
         const float width = (float) sizes[size][0];
         const float height = (float) sizes[size][1];
         vm_canvas_begin(&canvas, &s_font, sizes[size][0], sizes[size][1], MENU_WIDTH,
                         MENU_HEIGHT);
         menu_draw(&s_menu, &canvas, &images);
         WII_CHECK_U32(canvas.dropped, 0);
         for (uint32_t i = 0; i < canvas.used; i++) {
            const vm_canvas_vertex *v = &canvas.vertices[i];
            if (v->u >= 0.5f) { /* text; plain shapes sample 0, 0 */
               WII_CHECK(v->x >= width * 0.03f && v->x <= width * 0.97f);
               WII_CHECK(v->y >= 0.0f && v->y <= height);
            }
         }
      }
   }
   WII_CHECK_U32(s_menu.line_count, 28); /* 2047 characters, 75 on a line */
}

/* The characters drawn for a menu with this version, status and message. */
static uint32_t
drawn_characters(const char *version, const char *status, const char *message)
{
   static vm_canvas_vertex vertices[48000];
   open_menu(0);
   s_menu.version = version;
   snprintf(s_menu.status, sizeof(s_menu.status), "%s", status);
   snprintf(s_menu.message, sizeof(s_menu.message), "%s", message);
   const menu_images images = { .has_logo = false };
   vm_canvas canvas;
   vm_canvas_init(&canvas, vertices, 48000);
   vm_canvas_begin(&canvas, &s_font, 1280, 720, MENU_WIDTH, MENU_HEIGHT);
   menu_draw(&s_menu, &canvas, &images);
   uint32_t count = 0;
   for (uint32_t i = 0; i < canvas.used; i++) {
      count += canvas.vertices[i].u >= 0.5f;
   }
   return count / 6u;
}

WII_TEST(menu_shows_the_version_beside_the_title)
{
   const uint32_t without = drawn_characters(NULL, "", "");
   WII_CHECK_U32(drawn_characters("0.5.0", "", ""), without + 5u);
   WII_CHECK_U32(drawn_characters("nightly-3fa91c2b", "", ""), without + 16u);
   WII_CHECK_U32(drawn_characters("0.5.0", "No card", ""), without + 5u + 6u);
   /* The last start matters more than the scan. */
   WII_CHECK_U32(drawn_characters("0.5.0", "No card", "Failed"), without + 5u + 6u);
}

/* Three channels, two apps and four WADs. */
static void
open_with_wads(void)
{
   open_menu(9);
   for (uint32_t i = 0; i < 9u; i++) {
      s_items[i].tab = i < 3u ? MENU_TAB_NAND : i < 5u ? MENU_TAB_SD : MENU_PAGE_WADS;
   }
   menu_init(&s_menu);
   menu_set_items(&s_menu, s_items, 9, NULL);
}

WII_TEST(menu_adds_channels_from_the_nand_tab_only)
{
   open_with_wads();
   press(MENU_TAB_RIGHT);
   WII_CHECK_U32(s_menu.tab, MENU_TAB_SD);
   WII_CHECK_U32(press(MENU_ADD), MENU_NONE);
   press(MENU_TAB_RIGHT);
   press(MENU_TAB_RIGHT); /* the WADs have no tab */
   WII_CHECK_U32(s_menu.tab, MENU_TAB_NAND);
   WII_CHECK_U32(press(MENU_ADD), MENU_LIST_WADS);
   WII_CHECK_U32(s_menu.tab, MENU_PAGE_WADS);
   WII_CHECK_U32(s_menu.count, 4);
   WII_CHECK_U32(menu_selected(&s_menu), 5);
   wait(1.0f, 0);
   WII_CHECK(s_menu.tab_highlight == 0.0f);

   WII_CHECK_U32(press(MENU_CANCEL), MENU_NONE); /* back, not a rescan */
   WII_CHECK_U32(s_menu.tab, MENU_TAB_NAND);
   const float x = menu_add_hint.x + 20.0f;
   const float y = menu_add_hint.y + 20.0f;
   WII_CHECK_U32(touch(x, y, y), MENU_LIST_WADS);
   WII_CHECK_U32(touch(x, y, y), MENU_NONE);
   press(MENU_TAB_RIGHT);
   WII_CHECK_U32(s_menu.tab, MENU_TAB_SD);
}

WII_TEST(menu_installs_after_the_details_and_can_stop)
{
   open_with_wads();
   press(MENU_ADD);
   WII_CHECK_U32(press(MENU_QUICK), MENU_NONE); /* a look at it first */
   WII_CHECK_U32(s_menu.view, MENU_DETAILS);
   WII_CHECK_U32(press(MENU_ACCEPT), MENU_INSTALL);
   menu_installing(&s_menu);
   WII_CHECK_U32(press(MENU_ACCEPT | MENU_ADD | MENU_TAB_LEFT), MENU_NONE);
   WII_CHECK_U32(touch(640.0f, 300.0f, 300.0f), MENU_NONE);
   WII_CHECK_U32(press(MENU_CANCEL), MENU_STOP);
   WII_CHECK_U32(press(MENU_CANCEL), MENU_NONE); /* once is enough */
   menu_failed(&s_menu, "stopped");
   WII_CHECK_U32(s_menu.view, MENU_LIST);
   WII_CHECK_U32(s_menu.tab, MENU_PAGE_WADS);
   WII_CHECK(!s_menu.message_good);

   menu_installing(&s_menu);
   menu_installed(&s_menu, "installed");
   WII_CHECK_U32(s_menu.tab, MENU_TAB_NAND);
   WII_CHECK(s_menu.message_good);
   WII_CHECK(strcmp(s_menu.message, "installed") == 0);
   menu_failed(&s_menu, "wrong");
   WII_CHECK(!s_menu.message_good);
}

/* Only the WADs are there: the menu still opens, on a tab. */
WII_TEST(menu_does_not_open_on_the_wad_page)
{
   open_menu(2);
   s_items[0].tab = s_items[1].tab = MENU_PAGE_WADS;
   menu_init(&s_menu);
   menu_set_items(&s_menu, s_items, 2, NULL);
   WII_CHECK_U32(s_menu.tab, MENU_TAB_NAND);
   WII_CHECK_U32(s_menu.count, 0);
}

static void
open_settings(void)
{
   wii_config config;
   wii_config_defaults(&config);
   open_menu(3);
   press(MENU_ACCEPT);
   press(MENU_RIGHT);
   WII_CHECK(s_menu.focused == MENU_BUTTON_SETTINGS);
   WII_CHECK(press(MENU_ACCEPT) == MENU_CONFIGURE);
   menu_settings(&s_menu, &config, &config);
}

WII_TEST(menu_settings_are_saved_when_left_after_a_change)
{
   open_settings();
   WII_CHECK(press(MENU_CANCEL) == MENU_NONE);
   WII_CHECK(s_menu.view == MENU_DETAILS);

   open_settings();
   press(MENU_RIGHT);
   WII_CHECK_U32(s_menu.settings.draw_limit, 3072);
   WII_CHECK_U32(s_menu.general.draw_limit, 2048);
   press(MENU_ACCEPT);
   WII_CHECK_U32(s_menu.settings.draw_limit, 4096);
   press(MENU_LEFT);
   WII_CHECK_U32(s_menu.settings.draw_limit, 3072);
   WII_CHECK(press(MENU_CANCEL) == MENU_SAVE);
   WII_CHECK(s_menu.view == MENU_DETAILS);

   /* Y takes the general value back, which is a change too. */
   const wii_config own = s_menu.settings;
   const wii_config general = s_menu.general;
   menu_settings(&s_menu, &own, &general);
   press(MENU_ADD);
   WII_CHECK_U32(s_menu.settings.draw_limit, 2048);
   WII_CHECK(press(MENU_CANCEL) == MENU_SAVE);
   menu_settings(&s_menu, &general, &general);
   press(MENU_ADD);
   WII_CHECK(press(MENU_CANCEL) == MENU_NONE);
}

WII_TEST(menu_settings_scroll_to_the_selected_one)
{
   open_settings();
   for (uint32_t i = 0; i < wii_config_keys(); i++) {
      WII_CHECK_U32(s_menu.setting, i);
      const float top = menu_setting_top(i) - s_menu.settings_scroll_target;
      WII_CHECK(top >= 0.0f && top + MENU_SETTING_STEP <= menu_settings_area.height);
      press(MENU_DOWN);
   }
   WII_CHECK_U32(s_menu.setting, 0); /* round */
   WII_CHECK(s_menu.settings_scroll_target == 0.0f);
   press(MENU_UP);
   WII_CHECK_U32(s_menu.setting, wii_config_keys() - 1u);
}

WII_TEST(menu_settings_can_be_touched)
{
   open_settings();
   const float y = menu_settings_area.y + menu_setting_top(1) + 0.5f * MENU_SETTING_STEP;
   const float more = MENU_VALUE_LEFT + MENU_VALUE_WIDTH - 10.0f;
   touch(MENU_SETTING_LEFT + 50.0f, y, y);
   WII_CHECK_U32(s_menu.setting, 1);
   WII_CHECK(!s_menu.settings_changed);
   touch(more, y, y);
   WII_CHECK(s_menu.settings_changed && s_menu.settings.overlay.item[0]);
   touch(MENU_VALUE_LEFT + 10.0f, y, y);
   WII_CHECK(!s_menu.settings.overlay.item[0]);
   touch(more, y, y - 200.0f); /* a drag scrolls and changes nothing */
   WII_CHECK(!s_menu.settings.overlay.item[0] && s_menu.settings_scroll > 0.0f);
   WII_CHECK(touch(20.0f, 300.0f, 300.0f) == MENU_SAVE);
   WII_CHECK(s_menu.view == MENU_DETAILS);
}

WII_TEST(menu_a_wad_has_no_settings)
{
   open_menu(1);
   s_items[0].tab = MENU_PAGE_WADS;
   menu_set_items(&s_menu, s_items, 1, s_items[0].location);
   press(MENU_ACCEPT);
   WII_CHECK(s_menu.view == MENU_DETAILS);
   press(MENU_RIGHT);
   WII_CHECK(s_menu.focused == MENU_BUTTON_BACK);
   press(MENU_LEFT);
   WII_CHECK(s_menu.focused == MENU_BUTTON_START);
}
