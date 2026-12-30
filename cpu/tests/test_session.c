/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <string.h>

#include "wii/session.h"

WII_TEST(session_crc32_is_the_zip_one)
{
   WII_CHECK_U32(wii_session_crc32((const uint8_t *) "123456789", 9), 0xCBF43926u);
   WII_CHECK_U32(wii_session_crc32(NULL, 0), 0u);
}

WII_TEST(session_names_a_program_by_its_folder_or_file)
{
   char name[WII_SESSION_NAME];
   wii_session_program_name("/vol/external01/wiiu/vm/sd/apps/ClassiCube/boot.dol", name);
   WII_CHECK(strcmp(name, "ClassiCube") == 0);
   wii_session_program_name("sd/apps/Snake Wii/boot.elf", name);
   WII_CHECK(strcmp(name, "Snake Wii") == 0);
   wii_session_program_name("/wiiu/vm/test_dev.dol", name);
   WII_CHECK(strcmp(name, "test_dev") == 0);
   wii_session_program_name("boot.dol", name);
   WII_CHECK(strcmp(name, "boot") == 0);
   wii_session_program_name("/wiiu/vm/nand/title/00010001/54455354/content/0000000b.app", name);
   WII_CHECK(strcmp(name, "TEST") == 0);
   wii_session_program_name("usb:/wbfs/A Game [ABCD01]/ABCD01.wbfs", name);
   WII_CHECK(strcmp(name, "A Game") == 0);
   wii_session_program_name("usb:/wbfs/A Game [ABCD02]/ABCD01.wbfs", name);
   WII_CHECK(strcmp(name, "ABCD01") == 0);
   wii_session_program_name("ABCD01.wbfs", name);
   WII_CHECK(strcmp(name, "ABCD01") == 0);
   wii_session_program_name("", name);
   WII_CHECK(strcmp(name, "none") == 0);
   wii_session_program_name("apps/a\nb/boot.dol", name);
   WII_CHECK(strcmp(name, "a_b") == 0);
   char path[300];
   memset(path, 'x', sizeof(path) - 1u);
   path[sizeof(path) - 1u] = '\0';
   wii_session_program_name(path, name);
   WII_CHECK_U32((uint32_t) strlen(name), WII_SESSION_NAME - 1u);
}

WII_TEST(session_ids_sort_by_time_and_are_folder_names)
{
   wii_session s = { .name = "240p Test: Suite!", .started = { 2026, 12, 6, 9, 5, 7 } };
   wii_session_make_id(&s, 0x00013F2Bu);
   WII_CHECK(strcmp(s.id, "20261206-090507-240p-test-suite-3f2a") == 0);
   strcpy(s.name, "../..");
   wii_session_make_id(&s, 1);
   WII_CHECK(strcmp(s.id, "20261206-090507-program-0001") == 0);
   memset(s.name, 'Q', sizeof(s.name) - 1u);
   wii_session_make_id(&s, 1);
   WII_CHECK(strcmp(s.id, "20261206-090507-qqqqqqqqqqqqqqqqqqqqqqqq-0001") == 0);
}

WII_TEST(session_text_tells_a_running_program_from_an_ended_one)
{
   char text[1024];
   wii_session s = { .id = "x", .name = "ClassiCube", .build = "Tucuxi Dev", .commit = "abc1234",
                     .program = "/apps/ClassiCube/boot.dol", .size = 1447968, .crc32 = 0xAB,
                     .started = { 2026, 12, 26, 19, 35, 2 } };
   const size_t used = wii_session_format(&s, text, sizeof(text));
   WII_CHECK(used == strlen(text));
   WII_CHECK(strcmp(text, "format=1\nid=x\nname=ClassiCube\nbuild=Tucuxi Dev\ncommit=abc1234\n"
                          "program=/apps/ClassiCube/boot.dol\nsize=1447968\ncrc32=000000AB\n"
                          "started=2026-12-26 19:35:02\nstate=running\n") == 0);
   s.halt = "sc";
   s.seconds = 90;
   s.sd_failures = 3;
   (void) wii_session_format(&s, text, sizeof(text));
   WII_CHECK(strstr(text, "state=ended\nhalt=sc\nseconds=90\nsd_written=0\nsd_removed=0\n"
                          "sd_failures=3\n") != NULL);
   WII_CHECK_U32((uint32_t) wii_session_format(&s, text, used + 5u), 0u);
   WII_CHECK_U32((uint32_t) wii_session_format(&s, text, 10), 0u);
}
