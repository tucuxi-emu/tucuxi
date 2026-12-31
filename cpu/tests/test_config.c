/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <stdio.h>
#include <string.h>

#include "wii/config.h"

static wii_config_warnings s_warnings;

static wii_config
parse(const char *text)
{
   wii_config config;
   wii_config_parse(&config, text, strlen(text), &s_warnings);
   return config;
}

static bool
same(const wii_config *a, const wii_config *b)
{
   bool equal = a->draw_limit == b->draw_limit && a->overlay.corner == b->overlay.corner &&
                a->overlay.screens == b->overlay.screens &&
                a->gamepad.orientation == b->gamepad.orientation &&
                a->gamepad.stick[0] == b->gamepad.stick[0] &&
                a->gamepad.stick[1] == b->gamepad.stick[1];
   for (unsigned i = 0; i < WII_OVERLAY_ITEMS; i++) {
      equal = equal && a->overlay.item[i] == b->overlay.item[i];
   }
   for (unsigned i = 0; i < WII_PAD_BUTTON_COUNT; i++) {
      equal = equal && a->gamepad.button[i] == b->gamepad.button[i];
   }
   return equal;
}

static bool
is_default(const wii_config *config)
{
   wii_config defaults;
   wii_config_defaults(&defaults);
   return same(config, &defaults);
}

/* The text has one mistake, on this line, and changes nothing. */
static void
check_rejected(const char *text, unsigned line, const char *warning)
{
   const wii_config config = parse(text);
   WII_CHECK(is_default(&config));
   WII_CHECK_U32(s_warnings.count, 1u);
   WII_CHECK_U32(s_warnings.entry[0].line, line);
   if (strcmp(s_warnings.entry[0].text, warning) != 0) {
      wii_test_failure(__FILE__, __LINE__, s_warnings.entry[0].text);
   }
}

WII_TEST(config_reads_every_kind_of_setting)
{
   const wii_config config = parse("[gamepad]\n"
                                   "orientation = sideways\n"
                                   "left_stick = dpad\n"
                                   "right_stick = none\n"
                                   "x = up\n"
                                   "right_stick_click = nunchuk_z\n");
   WII_CHECK_U32(s_warnings.count, 0u);
   WII_CHECK(config.gamepad.orientation == WII_PAD_SIDEWAYS);
   WII_CHECK(config.gamepad.stick[0] == WII_PAD_STICK_DPAD);
   WII_CHECK(config.gamepad.stick[1] == WII_PAD_STICK_NONE);
   WII_CHECK(config.gamepad.button[WII_PAD_X] == WII_PAD_TARGET_UP);
   WII_CHECK(config.gamepad.button[WII_PAD_RIGHT_STICK_CLICK] == WII_PAD_TARGET_NUNCHUK_Z);
   /* What it does not mention is the default. */
   WII_CHECK(config.gamepad.button[WII_PAD_A] == WII_PAD_TARGET_A);
}

WII_TEST(config_accepts_how_people_write_files)
{
   /* A byte order mark, CRLF, tabs, any case, comments, no last line end. */
   const wii_config config = parse("\xEF\xBB\xBF; my settings\r\n"
                                   "\r\n"
                                   "  [ GamePad ]  # the section\r\n"
                                   "\tORIENTATION=SideWays\r\n"
                                   "A   =   b ; swapped\r\n"
                                   "# b = 1\r\n"
                                   "x = 1\r\n"
                                   "x = 2");
   WII_CHECK_U32(s_warnings.count, 0u);
   WII_CHECK(config.gamepad.orientation == WII_PAD_SIDEWAYS);
   WII_CHECK(config.gamepad.button[WII_PAD_A] == WII_PAD_TARGET_B);
   WII_CHECK(config.gamepad.button[WII_PAD_B] == WII_PAD_TARGET_B);
   WII_CHECK(config.gamepad.button[WII_PAD_X] == WII_PAD_TARGET_2);
}

