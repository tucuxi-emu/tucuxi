/* SPDX-License-Identifier: GPL-2.0-or-later */
/* mkdtemp (nand_test_root.h): POSIX 2008, and on macOS the Darwin
 * extensions. Without them glibc does not declare it. */
#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE

#include "test.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "channel_test.h"
#include "nand_test_root.h"
#include "wii/channel_icon.h"
#include "wii/title.h"

/* Write a file below the root, with the folders it needs. */
static void
put_file(const char *root, const char *path, const void *data, size_t size)
{
   char full[NAND_TEST_PATH_MAX];
   snprintf(full, sizeof(full), "%s%s", root, path);
   for (char *slash = strchr(full + strlen(root) + 1, '/'); slash; slash = strchr(slash + 1, '/')) {
      *slash = '\0';
      mkdir(full, 0777);
      *slash = '/';
   }
   WII_CHECK(nand_test_write_host(full, data, size));
}

/* A TMD with contents 0 (id 0xA) and 1 (id 0xB), listed out of order, that
 * starts the content with index @p boot. */
static void
put_tmd(const char *root, const char *folder, unsigned boot)
{
   uint8_t tmd[0x1E4 + 2 * 0x24] = { 0 };
   char path[128];
   tmd[0x1DF] = 2;
   tmd[0x1E1] = (uint8_t) boot;
   tmd[0x1E4 + 3] = 0x0B;
   tmd[0x1E4 + 5] = 1;
   tmd[0x1E4 + 7] = 1;
   tmd[0x208 + 3] = 0x0A;
   tmd[0x208 + 5] = 0;
   tmd[0x208 + 7] = 1;
   snprintf(path, sizeof(path), "%s/title.tmd", folder);
   put_file(root, path, tmd, sizeof(tmd));
}

static void
put_utf16(uint8_t *at, const uint16_t *text, size_t count)
{
   for (size_t i = 0; i < count; i++) {
      at[2 * i] = (uint8_t) (text[i] >> 8);
      at[2 * i + 1] = (uint8_t) text[i];
   }
}

WII_TEST(title_id_comes_from_an_installed_path)
{
   uint64_t id = 5;
   WII_CHECK(wii_title_from_path("/vol/x/nand/title/00010001/54455354/content/0000000b.app", &id));
   WII_CHECK(id == 0x0001000154455354ull);
   /* An earlier folder named "title" does not hide it. */
   WII_CHECK(wii_title_from_path("/a/title/b/title/00010001/5445535A/content/1.app", &id));
   WII_CHECK(id == 0x000100015445535Aull);
   id = 5;
   WII_CHECK(!wii_title_from_path("/sd/apps/title/boot.dol", &id));
   WII_CHECK(!wii_title_from_path("/title/00010001/54455354/data/x.bin", &id));
   WII_CHECK(!wii_title_from_path("/title/0001/54455354/content/x.app", &id));
   WII_CHECK(!wii_title_from_path("/title/00010001", &id));
   WII_CHECK(id == 5);

   char code[WII_TITLE_CODE];
   wii_title_code(0x0001000154455354ull, code);
   WII_CHECK(strcmp(code, "TEST") == 0);
   wii_title_code(0x0001000100000002ull, code);
   WII_CHECK(strcmp(code, "00000002") == 0);
}

WII_TEST(title_scan_lists_what_can_start)
{
   nand_test_root root;
   nand_test_root_create(&root);
   static wii_nand nand;
   WII_CHECK(wii_nand_init(&nand, root.path));
   wii_title titles[4];
   WII_CHECK_U32(wii_title_scan(&nand, titles, 4), 0); /* no /title yet */

   /* A banner with an accented English name on two lines. */
   static const uint16_t japanese[] = { 0x9006, 0x8EE2 };
   static const uint16_t line1[] = { 'Z', 0x00E9, 'd', ' ' };
   static const uint16_t line2[] = { 'T', 'w', 'o' };
   uint8_t banner[0x80 + 0x1C + 10 * 84] = { 0 };
   memcpy(banner + 0x80, "IMET", 4);
   uint8_t *names = banner + 0x80 + 0x1C;
   put_utf16(names, japanese, 2);
   put_utf16(names + 84, line1, 4);
   put_utf16(names + 84 + 42, line2, 3);
   put_tmd(root.path, "/title/00010001/54455354/content", 1);
   put_file(root.path, "/title/00010001/54455354/content/0000000a.app", banner, sizeof(banner));
   put_file(root.path, "/title/00010001/54455354/content/0000000b.app", "dol", 3);

   /* No English name: the first there is. */
   memset(names + 84, 0, 84);
   put_tmd(root.path, "/title/00010001/5445534a/content", 1);
   put_file(root.path, "/title/00010001/5445534a/content/0000000a.app", banner, sizeof(banner));
   put_file(root.path, "/title/00010001/5445534a/content/0000000b.app", "dol", 3);

   /* No banner: its code. */
   put_tmd(root.path, "/title/00010001/41424344/content", 1);
   put_file(root.path, "/title/00010001/41424344/content/0000000b.app", "dol", 3);

   /* Left out: no boot content, no TMD, and folders that are not titles. */
   put_tmd(root.path, "/title/00010001/4e4f4e45/content", 1);
   put_file(root.path, "/title/00010001/4e4f5444/data/save", "x", 1);
   put_file(root.path, "/title/00010001/other/x", "x", 1);
   put_tmd(root.path, "/title/00000001/00000002/content", 1);

   WII_CHECK_U32(wii_title_scan(&nand, titles, 4), 3);
   WII_CHECK(strcmp(titles[0].name, "ABCD") == 0);
   WII_CHECK(strcmp(titles[1].name, "Z\xC3\xA9" "d Two") == 0);
   WII_CHECK(strcmp(titles[1].code, "TEST") == 0);
   WII_CHECK(titles[1].id == 0x0001000154455354ull);
   WII_CHECK(strcmp(titles[1].program, "/title/00010001/54455354/content/0000000b.app") == 0);
   WII_CHECK(strcmp(titles[2].name, "\xE9\x80\x86\xE8\xBB\xA2") == 0);
   WII_CHECK_U32(wii_title_scan(&nand, titles, 1), 1);
   nand_test_root_destroy(&root);
}

WII_TEST(title_picture_comes_from_its_first_content)
{
   static channel_bytes channel;
   static uint8_t picture[WII_CHANNEL_ICON_BYTES];
   nand_test_root root;
   nand_test_root_create(&root);
   static wii_nand nand;
   WII_CHECK(wii_nand_init(&nand, root.path));
   channel_make(&channel, "Made up");
   put_tmd(root.path, "/title/00010001/54455354/content", 1);
   put_file(root.path, "/title/00010001/54455354/content/0000000a.app", channel.data,
            channel.size);
   put_file(root.path, "/title/00010001/54455354/content/0000000b.app", "dol", 3);
   WII_CHECK(wii_title_picture(&nand, 0x0001000154455354ull, picture));
   WII_CHECK_U32(picture[(38u * WII_CHANNEL_ICON_WIDTH + 70u) * 4u], 255);
   WII_CHECK(!wii_title_picture(&nand, 0x0001000154455355ull, picture));

   wii_title title;
   WII_CHECK_U32(wii_title_scan(&nand, &title, 1), 1);
   WII_CHECK(strcmp(title.name, "Made up") == 0);
   nand_test_root_destroy(&root);
}
