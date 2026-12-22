/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <math.h>
#include <stddef.h>

#include "wii/wpad.h"

WII_TEST(wpad_init_disconnects_all_slots)
{
   wii_wpad wpad;
   wii_wpad_init(&wpad);

   for (unsigned slot = 0; slot < WII_WPAD_MAX_SLOTS; slot++) {
      wii_wpad_report report;
      WII_CHECK(wii_wpad_read(&wpad, slot, &report));
      WII_CHECK(!report.connected);
      WII_CHECK_U32(report.buttons, 0u);
      WII_CHECK_U32(report.buttons_down, 0u);
      WII_CHECK_U32(report.buttons_up, 0u);
   }
}

WII_TEST(wpad_button_edges_are_consumed_by_read)
{
   wii_wpad wpad;
   wii_wpad_init(&wpad);
   WII_CHECK(wii_wpad_set_connected(&wpad, 0, true));

   wii_wpad_report report;
   WII_CHECK(wii_wpad_read(&wpad, 0, &report));
   WII_CHECK(report.connected);
   WII_CHECK_U32(report.buttons_down, 0u);

   WII_CHECK(wii_wpad_set_buttons(&wpad, 0,
                                  WII_WPAD_BUTTON_A | WII_WPAD_BUTTON_B));
   WII_CHECK(wii_wpad_read(&wpad, 0, &report));
   WII_CHECK_U32(report.buttons, WII_WPAD_BUTTON_A | WII_WPAD_BUTTON_B);
   WII_CHECK_U32(report.buttons_down, WII_WPAD_BUTTON_A | WII_WPAD_BUTTON_B);
   WII_CHECK_U32(report.buttons_up, 0u);

   WII_CHECK(wii_wpad_read(&wpad, 0, &report));
   WII_CHECK_U32(report.buttons_down, 0u);
   WII_CHECK_U32(report.buttons_up, 0u);

   WII_CHECK(wii_wpad_set_buttons(&wpad, 0, WII_WPAD_BUTTON_A));
   WII_CHECK(wii_wpad_read(&wpad, 0, &report));
   WII_CHECK_U32(report.buttons, WII_WPAD_BUTTON_A);
   WII_CHECK_U32(report.buttons_down, 0u);
   WII_CHECK_U32(report.buttons_up, WII_WPAD_BUTTON_B);

   WII_CHECK(wii_wpad_set_buttons(&wpad, 0, 0));
   WII_CHECK(wii_wpad_read(&wpad, 0, &report));
   WII_CHECK_U32(report.buttons_up, WII_WPAD_BUTTON_A);
}

WII_TEST(wpad_sensor_extension_and_battery_updates)
{
   wii_wpad wpad;
   wii_wpad_init(&wpad);
   WII_CHECK(wii_wpad_set_connected(&wpad, 1, true));
   WII_CHECK(wii_wpad_set_accel(&wpad, 1, 12, -34, 56));
   WII_CHECK(wii_wpad_set_ir(&wpad, 1, true, 100, 200));
   WII_CHECK(wii_wpad_set_extension(&wpad, 1, WII_WPAD_EXT_NUNCHUK,
                                    WII_WPAD_EXT_BUTTON_Z));
   WII_CHECK(wii_wpad_set_battery(&wpad, 1, 73));

   wii_wpad_report report;
   WII_CHECK(wii_wpad_read(&wpad, 1, &report));
   WII_CHECK(report.connected);
   WII_CHECK(report.accel[0] == 12);
   WII_CHECK(report.accel[1] == -34);
   WII_CHECK(report.accel[2] == 56);
   WII_CHECK(report.ir_valid);
   WII_CHECK(report.ir[0] == 100);
   WII_CHECK(report.ir[1] == 200);
   WII_CHECK(report.extension == WII_WPAD_EXT_NUNCHUK);
   WII_CHECK_U32(report.extension_buttons, WII_WPAD_EXT_BUTTON_Z);
   WII_CHECK(report.battery == 73);
}

/* The dots, read as libogc reads them (interpret_ir_data for a 4:3 screen
 * with the sensor bar above): mirrored x, turned back by the roll, and the
 * middle of the two scaled from the 560x420 window at (232, 174 + 110). */
static void
expect_pointer(const wii_wpad *wpad, float roll, float x, float y)
{
   const wii_wpad_ir_dot *dots = wpad->slots[0].dots;
   WII_CHECK(dots[0].visible && dots[1].visible);
   WII_CHECK(!dots[2].visible && !dots[3].visible);
   const float mid_x = (1023.0f - (dots[0].x + dots[1].x) * 0.5f) - 511.5f;
   const float mid_y = (dots[0].y + dots[1].y) * 0.5f - 383.5f;
   const float px = mid_x * cosf(roll) - mid_y * sinf(roll) + 511.5f;
   const float py = mid_x * sinf(roll) + mid_y * cosf(roll) + 383.5f;
   WII_CHECK(fabsf((px - 232.0f) / 560.0f - x) < 0.005f);
   WII_CHECK(fabsf((py - 284.0f) / 420.0f - y) < 0.005f);
}