WII_TEST(config_empty_file_is_the_defaults)
{
   const wii_config config = parse("");
   WII_CHECK(is_default(&config));
   WII_CHECK_U32(s_warnings.count, 0u);
}

WII_TEST(config_mistakes_keep_the_default_and_name_the_line)
{
   check_rejected("[gamepad]\n\nq = A\n", 3, "unknown key 'q'");
   check_rejected("[gamepad]\na = C\n", 2, "'C' is not a value for a");
   check_rejected("[gamepad]\na =\n", 2, "'' is not a value for a");
   check_rejected("[gamepad]\nleft_stick = up\n", 2, "'up' is not a value for left_stick");
   check_rejected("[gamepad]\norientation = 1\n", 2, "'1' is not a value for orientation");
   check_rejected("[gamepad]\na B\n", 2, "no '=' in 'a B'");
   check_rejected("[gamepad]\n= B\n", 2, "unknown key ''");
   check_rejected("a = B\n", 1, "'a = B' is not below a [section]");
   /* One warning for a section, not one for each of its keys. */
   check_rejected("[video]\na = B\nb = A\n", 1, "unknown section '[video]', skipped");
   check_rejected("[gamepad\na = B\n", 1, "unknown section '[gamepad', skipped");
   check_rejected("[\n", 1, "unknown section '[', skipped");
   /* Bytes that are not ASCII do not reach the report. */
   check_rejected("[gamepad]\na = \xC3\xA9\n", 2, "'\?\?' is not a value for a");
}

WII_TEST(config_goes_on_after_a_mistake)
{
   const wii_config config = parse("[video]\n"
                                   "a = 1\n"
                                   "[gamepad]\n"
                                   "nonsense\n"
                                   "a = B\n"
                                   "a = wrong\n");
   WII_CHECK_U32(s_warnings.count, 3u);
   WII_CHECK_U32(s_warnings.entry[1].line, 4u);
   WII_CHECK_U32(s_warnings.entry[2].line, 6u);
   WII_CHECK(config.gamepad.button[WII_PAD_A] == WII_PAD_TARGET_B);
}

WII_TEST(config_skips_overlong_lines)
{
   char text[1024];
   char blanks[301];
   memset(blanks, ' ', sizeof(blanks) - 1u);
   blanks[sizeof(blanks) - 1u] = '\0';
   snprintf(text, sizeof(text), "[gamepad]\na =%sB\nb = A\n", blanks);
   wii_config config = parse(text);
   WII_CHECK_U32(s_warnings.count, 1u);
   WII_CHECK_U32(s_warnings.entry[0].line, 2u);
   WII_CHECK(config.gamepad.button[WII_PAD_A] == WII_PAD_TARGET_A);
   WII_CHECK(config.gamepad.button[WII_PAD_B] == WII_PAD_TARGET_A);

   /* A comment may be as long as it likes. */
   snprintf(text, sizeof(text), "[gamepad]\na = B ;%sx\n", blanks);
   config = parse(text);
   WII_CHECK_U32(s_warnings.count, 0u);
   WII_CHECK(config.gamepad.button[WII_PAD_A] == WII_PAD_TARGET_B);
}

WII_TEST(config_refuses_utf16_with_one_warning)
{
   static const char text[] = "\xFF\xFE[\0g\0]\0\n\0";
   wii_config config;
   wii_config_parse(&config, text, sizeof(text) - 1u, &s_warnings);
   WII_CHECK(is_default(&config));
   WII_CHECK_U32(s_warnings.count, 1u);
   WII_CHECK_U32(s_warnings.entry[0].line, 0u);
}

