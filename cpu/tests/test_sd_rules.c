/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <string.h>

#include "wii/sd_rules.h"

static wii_sd_rules s_rules;
static wii_config_warnings s_warnings;

static void
parse(const char *app, const char *text)
{
   wii_sd_rules_parse(&s_rules, app, text, strlen(text), &s_warnings);
}

static wii_sd_access
to(const char *path)
{
   return wii_sd_rules_access(&s_rules, path);
}

WII_TEST(sd_rules_defaults_hide_other_programs)
{
   wii_sd_rules_defaults(&s_rules, "neverball");
   WII_CHECK(to("readme.txt") == WII_SD_READ_WRITE);
   WII_CHECK(to("fceugx/roms/a.nes") == WII_SD_READ_WRITE);
   WII_CHECK(to("apps/neverball/data/a.png") == WII_SD_READ_WRITE);
   WII_CHECK(to("Apps/NeverBall") == WII_SD_READ_WRITE);
   WII_CHECK(to("apps/neverball2/boot.dol") == WII_SD_NONE);
   WII_CHECK(to("apps/loose.txt") == WII_SD_NONE);
   WII_CHECK(to("apps2/x") == WII_SD_READ_WRITE);
   WII_CHECK(wii_sd_rules_shows_dir(&s_rules, "apps"));
   WII_CHECK(!wii_sd_rules_shows_dir(&s_rules, "apps/supertux"));
}

WII_TEST(sd_rules_read_three_levels)
{
   parse("Neverball", "# comment\r\n"
                      "neverball:\r\n"
                      "  Root: ReadOnly   # the card\r\n"
                      "  saves: readwrite\r\n"
                      "  inbox: WriteOnly\r\n"
                      "  apps:\r\n"
                      "      Root: ReadOnly\r\n"
                      "      \"my app\": None\r\n"
                      "other:\r\n"
                      "  saves: None\r\n");
   WII_CHECK_U32(s_warnings.count, 0);
   WII_CHECK(to("a.txt") == WII_SD_READ);
   WII_CHECK(to("saves/1.sav") == WII_SD_READ_WRITE);
   WII_CHECK(to("inbox/x") == WII_SD_WRITE);
   WII_CHECK(wii_sd_rules_shows_dir(&s_rules, "inbox"));
   WII_CHECK(!wii_sd_rules_shows_dir(&s_rules, "inbox/sub"));
   WII_CHECK(to("apps/supertux/boot.dol") == WII_SD_READ);
   WII_CHECK(to("apps/my app/x") == WII_SD_NONE);
   WII_CHECK(to("apps/neverball/x") == WII_SD_READ_WRITE);
}

WII_TEST(sd_rules_default_entry_comes_before_the_programs_own)
{
   const char *text = "a:\n  shared: ReadWrite\n"
                      "Default:\n  shared: ReadOnly\n  private: None\n";
   parse("a", text);
   WII_CHECK(to("shared/x") == WII_SD_READ_WRITE);
   WII_CHECK(to("private/x") == WII_SD_NONE);
   parse("b", text);
   WII_CHECK(to("shared/x") == WII_SD_READ);
}

WII_TEST(sd_rules_mistakes_are_named_and_left_out)
{
   parse("a", "a:\n"
              "  one: Maybe\n"
              "\ttwo: None\n"
              "  three/four: None\n"
              "  five:\n"
              "    six:\n"
              "      seven: None\n"
              "  eight\n"
              "b: None\n"
              "  nine: None\n");
   WII_CHECK_U32(s_warnings.count, 8);
   WII_CHECK_U32(s_warnings.entry[0].line, 2);
   WII_CHECK_U32(s_warnings.entry[1].line, 3);
   WII_CHECK_U32(s_warnings.entry[2].line, 4);
   WII_CHECK_U32(s_warnings.entry[3].line, 6);
   WII_CHECK_U32(s_warnings.entry[7].line, 10);
   WII_CHECK(to("one") == WII_SD_READ_WRITE);
   WII_CHECK(to("five/six/seven") == WII_SD_READ_WRITE);
   WII_CHECK(to("nine") == WII_SD_READ_WRITE);
}

WII_TEST(sd_rules_default_file_lets_managers_see_all_apps)
{
   parse("libreshop", wii_sd_rules_default_file());
   WII_CHECK_U32(s_warnings.count, 0);
   WII_CHECK(to("apps/anything/boot.dol") == WII_SD_READ_WRITE);
   parse("neverball", wii_sd_rules_default_file());
   WII_CHECK(to("apps/anything/boot.dol") == WII_SD_NONE);
}

WII_TEST(sd_rules_find_the_programs_folder)
{
   char app[16];
   WII_CHECK(wii_sd_rules_app("sd:/apps/neverball/boot.dol", app, sizeof(app)));
   WII_CHECK(strcmp(app, "neverball") == 0);
   WII_CHECK(!wii_sd_rules_app("sd:/apps/boot.dol", app, sizeof(app)));
   WII_CHECK(!wii_sd_rules_app("sd:/apps//boot.dol", app, sizeof(app)));
   WII_CHECK(!wii_sd_rules_app("sd:/test.dol", app, sizeof(app)));
   WII_CHECK(!wii_sd_rules_app("sd:/apps/a-name-that-is-long/boot.dol", app, sizeof(app)));
   WII_CHECK(!wii_sd_rules_app(NULL, app, sizeof(app)));
}
