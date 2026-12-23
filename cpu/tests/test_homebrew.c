/* SPDX-License-Identifier: GPL-2.0-or-later */
/* mkdtemp (nand_test_root.h): POSIX 2008, and on macOS the Darwin
 * extensions. Without them glibc does not declare it. */
#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE

#include "test.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "nand_test_root.h"
#include "wii/homebrew.h"

static void
put_file(const char *root, const char *relative, const char *text)
{
   char path[NAND_TEST_PATH_MAX];
   snprintf(path, sizeof(path), "%s/%s", root, relative);
   WII_CHECK(nand_test_write_host(path, text, strlen(text)));
}

static void
put_dir(const char *root, const char *relative)
{
   char path[NAND_TEST_PATH_MAX];
   snprintf(path, sizeof(path), "%s/%s", root, relative);
   WII_CHECK(mkdir(path, 0777) == 0);
}

WII_TEST(homebrew_meta_reads_the_channel_fields)
{
   static const char xml[] =
      "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
      "<app version=\"1\">\n"
      "  <name>\n    Tic &amp; Tac\n  </name>\n"
      "  <coder>someone</coder>\n"
      "  <version>1.2</version>\n"
      "  <short_description>A &lt;small&gt; game</short_description>\n"
      "  <long_description>ignored <name>not this</name></long_description>\n"
      "  <arguments>\n    <arg>--fast</arg>\n    <arg> two words </arg>\n  </arguments>\n"
      "  <no_ios_reload/>\n"
      "</app>\n";
   wii_homebrew_meta meta;
   WII_CHECK(wii_homebrew_parse_meta(xml, sizeof(xml) - 1u, &meta));
   WII_CHECK(strcmp(meta.name, "Tic & Tac") == 0);
   WII_CHECK(strcmp(meta.coder, "someone") == 0);
   WII_CHECK(strcmp(meta.version, "1.2") == 0);
   WII_CHECK(strcmp(meta.short_description, "A <small> game") == 0);
   WII_CHECK_U32(meta.arg_count, 2);
   WII_CHECK(strcmp(meta.args[0], "--fast") == 0);
   WII_CHECK(strcmp(meta.args[1], "two words") == 0);

   /* <author> stands in for <coder>; no <app>, no metadata. */
   static const char author[] = "<app><author>a</author></app>";
   WII_CHECK(wii_homebrew_parse_meta(author, sizeof(author) - 1u, &meta));
   WII_CHECK(strcmp(meta.coder, "a") == 0);
   WII_CHECK_U32(meta.arg_count, 0);
   WII_CHECK(!wii_homebrew_parse_meta("<html/>", 7, &meta));
}

WII_TEST(homebrew_meta_keeps_the_long_description)
{
   static const char xml[] =
      "<app><long_description>\n Line one &amp; a <name>quoted</name>\r\n\n"
      "Line two\n</long_description><name>Real</name></app>";
   wii_homebrew_meta meta;
   WII_CHECK(wii_homebrew_parse_meta(xml, sizeof(xml) - 1u, &meta));
   WII_CHECK(strcmp(meta.name, "Real") == 0);
   WII_CHECK(strcmp(meta.long_description,
                    "Line one & a <name>quoted</name>\r\n\nLine two") == 0);

   /* Never closed: no description, and nothing read past the text. */
   static const char open[] = "<app><name>x</name><long_description>text";
   WII_CHECK(wii_homebrew_parse_meta(open, sizeof(open) - 1u, &meta));
   WII_CHECK(meta.long_description[0] == '\0');

   /* Too long: cut, and terminated. */
   static char large[WII_HOMEBREW_LONG_TEXT * 2u];
   memset(large, 'y', sizeof(large));
   memcpy(large, "<app><long_description>", 23);
   memcpy(large + sizeof(large) - 19u, "</long_description>", 19);
   WII_CHECK(wii_homebrew_parse_meta(large, sizeof(large), &meta));
   WII_CHECK_U32((uint32_t) strlen(meta.long_description), WII_HOMEBREW_LONG_TEXT - 1u);
}