WII_TEST(wpad_pointer_places_the_sensor_bar)
{
   wii_wpad wpad;
   wii_wpad_init(&wpad);
   WII_CHECK(!wii_wpad_set_pointer(&wpad, 0, true, 0.5f, 0.5f));
   WII_CHECK(wii_wpad_set_connected(&wpad, 0, true));
   WII_CHECK(wpad.slots[0].accel[2] == WII_WPAD_ACCEL_1G); /* at rest */

   WII_CHECK(wii_wpad_set_pointer(&wpad, 0, true, 0.5f, 0.5f));
   expect_pointer(&wpad, 0.0f, 0.5f, 0.5f);
   WII_CHECK(wii_wpad_set_pointer(&wpad, 0, true, 0.0f, 0.0f));
   expect_pointer(&wpad, 0.0f, 0.0f, 0.0f);
   WII_CHECK(wii_wpad_set_pointer(&wpad, 0, true, 1.0f, 1.0f));
   expect_pointer(&wpad, 0.0f, 1.0f, 1.0f);

   /* Rolled by 30 degrees: the same place on the screen. */
   WII_CHECK(wii_wpad_set_accel(&wpad, 0, 52, 0, 90));
   WII_CHECK(wii_wpad_set_pointer(&wpad, 0, true, 0.25f, 0.75f));
   expect_pointer(&wpad, atan2f(52.0f, 90.0f), 0.25f, 0.75f);

   const uint32_t sequence = wpad.slots[0].sequence;
   WII_CHECK(wii_wpad_set_pointer(&wpad, 0, true, 0.25f, 0.75f));
   WII_CHECK_U32(wpad.slots[0].sequence, sequence);
   WII_CHECK(wii_wpad_set_pointer(&wpad, 0, false, 0.25f, 0.75f));
   WII_CHECK(!wpad.slots[0].ir_valid && !wpad.slots[0].dots[0].visible);
}

WII_TEST(wpad_slots_are_independent)
{
   wii_wpad wpad;
   wii_wpad_init(&wpad);
   WII_CHECK(wii_wpad_set_connected(&wpad, 0, true));
   WII_CHECK(wii_wpad_set_connected(&wpad, 2, true));
   WII_CHECK(wii_wpad_set_buttons(&wpad, 0, WII_WPAD_BUTTON_1));
   WII_CHECK(wii_wpad_set_buttons(&wpad, 2, WII_WPAD_BUTTON_2));

   wii_wpad_report first;
   wii_wpad_report second;
   WII_CHECK(wii_wpad_read(&wpad, 0, &first));
   WII_CHECK(wii_wpad_read(&wpad, 2, &second));
   WII_CHECK_U32(first.buttons, WII_WPAD_BUTTON_1);
   WII_CHECK_U32(second.buttons, WII_WPAD_BUTTON_2);

   WII_CHECK(wii_wpad_set_connected(&wpad, 2, false));
   WII_CHECK(wii_wpad_read(&wpad, 2, &second));
   WII_CHECK(!second.connected);
   WII_CHECK(wii_wpad_read(&wpad, 0, &first));
   WII_CHECK(first.connected);
   WII_CHECK_U32(first.buttons, WII_WPAD_BUTTON_1);
}

WII_TEST(wpad_disconnect_clears_transient_state)
{
   wii_wpad wpad;
   wii_wpad_init(&wpad);
   WII_CHECK(wii_wpad_set_connected(&wpad, 3, true));
   WII_CHECK(wii_wpad_set_buttons(&wpad, 3, WII_WPAD_BUTTON_HOME));
   WII_CHECK(wii_wpad_set_ir(&wpad, 3, true, 1, 2));
   WII_CHECK(wii_wpad_set_connected(&wpad, 3, false));

   wii_wpad_report report;
   WII_CHECK(wii_wpad_read(&wpad, 3, &report));
   WII_CHECK(!report.connected);
   WII_CHECK_U32(report.buttons, 0u);
   WII_CHECK(!report.ir_valid);
}

WII_TEST(wpad_rejects_invalid_arguments)
{
   wii_wpad wpad;
   wii_wpad_init(&wpad);
   wii_wpad_report report;

   WII_CHECK(!wii_wpad_set_connected(NULL, 0, true));
   WII_CHECK(!wii_wpad_set_connected(&wpad, WII_WPAD_MAX_SLOTS, true));
   WII_CHECK(!wii_wpad_set_buttons(&wpad, 0, WII_WPAD_BUTTON_A));
   WII_CHECK(!wii_wpad_set_accel(&wpad, 0, 1, 2, 3));
   WII_CHECK(!wii_wpad_set_ir(&wpad, 0, true, 1, 2));
   WII_CHECK(!wii_wpad_set_extension(&wpad, 0, WII_WPAD_EXT_NUNCHUK, 0));
   WII_CHECK(!wii_wpad_set_battery(&wpad, 0, 50));
   WII_CHECK(!wii_wpad_read(NULL, 0, &report));
   WII_CHECK(!wii_wpad_read(&wpad, 0, NULL));
   WII_CHECK(!wii_wpad_read(&wpad, WII_WPAD_MAX_SLOTS, &report));
}