WII_TEST(config_counts_the_warnings_it_does_not_keep)
{
   char text[512] = "[gamepad]\n";
   for (unsigned i = 0; i < WII_CONFIG_WARNINGS_KEPT + 3u; i++) {
      strcat(text, "wrong = A\n");
   }
   const wii_config config = parse(text);
   WII_CHECK_U32(s_warnings.count, WII_CONFIG_WARNINGS_KEPT + 3u);
   char summary[2048];
   wii_config_summary(&config, &s_warnings, summary, sizeof(summary));
   WII_CHECK(strstr(summary, "config warning line 9: unknown key 'wrong'\n") != NULL);
   WII_CHECK(strstr(summary, "line 10") == NULL);
   WII_CHECK(strstr(summary, "config warnings not shown: 3\n") != NULL);
   /* It may be cut, but not overrun. */
   char small[20];
   wii_config_summary(&config, &s_warnings, small, sizeof(small));
   WII_CHECK(strcmp(small, "config graphics dra") == 0);
}

WII_TEST(config_default_file_reads_back_as_the_defaults)
{
   wii_config defaults;
   wii_config_defaults(&defaults);
   char text[WII_CONFIG_FILE_MAX];
   const size_t size = wii_config_format(&defaults, text, sizeof(text));
   WII_CHECK(size > 0);
   WII_CHECK_U32((uint32_t) strlen(text), (uint32_t) size);
   const wii_config config = parse(text);
   WII_CHECK_U32(s_warnings.count, 0u);
   WII_CHECK(is_default(&config));
   WII_CHECK(wii_config_format(&defaults, text, size) == 0);
}

WII_TEST(config_file_holds_every_setting)
{
   /* Every value differs from its default, so a key the file left out, or
    * wrote under another name, would come back wrong. */
   wii_config changed;
   wii_config_defaults(&changed);
   changed.gamepad.orientation = WII_PAD_SIDEWAYS;
   changed.gamepad.stick[0] = WII_PAD_STICK_DPAD;
   changed.gamepad.stick[1] = WII_PAD_STICK_NONE;
   for (unsigned i = 0; i < WII_PAD_BUTTON_COUNT; i++) {
      changed.gamepad.button[i] =
         (wii_pad_target) ((changed.gamepad.button[i] + 1u + i) % WII_PAD_TARGET_COUNT);
   }
   char text[WII_CONFIG_FILE_MAX];
   WII_CHECK(wii_config_format(&changed, text, sizeof(text)) > 0);
   const wii_config config = parse(text);
   WII_CHECK_U32(s_warnings.count, 0u);
   WII_CHECK(same(&config, &changed));
}

WII_TEST(config_draw_limit_is_a_number_in_its_range)
{
   wii_config config = parse("[graphics]\ndraw_limit = 700 ; more\n[gamepad]\na = B\n");
   WII_CHECK_U32(s_warnings.count, 0u);
   WII_CHECK_U32(config.draw_limit, 700u);
   WII_CHECK(config.gamepad.button[WII_PAD_A] == WII_PAD_TARGET_B);

   check_rejected("[graphics]\ndraw_limit = 511\n", 2,
                  "'511' is not 512 to 4096, for draw_limit");
   check_rejected("[graphics]\ndraw_limit = 4097\n", 2,
                  "'4097' is not 512 to 4096, for draw_limit");
   check_rejected("[graphics]\ndraw_limit = 0x400\n", 2,
                  "'0x400' is not 512 to 4096, for draw_limit");
   check_rejected("[graphics]\ndraw_limit = 4294967808\n", 2,
                  "'4294967808' is not 512 to 4096, for draw_limit");
   check_rejected("[graphics]\ndraw_limit =\n", 2, "'' is not 512 to 4096, for draw_limit");
   /* Keys belong to their own section. */
   check_rejected("[gamepad]\ndraw_limit = 1024\n", 2, "unknown key 'draw_limit'");
   check_rejected("[graphics]\na = B\n", 2, "unknown key 'a'");
}

/* A title's file is read over the general settings, and holds only what
 * differs from them. */