WII_TEST(homebrew_scan_lists_apps_with_a_program)
{
   nand_test_root root;
   nand_test_root_create(&root);
   put_dir(root.path, "apps");
   put_dir(root.path, "apps/zeta");
   put_file(root.path, "apps/zeta/boot.dol", "dol");
   put_dir(root.path, "apps/alpha");
   put_file(root.path, "apps/alpha/boot.elf", "elf");
   put_dir(root.path, "apps/named");
   put_file(root.path, "apps/named/boot.dol", "dol");
   put_file(root.path, "apps/named/boot.elf", "elf");
   put_file(root.path, "apps/named/meta.xml",
            "<app><name>Beta Game</name><arguments><arg>-x</arg></arguments></app>");
   put_dir(root.path, "apps/empty");
   put_file(root.path, "apps/empty/readme.txt", "no program");
   put_file(root.path, "apps/stray.dol", "not in a folder");

   wii_homebrew_app apps[8];
   const unsigned count = wii_homebrew_scan(root.path, apps, 8);
   WII_CHECK_U32(count, 3);
   /* Sorted by display name: alpha, Beta Game, zeta. */
   WII_CHECK(strcmp(apps[0].folder, "alpha") == 0);
   WII_CHECK(strcmp(apps[0].program, "boot.elf") == 0);
   WII_CHECK(strcmp(apps[0].meta.name, "alpha") == 0);
   WII_CHECK(strcmp(apps[1].folder, "named") == 0);
   WII_CHECK(strcmp(apps[1].program, "boot.dol") == 0);
   WII_CHECK(strcmp(apps[1].meta.name, "Beta Game") == 0);
   WII_CHECK(strcmp(apps[2].folder, "zeta") == 0);

   char path[256];
   const char *args[1 + WII_HOMEBREW_MAX_ARGS];
   WII_CHECK_U32(wii_homebrew_argv(&apps[1], path, sizeof(path), args), 2);
   WII_CHECK(strcmp(args[0], "sd:/apps/named/boot.dol") == 0);
   WII_CHECK(strcmp(args[1], "-x") == 0);

   /* A card without an apps folder lists nothing. */
   nand_test_root empty;
   nand_test_root_create(&empty);
   WII_CHECK_U32(wii_homebrew_scan(empty.path, apps, 8), 0);
   nand_test_root_destroy(&empty);
   nand_test_root_destroy(&root);
}

WII_TEST(homebrew_launch_request_round_trips)
{
   wii_launch_request request;
   memset(&request, 0, sizeof(request));
   snprintf(request.program, sizeof(request.program), "%s",
            "/vol/external01/wiiu/vm/sd/apps/libreshop/boot.dol");
   snprintf(request.args[0], sizeof(request.args[0]), "%s", "sd:/apps/libreshop/boot.dol");
   snprintf(request.args[1], sizeof(request.args[1]), "%s", "--with space");
   request.arg_count = 2;
   snprintf(request.return_to, sizeof(request.return_to), "%s", "wiiu/apps/launcher.wuhb");

   char text[2048];
   const size_t length = wii_launch_format(&request, text, sizeof(text));
   WII_CHECK(length > 0 && length < sizeof(text));
   WII_CHECK(strstr(text, "program=/vol/external01/wiiu/vm/sd/apps/libreshop/boot.dol\n") != NULL);

   wii_launch_request back;
   memset(&back, 0xAA, sizeof(back));
   WII_CHECK(wii_launch_parse(text, length, &back));
   WII_CHECK(strcmp(back.program, request.program) == 0);
   WII_CHECK_U32(back.arg_count, 2);
   WII_CHECK(strcmp(back.args[0], "sd:/apps/libreshop/boot.dol") == 0);
   WII_CHECK(strcmp(back.args[1], "--with space") == 0);
   WII_CHECK(strcmp(back.return_to, "wiiu/apps/launcher.wuhb") == 0);
}

WII_TEST(homebrew_launch_request_rejects_bad_input)
{
   wii_launch_request request;
   /* No program line. */
   static const char no_program[] = "arg=x\n";
   WII_CHECK(!wii_launch_parse(no_program, sizeof(no_program) - 1u, &request));
   /* CRLF line ends, comments and unknown keys are tolerated; no return. */
   static const char crlf[] = "# made by hand\r\nprogram=/a/boot.dol\r\nflavour=x\r\n";
   WII_CHECK(wii_launch_parse(crlf, sizeof(crlf) - 1u, &request));
   WII_CHECK(strcmp(request.program, "/a/boot.dol") == 0);
   WII_CHECK_U32(request.arg_count, 0);
   WII_CHECK(request.return_to[0] == '\0');
   /* An argument holding a line break cannot be written. */
   memset(&request, 0, sizeof(request));
   snprintf(request.program, sizeof(request.program), "%s", "/a/boot.dol");
   snprintf(request.args[0], sizeof(request.args[0]), "%s", "two\nlines");
   request.arg_count = 1;
   char text[512];
   WII_CHECK(wii_launch_format(&request, text, sizeof(text)) == 0);
   /* Nor can a request that does not fit. */
   request.arg_count = 0;
   WII_CHECK(wii_launch_format(&request, text, 8) == 0);
}
