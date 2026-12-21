/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <stddef.h>
#include <string.h>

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

WII_TEST(wpad_home_tap_is_the_guests_home)
{
   wii_home_button home;
   memset(&home, 0, sizeof(home));
   bool guest = true;
   WII_CHECK(!wii_home_button_update(&home, false, 1000, &guest));
   WII_CHECK(!guest);
   /* While the button is down it may still become a hold: nothing yet. */
   WII_CHECK(!wii_home_button_update(&home, true, 1016, &guest));
   WII_CHECK(!guest);
   WII_CHECK(!wii_home_button_update(&home, true, 1300, &guest));
   WII_CHECK(!guest);
   /* Released early: the guest's HOME goes down for a moment. */
   WII_CHECK(!wii_home_button_update(&home, false, 1316, &guest));
   WII_CHECK(guest);
   WII_CHECK(!wii_home_button_update(&home, false, 1316 + WII_HOME_PULSE_MS - 1, &guest));
   WII_CHECK(guest);
   WII_CHECK(!wii_home_button_update(&home, false, 1316 + WII_HOME_PULSE_MS, &guest));
   WII_CHECK(!guest);
}

WII_TEST(wpad_home_hold_stops_once_without_the_guests_home)
{
   wii_home_button home;
   memset(&home, 0, sizeof(home));
   bool guest = false;
   WII_CHECK(!wii_home_button_update(&home, true, 5000, &guest));
   WII_CHECK(!wii_home_button_update(&home, true, 5000 + WII_HOME_HOLD_MS - 1, &guest));
   WII_CHECK(wii_home_button_update(&home, true, 5000 + WII_HOME_HOLD_MS, &guest));
   WII_CHECK(!guest);
   /* Still held: no second stop. Released: no HOME for the guest. */
   WII_CHECK(!wii_home_button_update(&home, true, 9000, &guest));
   WII_CHECK(!wii_home_button_update(&home, false, 9016, &guest));
   WII_CHECK(!guest);
   /* The next press starts over. */
   WII_CHECK(!wii_home_button_update(&home, true, 10000, &guest));
   WII_CHECK(wii_home_button_update(&home, true, 10000 + WII_HOME_HOLD_MS, &guest));
}