WII_TEST(config_title_settings_go_over_the_general_ones)
{
   const wii_config general = parse("[gamepad]\na = 2\nb = 1\n");
   wii_config title = general;
   char text[WII_CONFIG_FILE_MAX];

   WII_CHECK_U32((uint32_t) wii_config_format_changes(&title, &general, "Name", text,
                                                      sizeof(text)), 0u);
   title.draw_limit = 4096u;
   title.gamepad.button[WII_PAD_B] = WII_PAD_TARGET_NONE;
   const size_t size = wii_config_format_changes(&title, &general, "Two\nLines", text,
                                                 sizeof(text));
   WII_CHECK(size == strlen(text) && size > 0);
   WII_CHECK(strncmp(text, "; Settings for TwoLines\n", 24) == 0);
   WII_CHECK(strstr(text, "\n[graphics]\ndraw_limit = 4096\n") != NULL);
   WII_CHECK(strstr(text, "\n[gamepad]\nb = none\n") != NULL);
   WII_CHECK(strstr(text, "a = ") == NULL);

   wii_config read = general;
   wii_config_apply(&read, text, size, &s_warnings);
   WII_CHECK_U32(s_warnings.count, 0u);
   WII_CHECK(same(&read, &title));

   /* What it does not name follows the general settings. */
   read = parse("[gamepad]\na = home\n");
   wii_config_apply(&read, text, size, &s_warnings);
   WII_CHECK(read.gamepad.button[WII_PAD_A] == WII_PAD_TARGET_HOME);
   WII_CHECK(read.gamepad.button[WII_PAD_B] == WII_PAD_TARGET_NONE);

   /* A mistake in it leaves the general setting, not the default. */
   read = general;
   wii_config_apply(&read, "[gamepad]\na = C\n", 16, &s_warnings);
   WII_CHECK_U32(s_warnings.count, 1u);
   WII_CHECK(same(&read, &general));

   WII_CHECK_U32((uint32_t) wii_config_format_changes(&title, &general, "Name", text, 40), 0u);
}

static void
check_title(const char *program, const char *expected)
{
   char id[WII_CONFIG_TITLE_ID_MAX] = "";
   const bool found = wii_config_title_id(program, id, sizeof(id));
   WII_CHECK(found == (expected != NULL));
   if (found && strcmp(id, expected) != 0) {
      wii_test_failure(__FILE__, __LINE__, id);
   }
}

WII_TEST(config_titles_have_names_of_their_own)
{
   check_title("nand:/title/00010001/57585941/content/00000001.app", "nand-WXYA");
   check_title("nand:/title/00010001/5758592e/content/00000001.app", "nand-00010001-5758592e");
   check_title("nand:/title/00010002/57585941/content/00000001.app", "nand-00010002-57585941");
   check_title("nand:/title/0001/57585941/content/1.app", NULL);
   check_title("nand:/title/00010001/5758594x/content/1.app", NULL);
   check_title("/vol/external01/wiiu/vm/sd/apps/My App/boot.dol", "app-My App");
   check_title("apps/two/boot.elf", "app-two");
   check_title("/vol/external01/wiiu/vm/demo.dol", "file-demo.dol");
   check_title("/myapps/two/boot.dol", "file-boot.dol");
   check_title("/vol/external01/wiiu/vm/sd/apps/boot.dol", "file-boot.dol");
   check_title("demo.dol", "file-demo.dol");
   check_title("/vol/external01/wiiu/vm/discs/A Game [ABCD01]/ABCD01.wbfs", "file-ABCD01.wbfs");
   check_title("/vol/external01/", NULL);
   check_title("", NULL);
   char small[8];
   WII_CHECK(!wii_config_title_id("apps/folder/boot.dol", small, sizeof(small)));
}

