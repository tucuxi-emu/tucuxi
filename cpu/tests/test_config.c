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
   bool equal = a->gamepad.orientation == b->gamepad.orientation &&
                a->gamepad.stick[0] == b->gamepad.stick[0] &&
                a->gamepad.stick[1] == b->gamepad.stick[1];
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
   WII_CHECK(strcmp(small, "config gamepad orie") == 0);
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