WII_TEST(wpad_schedule_parses_and_applies_presses)
{
   wii_wpad_schedule schedule;
   WII_CHECK(wii_wpad_schedule_parse(&schedule, "800@100,0@250"));
   WII_CHECK_U32(schedule.count, 2u);
   WII_CHECK_U32(schedule.entry[0].buttons, WII_WPAD_BUTTON_A);

   wii_wpad wpad;
   wii_wpad_init(&wpad);
   WII_CHECK(wii_wpad_set_connected(&wpad, 0, true));
   wii_wpad_report report;

   WII_CHECK(!wii_wpad_schedule_apply(&schedule, &wpad, 0, 99));
   WII_CHECK(wii_wpad_read(&wpad, 0, &report));
   WII_CHECK_U32(report.buttons, 0u);

   WII_CHECK(wii_wpad_schedule_apply(&schedule, &wpad, 0, 100));
   WII_CHECK(wii_wpad_read(&wpad, 0, &report));
   WII_CHECK_U32(report.buttons, WII_WPAD_BUTTON_A);
   WII_CHECK_U32(report.buttons_down, WII_WPAD_BUTTON_A);

   WII_CHECK(wii_wpad_schedule_apply(&schedule, &wpad, 0, 1000));
   WII_CHECK(wii_wpad_read(&wpad, 0, &report));
   WII_CHECK_U32(report.buttons, 0u);
   WII_CHECK_U32(report.buttons_up, WII_WPAD_BUTTON_A);
   WII_CHECK(!wii_wpad_schedule_apply(&schedule, &wpad, 0, 2000));
}

WII_TEST(wpad_schedule_rejects_bad_text)
{
   wii_wpad_schedule schedule;
   WII_CHECK(!wii_wpad_schedule_parse(&schedule, ""));
   WII_CHECK(!wii_wpad_schedule_parse(&schedule, "800"));
   WII_CHECK(!wii_wpad_schedule_parse(&schedule, "800@"));
   WII_CHECK(!wii_wpad_schedule_parse(&schedule, "800@10,"));
   WII_CHECK(!wii_wpad_schedule_parse(&schedule, "zz@10"));
   WII_CHECK(!wii_wpad_schedule_parse(&schedule, "800@10x"));
   WII_CHECK(!wii_wpad_schedule_parse(&schedule, "800@20,0@10"));
   WII_CHECK(!wii_wpad_schedule_parse(NULL, "800@1"));
}

WII_TEST(wpad_nunchuk_plugs_in_at_rest_and_keeps_its_state)
{
   wii_wpad wpad;
   wii_wpad_init(&wpad);
   const wii_wpad_nunchuk pushed = {WII_WPAD_EXT_BUTTON_C, {-96, 40}, {1, 2, 3}};
   WII_CHECK(!wii_wpad_set_nunchuk(&wpad, 0, &pushed)); /* no remote */
   WII_CHECK(wii_wpad_set_connected(&wpad, 0, true));
   WII_CHECK(!wii_wpad_set_nunchuk(&wpad, 0, NULL));

   WII_CHECK(wii_wpad_set_extension(&wpad, 0, WII_WPAD_EXT_NUNCHUK, 0));
   const wii_wpad_slot *slot = &wpad.slots[0];
   WII_CHECK(slot->stick[0] == 0 && slot->stick[1] == 0);
   WII_CHECK(slot->extension_accel[2] == WII_WPAD_NUNCHUK_ACCEL_1G);

   WII_CHECK(wii_wpad_set_nunchuk(&wpad, 0, &pushed));
   WII_CHECK(slot->extension == WII_WPAD_EXT_NUNCHUK);
   WII_CHECK_U32(slot->extension_buttons, WII_WPAD_EXT_BUTTON_C);
   WII_CHECK(slot->stick[0] == -96 && slot->stick[1] == 40);
   WII_CHECK(slot->extension_accel[0] == 1 && slot->extension_accel[2] == 3);

   const uint32_t sequence = slot->sequence;
   WII_CHECK(wii_wpad_set_nunchuk(&wpad, 0, &pushed));
   WII_CHECK_U32(slot->sequence, sequence); /* unchanged: no new report */

   WII_CHECK(wii_wpad_set_extension(&wpad, 0, WII_WPAD_EXT_NONE, 0));
   WII_CHECK(slot->stick[0] == 0 && slot->stick[1] == 0);
}