/* The same disc has the same settings, whatever its image is called. */
WII_TEST(config_discs_go_by_their_id)
{
   char id[WII_CONFIG_TITLE_ID_MAX];
   WII_CHECK(wii_config_disc_title_id("ABCD01", id, sizeof(id)));
   WII_CHECK(strcmp(id, "disc-ABCD01") == 0);
   WII_CHECK(!wii_config_disc_title_id("AB/D01", id, sizeof(id)));
   WII_CHECK(!wii_config_disc_title_id("", id, sizeof(id)));
   WII_CHECK(!wii_config_disc_title_id("ABCD011", id, sizeof(id)));
   WII_CHECK(!wii_config_disc_title_id("ABCD01", id, 8));
}

/* A menu can show every setting, reach every value and come back. */
WII_TEST(config_menu_steps_go_round_every_value)
{
   wii_config defaults;
   wii_config_defaults(&defaults);
   for (unsigned key = 0; key < wii_config_keys(); key++) {
      wii_config config = defaults;
      char text[32];
      unsigned steps = 0;
      WII_CHECK(wii_config_label(key) != NULL && wii_config_help(key) != NULL);
      do {
         wii_config_value(&config, key, text, sizeof(text));
         WII_CHECK(text[0] != '\0');
         wii_config_step(&config, key, true);
         for (unsigned other = 0; other < wii_config_keys(); other++) {
            WII_CHECK(other == key || wii_config_equal(&config, &defaults, other));
         }
         steps++;
      } while (!wii_config_equal(&config, &defaults, key) && steps < 100u);
      WII_CHECK(steps > 1u && steps < 100u);
      wii_config_step(&config, key, false);
      wii_config_step(&config, key, true);
      WII_CHECK(wii_config_equal(&config, &defaults, key));
   }
   wii_config config = defaults;
   config.draw_limit = 700u;
   wii_config_step(&config, 0, true);
   WII_CHECK_U32(config.draw_limit, 1024u);
   config.draw_limit = 700u;
   wii_config_step(&config, 0, false);
   WII_CHECK_U32(config.draw_limit, 512u);
}

WII_TEST(config_overlay_lines_are_switches)
{
   const wii_config config = parse("[overlay]\nfps = on\nTime = ON\ncorner = bottom_right\n"
                                   "screens = tv\n");
   WII_CHECK_U32(s_warnings.count, 0u);
   WII_CHECK(config.overlay.item[WII_OVERLAY_FPS] && config.overlay.item[WII_OVERLAY_TIME]);
   WII_CHECK(!config.overlay.item[WII_OVERLAY_SPEED] && !config.overlay.item[WII_OVERLAY_DRAWS]);
   WII_CHECK(config.overlay.corner == WII_OVERLAY_BOTTOM_RIGHT);
   WII_CHECK(config.overlay.screens == WII_OVERLAY_TV);
   check_rejected("[overlay]\nspeed = yes\n", 2, "'yes' is not a value for speed");

   wii_config copy;
   wii_config_defaults(&copy);
   unsigned headings = 0;
   for (unsigned key = 0; key < wii_config_keys(); key++) {
      headings += wii_config_heading(key) != NULL;
      wii_config_copy(&copy, &config, key);
   }
   WII_CHECK(same(&copy, &config));
   WII_CHECK_U32(headings, 4u);
   WII_CHECK(wii_config_heading(0) != NULL);
}

WII_TEST(config_frame_dump_is_off_until_asked_for)
{
   WII_CHECK(!parse("").frame_dump);
   const wii_config config = parse("[debug]\nframe_dump = on\n");
   WII_CHECK_U32(s_warnings.count, 0u);
   WII_CHECK(config.frame_dump);
   check_rejected("[debug]\nframe_dump = 1\n", 2, "'1' is not a value for frame_dump");
   char text[WII_CONFIG_FILE_MAX];
   WII_CHECK(wii_config_format(&config, text, sizeof(text)) != 0u);
   WII_CHECK(strstr(text, "[debug]\n") != NULL);
   WII_CHECK(parse(text).frame_dump);
}
