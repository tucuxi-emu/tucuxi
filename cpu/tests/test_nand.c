/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Host tests for the NAND model (nand.c) and the SYSCONF generator. */
#define _POSIX_C_SOURCE 200809L
/* macOS 27's SDK declares mkdtemp only at __DARWIN_C_FULL, which a strict
 * _POSIX_C_SOURCE hides; _DARWIN_C_SOURCE restores it. Ignored elsewhere. */
#define _DARWIN_C_SOURCE

#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "nand_test_root.h"
#include "wii/nand.h"
#include "wii/sysconf.h"

static const wii_nand_attr s_attr = { 0x1000u, 1u, 3u, 1u, 0u, 0u };

/* ---- Path rules --------------------------------------------------------- */

WII_TEST(nand_check_path_rules)
{
   WII_CHECK(wii_nand_check_path("/a", false) == WII_FS_OK);
   WII_CHECK(wii_nand_check_path("/shared2/sys/SYSCONF", false) == WII_FS_OK);
   WII_CHECK(wii_nand_check_path("/", true) == WII_FS_OK);
   WII_CHECK(wii_nand_check_path("/", false) == WII_FS_EINVAL);
   WII_CHECK(wii_nand_check_path("", true) == WII_FS_EINVAL);
   WII_CHECK(wii_nand_check_path("a/b", false) == WII_FS_EINVAL);
   WII_CHECK(wii_nand_check_path("/a/", false) == WII_FS_EINVAL);
   WII_CHECK(wii_nand_check_path("//a", false) == WII_FS_EINVAL);
   WII_CHECK(wii_nand_check_path("/a//b", false) == WII_FS_EINVAL);
   /* Twelve-byte names are the IOS limit. */
   WII_CHECK(wii_nand_check_path("/abcdefghijkl", false) == WII_FS_OK);
   WII_CHECK(wii_nand_check_path("/abcdefghijklm", false) == WII_FS_EINVAL);
   /* 63 characters fit the 64-byte IPC path; 64 do not. */
   WII_CHECK(wii_nand_check_path("/aaaaaaaaaaa/bbbbbbbbbbb/ccccccccccc/ddddddddddd/eeeeeeeeeee/ff",
                                 false) == WII_FS_OK);
   WII_CHECK(wii_nand_check_path("/aaaaaaaaaaa/bbbbbbbbbbb/ccccccccccc/ddddddddddd/eeeeeeeeeee/fff",
                                 false) == WII_FS_EINVAL);
   WII_CHECK(wii_nand_check_path("/1/2/3/4/5/6/7/8", false) == WII_FS_OK);
   WII_CHECK(wii_nand_check_path("/1/2/3/4/5/6/7/8/9", false) == WII_FS_ETOOMANYPATHCOMP);
}

WII_TEST(nand_check_path_rejects_host_escapes)
{
   WII_CHECK(wii_nand_check_path("/..", false) == WII_FS_EINVAL);
   WII_CHECK(wii_nand_check_path("/../etc", false) == WII_FS_EINVAL);
   WII_CHECK(wii_nand_check_path("/a/../../b", false) == WII_FS_EINVAL);
   WII_CHECK(wii_nand_check_path("/.", false) == WII_FS_EINVAL);
   WII_CHECK(wii_nand_check_path("/a/./b", false) == WII_FS_EINVAL);
   WII_CHECK(wii_nand_check_path("/a\\..\\b", false) == WII_FS_EINVAL);
   WII_CHECK(wii_nand_check_path("/sd:", false) == WII_FS_EINVAL);
   WII_CHECK(wii_nand_check_path("/a\nb", false) == WII_FS_EINVAL);
   /* Dots inside a name are ordinary characters. */
   WII_CHECK(wii_nand_check_path("/..a", false) == WII_FS_OK);
   WII_CHECK(wii_nand_check_path("/save.bin", false) == WII_FS_OK);
}

WII_TEST(nand_init_requires_a_directory)
{
   nand_test_root root;
   wii_nand nand;
   char file[NAND_TEST_PATH_MAX];

   nand_test_root_create(&root);
   WII_CHECK(wii_nand_init(&nand, root.path));
   snprintf(file, sizeof(file), "%s/plain", root.path);
   WII_CHECK(nand_test_write_host(file, "x", 1));
   WII_CHECK(!wii_nand_init(&nand, file));
   snprintf(file, sizeof(file), "%s/missing", root.path);
   WII_CHECK(!wii_nand_init(&nand, file));
   nand_test_root_destroy(&root);
}

/* ---- Traversal ---------------------------------------------------------- */

WII_TEST(nand_traversal_never_reaches_the_host_outside_the_root)
{
   nand_test_root root;
   wii_nand nand;
   wii_nand_attr attr;
   char outside[NAND_TEST_PATH_MAX];
   char escape[NAND_TEST_PATH_MAX];
   struct stat info;
   int handle = -1;

   nand_test_root_create(&root);
   WII_CHECK(wii_nand_init(&nand, root.path));
   /* A file beside the root that a ".." path would name. */
   snprintf(outside, sizeof(outside), "%s-victim", root.path);
   WII_CHECK(nand_test_write_host(outside, "keep", 4));

   WII_CHECK(wii_nand_create_file(&nand, "/../escape", &s_attr) == WII_FS_EINVAL);
   WII_CHECK(wii_nand_create_dir(&nand, "/..", &s_attr) == WII_FS_EINVAL);
   WII_CHECK(wii_nand_delete(&nand, "/..") == WII_FS_EINVAL);
   WII_CHECK(wii_nand_open(&nand, "/../x", WII_NAND_MODE_READ, &handle) == WII_FS_EINVAL);
   WII_CHECK(wii_nand_create_file(&nand, "/f", &s_attr) == WII_FS_OK);
   WII_CHECK(wii_nand_rename(&nand, "/f", "/../f") == WII_FS_EINVAL);
   WII_CHECK(wii_nand_get_attr(&nand, "/..", &attr) == WII_FS_EINVAL);
   WII_CHECK(wii_nand_set_attr(&nand, "/..", &s_attr) == WII_FS_EINVAL);

   WII_CHECK(stat(outside, &info) == 0 && info.st_size == 4);
   snprintf(escape, sizeof(escape), "%s/../escape", root.path);
   WII_CHECK(stat(escape, &info) != 0);
   remove(outside);
   nand_test_root_destroy(&root);
}

/* ---- Directories -------------------------------------------------------- */

WII_TEST(nand_create_dir_and_file_errors)
{
   nand_test_root root;
   wii_nand nand;
   uint32_t size = 99;
   char host[NAND_TEST_PATH_MAX];

   nand_test_root_create(&root);
   WII_CHECK(wii_nand_init(&nand, root.path));
   WII_CHECK(wii_nand_create_dir(&nand, "/dir", &s_attr) == WII_FS_OK);
   WII_CHECK(wii_nand_create_dir(&nand, "/dir", &s_attr) == WII_FS_EEXIST);
   WII_CHECK(wii_nand_create_file(&nand, "/dir/file", &s_attr) == WII_FS_OK);
   WII_CHECK(wii_nand_create_file(&nand, "/dir/file", &s_attr) == WII_FS_EEXIST);
   WII_CHECK(wii_nand_create_dir(&nand, "/dir/file", &s_attr) == WII_FS_EEXIST);
   WII_CHECK(wii_nand_create_file(&nand, "/none/file", &s_attr) == WII_FS_ENOENT);
   WII_CHECK(wii_nand_create_file(&nand, "/dir/file/x", &s_attr) == WII_FS_EINVAL);
   WII_CHECK(wii_nand_create_dir(&nand, "/", &s_attr) == WII_FS_EINVAL);
   WII_CHECK(wii_nand_create_file(&nand, "/1/2/3/4/5/6/7/8/9", &s_attr) ==
             WII_FS_ETOOMANYPATHCOMP);

   snprintf(host, sizeof(host), "%s/dir/file", root.path);
   WII_CHECK(nand_test_host_size(host, &size) && size == 0);
   nand_test_root_destroy(&root);
}

WII_TEST(nand_attributes_are_recorded_and_moved)
{
   nand_test_root root;
   wii_nand nand;
   wii_nand_attr attr;
   const wii_nand_attr changed = { 0x2000u, 7u, 1u, 1u, 1u, 0x20u };

   nand_test_root_create(&root);
   WII_CHECK(wii_nand_init(&nand, root.path));
   WII_CHECK(wii_nand_create_dir(&nand, "/d", &s_attr) == WII_FS_OK);
   WII_CHECK(wii_nand_get_attr(&nand, "/d", &attr) == WII_FS_OK);
   WII_CHECK_U32(attr.owner_id, 0x1000u);
   WII_CHECK_U32(attr.group_id, 1u);
   WII_CHECK_U32(attr.owner_perm, 3u);
   WII_CHECK_U32(attr.group_perm, 1u);
   WII_CHECK_U32(attr.other_perm, 0u);

   /* Entries the model did not create report the defaults. */
   WII_CHECK(wii_nand_get_attr(&nand, "/", &attr) == WII_FS_OK);
   WII_CHECK_U32(attr.owner_perm, WII_NAND_DEFAULT_PERM);
   WII_CHECK(wii_nand_get_attr(&nand, "/missing", &attr) == WII_FS_ENOENT);

   WII_CHECK(wii_nand_set_attr(&nand, "/d", &changed) == WII_FS_OK);
   WII_CHECK(wii_nand_set_attr(&nand, "/missing", &changed) == WII_FS_ENOENT);
   WII_CHECK(wii_nand_get_attr(&nand, "/d", &attr) == WII_FS_OK);
   WII_CHECK_U32(attr.owner_id, 0x2000u);
   WII_CHECK_U32(attr.attributes, 0x20u);

   WII_CHECK(wii_nand_rename(&nand, "/d", "/e") == WII_FS_OK);
   WII_CHECK(wii_nand_get_attr(&nand, "/e", &attr) == WII_FS_OK);
   WII_CHECK_U32(attr.owner_id, 0x2000u);
   WII_CHECK(wii_nand_delete(&nand, "/e") == WII_FS_OK);
   WII_CHECK(wii_nand_create_dir(&nand, "/e", NULL) == WII_FS_OK);
   WII_CHECK(wii_nand_get_attr(&nand, "/e", &attr) == WII_FS_OK);
   WII_CHECK_U32(attr.owner_id, 0u);
   nand_test_root_destroy(&root);
}

WII_TEST(nand_read_dir_lists_sorted_names)
{
   nand_test_root root;
   wii_nand nand;
   char names[64];
   uint32_t count = 0;
   char host[NAND_TEST_PATH_MAX];

   nand_test_root_create(&root);
   WII_CHECK(wii_nand_init(&nand, root.path));
   WII_CHECK(wii_nand_create_dir(&nand, "/d", NULL) == WII_FS_OK);
   WII_CHECK(wii_nand_create_file(&nand, "/d/bb", NULL) == WII_FS_OK);
   WII_CHECK(wii_nand_create_file(&nand, "/d/a", NULL) == WII_FS_OK);
   WII_CHECK(wii_nand_create_dir(&nand, "/d/ccc", NULL) == WII_FS_OK);
   /* A host file IOS could not name is invisible to the guest. */
   snprintf(host, sizeof(host), "%s/d/longer_than_12", root.path);
   WII_CHECK(nand_test_write_host(host, "x", 1));

   WII_CHECK(wii_nand_read_dir(&nand, "/d", NULL, 0, 0, &count) == WII_FS_OK);
   WII_CHECK_U32(count, 3u);

   memset(names, 0x55, sizeof(names));
   WII_CHECK(wii_nand_read_dir(&nand, "/d", names, sizeof(names), 3, &count) == WII_FS_OK);
   WII_CHECK_U32(count, 3u);
   WII_CHECK(memcmp(names, "a\0bb\0ccc\0", 9) == 0);
   WII_CHECK((unsigned char) names[9] == 0x55u);

   WII_CHECK(wii_nand_read_dir(&nand, "/d", names, sizeof(names), 2, &count) == WII_FS_OK);
   WII_CHECK_U32(count, 2u);
   /* A buffer too small for the next name stops the listing. */
   WII_CHECK(wii_nand_read_dir(&nand, "/d", names, 4, 3, &count) == WII_FS_OK);
   WII_CHECK_U32(count, 1u);

   WII_CHECK(wii_nand_read_dir(&nand, "/", NULL, 0, 0, &count) == WII_FS_OK);
   WII_CHECK_U32(count, 1u);
   WII_CHECK(wii_nand_read_dir(&nand, "/d/a", NULL, 0, 0, &count) == WII_FS_EINVAL);
   WII_CHECK(wii_nand_read_dir(&nand, "/none", NULL, 0, 0, &count) == WII_FS_ENOENT);
   nand_test_root_destroy(&root);
}

WII_TEST(nand_delete_is_recursive)
{
   nand_test_root root;
   wii_nand nand;
   wii_nand_attr attr;

   nand_test_root_create(&root);
   WII_CHECK(wii_nand_init(&nand, root.path));
   WII_CHECK(wii_nand_create_dir(&nand, "/d", NULL) == WII_FS_OK);
   WII_CHECK(wii_nand_create_dir(&nand, "/d/e", NULL) == WII_FS_OK);
   WII_CHECK(wii_nand_create_file(&nand, "/d/e/f", NULL) == WII_FS_OK);
   WII_CHECK(wii_nand_create_file(&nand, "/d/g", NULL) == WII_FS_OK);
   WII_CHECK(wii_nand_delete(&nand, "/d") == WII_FS_OK);
   WII_CHECK(wii_nand_get_attr(&nand, "/d", &attr) == WII_FS_ENOENT);
   WII_CHECK(wii_nand_delete(&nand, "/d") == WII_FS_ENOENT);
   WII_CHECK(wii_nand_delete(&nand, "/") == WII_FS_EINVAL);
   nand_test_root_destroy(&root);
}

WII_TEST(nand_rename_rules)
{
   nand_test_root root;
   wii_nand nand;
   wii_nand_attr attr;
   int handle = -1;
   char data[8] = { 0 };

   nand_test_root_create(&root);
   WII_CHECK(wii_nand_init(&nand, root.path));
   WII_CHECK(wii_nand_create_dir(&nand, "/tmp", NULL) == WII_FS_OK);
   WII_CHECK(wii_nand_create_dir(&nand, "/save", NULL) == WII_FS_OK);
   WII_CHECK(wii_nand_create_file(&nand, "/tmp/data", NULL) == WII_FS_OK);
   WII_CHECK(wii_nand_create_file(&nand, "/save/data", NULL) == WII_FS_OK);
   WII_CHECK(wii_nand_open(&nand, "/tmp/data", WII_NAND_MODE_WRITE, &handle) == WII_FS_OK);
   WII_CHECK(wii_nand_write(&nand, handle, "new", 3) == 3);
   WII_CHECK(wii_nand_close(&nand, handle) == WII_FS_OK);

   /* The save pattern: write in /tmp, then move over the old file. */
   WII_CHECK(wii_nand_rename(&nand, "/tmp/data", "/save/data") == WII_FS_OK);
   WII_CHECK(wii_nand_get_attr(&nand, "/tmp/data", &attr) == WII_FS_ENOENT);
   WII_CHECK(wii_nand_open(&nand, "/save/data", WII_NAND_MODE_READ, &handle) == WII_FS_OK);
   WII_CHECK(wii_nand_read(&nand, handle, data, sizeof(data)) == 3);
   WII_CHECK(memcmp(data, "new", 3) == 0);
   WII_CHECK(wii_nand_close(&nand, handle) == WII_FS_OK);

   WII_CHECK(wii_nand_rename(&nand, "/missing", "/x") == WII_FS_ENOENT);
   WII_CHECK(wii_nand_rename(&nand, "/save/data", "/none/data") == WII_FS_ENOENT);
   WII_CHECK(wii_nand_rename(&nand, "/save", "/save/sub") == WII_FS_EINVAL);
   WII_CHECK(wii_nand_rename(&nand, "/save/data", "/tmp") == WII_FS_EINVAL);
   WII_CHECK(wii_nand_rename(&nand, "/save", "/save") == WII_FS_OK);
   WII_CHECK(wii_nand_rename(&nand, "/save", "/moved") == WII_FS_OK);
   WII_CHECK(wii_nand_get_attr(&nand, "/moved/data", &attr) == WII_FS_OK);
   nand_test_root_destroy(&root);
}

WII_TEST(nand_usage_and_stats_count_clusters_and_inodes)
{
   nand_test_root root;
   wii_nand nand;
   wii_nand_stats stats;
   uint32_t clusters = 0;
   uint32_t inodes = 0;
   static uint8_t data[WII_NAND_CLUSTER_SIZE + 1u];
   int handle = -1;

   nand_test_root_create(&root);
   WII_CHECK(wii_nand_init(&nand, root.path));
   WII_CHECK(wii_nand_create_dir(&nand, "/d", NULL) == WII_FS_OK);
   WII_CHECK(wii_nand_create_file(&nand, "/d/big", NULL) == WII_FS_OK);
   WII_CHECK(wii_nand_create_file(&nand, "/d/empty", NULL) == WII_FS_OK);
   WII_CHECK(wii_nand_open(&nand, "/d/big", WII_NAND_MODE_WRITE, &handle) == WII_FS_OK);
   WII_CHECK(wii_nand_write(&nand, handle, data, sizeof(data)) == (int32_t) sizeof(data));
   WII_CHECK(wii_nand_close(&nand, handle) == WII_FS_OK);

   WII_CHECK(wii_nand_get_usage(&nand, "/d", &clusters, &inodes) == WII_FS_OK);
   WII_CHECK_U32(clusters, 2u);
   WII_CHECK_U32(inodes, 3u);
   WII_CHECK(wii_nand_get_usage(&nand, "/d/big", &clusters, &inodes) == WII_FS_EINVAL);
   WII_CHECK(wii_nand_get_usage(&nand, "/none", &clusters, &inodes) == WII_FS_ENOENT);

   WII_CHECK(wii_nand_get_stats(&nand, &stats) == WII_FS_OK);
   WII_CHECK_U32(stats.cluster_size, 0x4000u);
   WII_CHECK_U32(stats.used_clusters, 2u);
   WII_CHECK_U32(stats.used_inodes, 4u);
   WII_CHECK_U32(stats.free_clusters + stats.used_clusters, 0x8000u);
   nand_test_root_destroy(&root);
}

/* ---- Files -------------------------------------------------------------- */

WII_TEST(nand_file_read_write_seek)
{
   nand_test_root root;
   wii_nand nand;
   int handle = -1;
   char data[16];
   uint32_t size = 0;
   uint32_t position = 0;

   nand_test_root_create(&root);
   WII_CHECK(wii_nand_init(&nand, root.path));
   WII_CHECK(wii_nand_open(&nand, "/f", WII_NAND_MODE_READ, &handle) == WII_FS_ENOENT);
   WII_CHECK(wii_nand_create_dir(&nand, "/d", NULL) == WII_FS_OK);
   WII_CHECK(wii_nand_open(&nand, "/d", WII_NAND_MODE_READ, &handle) == WII_FS_EINVAL);
   WII_CHECK(wii_nand_create_file(&nand, "/f", NULL) == WII_FS_OK);
   WII_CHECK(wii_nand_open(&nand, "/f", 4u, &handle) == WII_FS_EINVAL);

   WII_CHECK(wii_nand_open(&nand, "/f", WII_NAND_MODE_READ | WII_NAND_MODE_WRITE,
                           &handle) == WII_FS_OK);
   WII_CHECK(wii_nand_write(&nand, handle, "0123456789", 10) == 10);
   WII_CHECK(wii_nand_file_stats(&nand, handle, &size, &position) == WII_FS_OK);
   WII_CHECK_U32(size, 10u);
   WII_CHECK_U32(position, 10u);
   WII_CHECK(wii_nand_read(&nand, handle, data, sizeof(data)) == 0);

   WII_CHECK(wii_nand_seek(&nand, handle, 2, 0) == 2);
   WII_CHECK(wii_nand_read(&nand, handle, data, 3) == 3);
   WII_CHECK(memcmp(data, "234", 3) == 0);
   WII_CHECK(wii_nand_seek(&nand, handle, 1, 1) == 6);
   WII_CHECK(wii_nand_read(&nand, handle, data, sizeof(data)) == 4);
   WII_CHECK(memcmp(data, "6789", 4) == 0);
   WII_CHECK(wii_nand_seek(&nand, handle, -3, 2) == 7);
   WII_CHECK(wii_nand_seek(&nand, handle, 0, 2) == 10);
   /* IOS refuses to seek outside the file, and unknown origins. */
   WII_CHECK(wii_nand_seek(&nand, handle, 1, 2) == WII_FS_EINVAL);
   WII_CHECK(wii_nand_seek(&nand, handle, -1, 0) == WII_FS_EINVAL);
   WII_CHECK(wii_nand_seek(&nand, handle, 0, 3) == WII_FS_EINVAL);
   WII_CHECK(wii_nand_seek(&nand, handle, 0, 1) == 10);

   /* Writing in the middle overwrites; writing past the end extends. */
   WII_CHECK(wii_nand_seek(&nand, handle, 8, 0) == 8);
   WII_CHECK(wii_nand_write(&nand, handle, "ABCD", 4) == 4);
   WII_CHECK(wii_nand_file_stats(&nand, handle, &size, &position) == WII_FS_OK);
   WII_CHECK_U32(size, 12u);
   WII_CHECK_U32(position, 12u);
   WII_CHECK(wii_nand_close(&nand, handle) == WII_FS_OK);
   WII_CHECK(wii_nand_close(&nand, handle) == WII_FS_EINVAL);
   WII_CHECK(wii_nand_read(&nand, handle, data, 1) == WII_FS_EINVAL);
   nand_test_root_destroy(&root);
}

WII_TEST(nand_file_modes_are_enforced)
{
   nand_test_root root;
   wii_nand nand;
   int reader = -1;
   int writer = -1;
   char data[8] = { 0 };

   nand_test_root_create(&root);
   WII_CHECK(wii_nand_init(&nand, root.path));
   WII_CHECK(wii_nand_create_file(&nand, "/f", NULL) == WII_FS_OK);
   WII_CHECK(wii_nand_open(&nand, "/f", WII_NAND_MODE_WRITE, &writer) == WII_FS_OK);
   WII_CHECK(wii_nand_open(&nand, "/f", WII_NAND_MODE_READ, &reader) == WII_FS_OK);
   WII_CHECK(wii_nand_write(&nand, writer, "abcdef", 6) == 6);
   WII_CHECK(wii_nand_read(&nand, writer, data, 1) == WII_FS_EACCESS);
   WII_CHECK(wii_nand_write(&nand, reader, "x", 1) == WII_FS_EACCESS);
   /* The reader sees the writer's data at once. */
   WII_CHECK(wii_nand_read(&nand, reader, data, sizeof(data)) == 6);
   WII_CHECK(wii_nand_close(&nand, writer) == WII_FS_OK);

   /* Opening for write does not truncate. */
   WII_CHECK(wii_nand_open(&nand, "/f", WII_NAND_MODE_WRITE, &writer) == WII_FS_OK);
   WII_CHECK(wii_nand_write(&nand, writer, "XY", 2) == 2);
   WII_CHECK(wii_nand_seek(&nand, reader, 0, 0) == 0);
   WII_CHECK(wii_nand_read(&nand, reader, data, sizeof(data)) == 6);
   WII_CHECK(memcmp(data, "XYcdef", 6) == 0);
   wii_nand_close_all(&nand);
   WII_CHECK(wii_nand_close(&nand, reader) == WII_FS_EINVAL);
   nand_test_root_destroy(&root);
}

WII_TEST(nand_open_files_are_limited)
{
   nand_test_root root;
   wii_nand nand;
   int handle = -1;

   nand_test_root_create(&root);
   WII_CHECK(wii_nand_init(&nand, root.path));
   WII_CHECK(wii_nand_create_file(&nand, "/f", NULL) == WII_FS_OK);
   for (unsigned i = 0; i < WII_NAND_MAX_FILES; i++) {
      WII_CHECK(wii_nand_open(&nand, "/f", WII_NAND_MODE_READ, &handle) == WII_FS_OK);
   }
   WII_CHECK(wii_nand_open(&nand, "/f", WII_NAND_MODE_READ, &handle) == WII_FS_EFDEXHAUSTED);
   WII_CHECK(wii_nand_close(&nand, 3) == WII_FS_OK);
   WII_CHECK(wii_nand_open(&nand, "/f", WII_NAND_MODE_READ, &handle) == WII_FS_OK);
   WII_CHECK(handle == 3);
   wii_nand_close_all(&nand);
   nand_test_root_destroy(&root);
}

WII_TEST(nand_wipe_empties_the_root)
{
   nand_test_root root;
   wii_nand nand;
   uint32_t count = 99;

   nand_test_root_create(&root);
   WII_CHECK(wii_nand_init(&nand, root.path));
   WII_CHECK(wii_nand_install_defaults(&nand, NULL) == WII_FS_OK);
   WII_CHECK(wii_nand_wipe(&nand) == WII_FS_OK);
   WII_CHECK(wii_nand_read_dir(&nand, "/", NULL, 0, 0, &count) == WII_FS_OK);
   WII_CHECK_U32(count, 0u);
   nand_test_root_destroy(&root);
}

/* ---- SYSCONF and setting.txt -------------------------------------------- */

/* libogc's __CONF_Find and CONF_GetLength, restated: the test checks the
 * image the way the guest reads it, not with the generator's own parser. */
static const uint8_t *
libogc_find(const uint8_t *buffer, const char *name, size_t *length, unsigned *type)
{
   const size_t name_length = strlen(name);
   const unsigned count = (unsigned) ((buffer[4] << 8) | buffer[5]);
   for (unsigned i = 0; i < count; i++) {
      const unsigned offset = (unsigned) ((buffer[6 + 2 * i] << 8) | buffer[7 + 2 * i]);
      const uint8_t *entry = buffer + offset;
      if (name_length != (size_t) (entry[0] & 0x0Fu) + 1u ||
          memcmp(name, entry + 1, name_length) != 0) {
         continue;
      }
      const uint8_t *payload = entry + 1 + name_length;
      *type = entry[0] >> 5;
      switch (*type) {
      case 1:
         *length = (size_t) ((payload[0] << 8) | payload[1]) + 1u;
         return payload + 2;
      case 2:
         *length = (size_t) payload[0] + 1u;
         return payload + 1;
      case 3:
      case 7:
         *length = 1;
         return payload;
      case 4:
         *length = 2;
         return payload;
      case 5:
         *length = 4;
         return payload;
      default:
         return NULL;
      }
   }
   return NULL;
}

WII_TEST(sysconf_default_image_matches_libogc_reader)
{
   static uint8_t image[WII_SYSCONF_SIZE];
   size_t length = 0;
   unsigned type = 0;
   const uint8_t *data;

   WII_CHECK(!wii_sysconf_build(NULL, image, WII_SYSCONF_SIZE - 1u));
   WII_CHECK(wii_sysconf_build(NULL, image, sizeof(image)));
   WII_CHECK(memcmp(image, "SCv0", 4) == 0);
   WII_CHECK(memcmp(image + WII_SYSCONF_SIZE - 4u, "SCed", 4) == 0);
   WII_CHECK_U32((uint32_t) ((image[4] << 8) | image[5]), 23u);

   data = libogc_find(image, "BT.DINF", &length, &type);
   WII_CHECK(data != NULL && type == 1 && length == 0x461u && data[0] == 0);
   data = libogc_find(image, "BT.CDIF", &length, &type);
   WII_CHECK(data != NULL && type == 1 && length == 0x205u && data[0] == 0);
   data = libogc_find(image, "IPL.LNG", &length, &type);
   WII_CHECK(data != NULL && type == 3 && length == 1 && data[0] == 1);
   data = libogc_find(image, "IPL.AR", &length, &type);
   WII_CHECK(data != NULL && type == 3 && data[0] == 0);
   data = libogc_find(image, "IPL.E60", &length, &type);
   WII_CHECK(data != NULL && type == 3 && data[0] == 0);
   data = libogc_find(image, "IPL.PGS", &length, &type);
   WII_CHECK(data != NULL && type == 3 && data[0] == 0);
   data = libogc_find(image, "IPL.SADR", &length, &type);
   WII_CHECK(data != NULL && type == 1 && length == 0x1007u && data[0] == 0x31u);
   data = libogc_find(image, "IPL.IDL", &length, &type);
   WII_CHECK(data != NULL && type == 2 && length == 2);
   data = libogc_find(image, "IPL.NIK", &length, &type);
   WII_CHECK(data != NULL && type == 2 && length == 0x16u && data[1] == 'W');
   data = libogc_find(image, "IPL.PC", &length, &type);
   WII_CHECK(data != NULL && type == 2 && length == 0x4Au);
   data = libogc_find(image, "BT.SENS", &length, &type);
   WII_CHECK(data != NULL && type == 5 && length == 4 && data[3] == 3);
   data = libogc_find(image, "IPL.CB", &length, &type);
   WII_CHECK(data != NULL && type == 5);
   data = libogc_find(image, "BT.BAR", &length, &type);
   WII_CHECK(data != NULL && type == 3 && data[0] == 1);
   data = libogc_find(image, "IPL.EULA", &length, &type);
   WII_CHECK(data != NULL && type == 7 && data[0] == 1);
   WII_CHECK(libogc_find(image, "IPL.XYZ", &length, &type) == NULL);

   /* The end-of-items offset follows the table, and the rest is zero. */
   const unsigned count = (unsigned) ((image[4] << 8) | image[5]);
   const unsigned end = (unsigned) ((image[6 + 2 * count] << 8) | image[7 + 2 * count]);
   WII_CHECK(end > 6u + 2u * count && end < WII_SYSCONF_SIZE - 4u);
   bool zero = true;
   for (unsigned i = end; i < WII_SYSCONF_SIZE - 4u; i++) {
      zero = zero && image[i] == 0;
   }
   WII_CHECK(zero);
}

WII_TEST(sysconf_find_and_options)
{
   static uint8_t image[WII_SYSCONF_SIZE];
   wii_sysconf_options options;
   wii_sysconf_type type;
   const uint8_t *data = NULL;
   size_t length = 0;
   const uint8_t bdaddr[6] = { 0x00, 0x17, 0xAB, 0x12, 0x34, 0x56 };

   wii_sysconf_default_options(&options);
   options.language = 3;
   options.widescreen = 1;
   options.has_remote = true;
   memcpy(options.remote_bdaddr, bdaddr, sizeof(bdaddr));
   WII_CHECK(wii_sysconf_build(&options, image, sizeof(image)));

   WII_CHECK(wii_sysconf_find(image, sizeof(image), "IPL.LNG", &type, &data, &length));
   WII_CHECK(type == WII_SYSCONF_BYTE && length == 1 && data[0] == 3);
   WII_CHECK(wii_sysconf_find(image, sizeof(image), "IPL.AR", NULL, &data, NULL));
   WII_CHECK(data[0] == 1);
   WII_CHECK(wii_sysconf_find(image, sizeof(image), "BT.DINF", &type, &data, &length));
   WII_CHECK(type == WII_SYSCONF_BIGARRAY && length == WII_SYSCONF_BT_DINF_SIZE);
   WII_CHECK(data[0] == 1);
   WII_CHECK(memcmp(data + 1, bdaddr, 6) == 0);
   WII_CHECK(memcmp(data + 7, "Nintendo RVL-CNT-01", 19) == 0);
   WII_CHECK(!wii_sysconf_find(image, sizeof(image), "IPL", NULL, NULL, NULL));

   image[0] = 'X';
   WII_CHECK(!wii_sysconf_find(image, sizeof(image), "IPL.LNG", NULL, NULL, NULL));
}

WII_TEST(sysconf_add_bool_keeps_the_other_items)
{
   static uint8_t before[WII_SYSCONF_SIZE], after[WII_SYSCONF_SIZE];
   static const char *const names[] = { "BT.DINF", "IPL.LNG", "IPL.NIK", "MPLS.MOVIE" };
   wii_sysconf_type type;
   const uint8_t *data;
   size_t length;

   WII_CHECK(wii_sysconf_build(NULL, before, sizeof(before)));
   memcpy(after, before, sizeof(after));
   WII_CHECK(!wii_sysconf_add_bool(after, sizeof(after), "MPLS.MOVIE", false)); /* has it */
   WII_CHECK(wii_sysconf_add_bool(after, sizeof(after), "TEST.NEW", true));
   WII_CHECK(wii_sysconf_find(after, sizeof(after), "TEST.NEW", &type, &data, &length));
   WII_CHECK(type == WII_SYSCONF_BOOL && length == 1 && data[0] == 1);
   for (unsigned i = 0; i < 4; i++) {
      const uint8_t *old = NULL;
      size_t old_length = 0;
      WII_CHECK(wii_sysconf_find(before, sizeof(before), names[i], NULL, &old, &old_length));
      WII_CHECK(wii_sysconf_find(after, sizeof(after), names[i], &type, &data, &length));
      WII_CHECK(length == old_length && memcmp(data, old, length) == 0);
   }
   WII_CHECK(type == WII_SYSCONF_BOOL && data[0] == 1); /* the video was seen */
   WII_CHECK(memcmp(after + WII_SYSCONF_SIZE - 4, "SCed", 4) == 0);
   /* The table ends with where the items do. */
   const unsigned count = (unsigned) after[4] << 8 | after[5];
   const unsigned end = (unsigned) after[6 + 2 * count] << 8 | after[7 + 2 * count];
   WII_CHECK(after[end - 1u] == 1 && after[end - 2u] == 'W' && after[end] == 0);
}

WII_TEST(setting_txt_decrypts_to_usa_ntsc)
{
   uint8_t image[WII_SETTING_TXT_SIZE + 1u];

   WII_CHECK(!wii_setting_txt_build(image, WII_SETTING_TXT_SIZE - 1u));
   WII_CHECK(wii_setting_txt_build(image, WII_SETTING_TXT_SIZE));
   /* Encrypted: the first byte is 'A' ^ 0xFA (the key's low byte). */
   WII_CHECK_U32(image[0], (uint32_t) ('A' ^ 0xFA));
   wii_setting_txt_crypt(image, WII_SETTING_TXT_SIZE);
   image[WII_SETTING_TXT_SIZE] = 0;
   WII_CHECK(strncmp((const char *) image, "AREA=USA\r\n", 10) == 0);
   WII_CHECK(strstr((const char *) image, "\r\nVIDEO=NTSC\r\n") != NULL);
   WII_CHECK(strstr((const char *) image, "\r\nGAME=US\r\n") != NULL);
   WII_CHECK(image[WII_SETTING_TXT_SIZE - 1u] == 0);
}

WII_TEST(nand_install_defaults_keeps_existing_files)
{
   nand_test_root root;
   wii_nand nand;
   uint32_t size = 0;
   char host[NAND_TEST_PATH_MAX];
   struct stat info;

   nand_test_root_create(&root);
   WII_CHECK(wii_nand_init(&nand, root.path));
   WII_CHECK(wii_nand_install_defaults(&nand, NULL) == WII_FS_OK);
   snprintf(host, sizeof(host), "%s%s", root.path, WII_SYSCONF_PATH);
   WII_CHECK(nand_test_host_size(host, &size) && size == WII_SYSCONF_SIZE);
   snprintf(host, sizeof(host), "%s%s", root.path, WII_SETTING_TXT_PATH);
   WII_CHECK(nand_test_host_size(host, &size) && size == WII_SETTING_TXT_SIZE);
   snprintf(host, sizeof(host), "%s/tmp", root.path);
   WII_CHECK(stat(host, &info) == 0 && S_ISDIR(info.st_mode));

   /* A SYSCONF already in the root (a real console's, say) is kept. */
   snprintf(host, sizeof(host), "%s%s", root.path, WII_SYSCONF_PATH);
   WII_CHECK(nand_test_write_host(host, "mine", 4));
   WII_CHECK(wii_nand_install_defaults(&nand, NULL) == WII_FS_OK);
   WII_CHECK(nand_test_host_size(host, &size) && size == 4);
   nand_test_root_destroy(&root);
}

/* Read or write a NAND root's whole SYSCONF. */
static bool
sysconf_file(const nand_test_root *root, uint8_t *image, bool write)
{
   char host[NAND_TEST_PATH_MAX];
   snprintf(host, sizeof(host), "%s%s", root->path, WII_SYSCONF_PATH);
   FILE *file = fopen(host, write ? "wb" : "rb");
   if (!file) {
      return false;
   }
   const size_t done = write ? fwrite(image, 1, WII_SYSCONF_SIZE, file)
                             : fread(image, 1, WII_SYSCONF_SIZE, file);
   return fclose(file) == 0 && done == WII_SYSCONF_SIZE;
}

/* The guest's video is NTSC, and the SDK's VI library stops a program that
 * changes from NTSC to EuRGB60, which some do whenever the setting is on.
 * Earlier versions wrote it as on. */
WII_TEST(nand_install_defaults_turns_eurgb60_off)
{
   nand_test_root root;
   wii_nand nand;
   static uint8_t before[WII_SYSCONF_SIZE];
   static uint8_t after[WII_SYSCONF_SIZE];
   wii_sysconf_options options;
   const uint8_t *data = NULL;

   wii_sysconf_default_options(&options);
   options.eurgb60 = 1;
   options.language = 3;
   WII_CHECK(wii_sysconf_build(&options, before, sizeof(before)));

   nand_test_root_create(&root);
   WII_CHECK(wii_nand_init(&nand, root.path));
   WII_CHECK(wii_nand_install_defaults(&nand, NULL) == WII_FS_OK);
   WII_CHECK(sysconf_file(&root, before, true));
   WII_CHECK(wii_nand_install_defaults(&nand, NULL) == WII_FS_OK);
   WII_CHECK(sysconf_file(&root, after, false));
   nand_test_root_destroy(&root);

   WII_CHECK(wii_sysconf_find(after, sizeof(after), "IPL.E60", NULL, &data, NULL));
   WII_CHECK_U32(data[0], 0u);
   /* Nothing else changed. */
   after[data - after] = 1;
   WII_CHECK(memcmp(before, after, sizeof(after)) == 0);
}

/* BT.DINF: a count, 10 registered (address, name) records, then the
 * remotes active in player slots 1-4. Addresses are stored most significant
 * byte first; the Bluetooth code keeps them in wire order. A paired remote
 * appears in both lists; registering it again changes nothing. */
WII_TEST(sysconf_registers_a_remote_once)
{
   static uint8_t image[WII_SYSCONF_SIZE];
   const uint8_t *data = NULL;
   const uint8_t wire[6] = { 0x56, 0x34, 0x12, 0xAB, 0x17, 0x00 };
   const uint8_t stored[6] = { 0x00, 0x17, 0xAB, 0x12, 0x34, 0x56 };

   WII_CHECK(wii_sysconf_build(NULL, image, sizeof(image)));
   WII_CHECK(wii_sysconf_register_remote(image, sizeof(image), 1, wire));
   WII_CHECK(wii_sysconf_find(image, sizeof(image), "BT.DINF", NULL, &data, NULL));
   WII_CHECK_U32(data[0], 1u);
   WII_CHECK(memcmp(data + 1, stored, 6) == 0);
   WII_CHECK(memcmp(data + 7, "Nintendo RVL-CNT-01", 19) == 0);
   const uint8_t *active = data + 1 + 10 * 70 + 1 * 70;
   WII_CHECK(memcmp(active, stored, 6) == 0);
   WII_CHECK(memcmp(active + 6, "Nintendo RVL-CNT-01", 19) == 0);

   WII_CHECK(!wii_sysconf_register_remote(image, sizeof(image), 1, wire));
   WII_CHECK_U32(data[0], 1u);
   WII_CHECK(!wii_sysconf_register_remote(image, sizeof(image), 4, wire));
}

WII_TEST(nand_registers_the_virtual_remote_in_sysconf)
{
   nand_test_root root;
   wii_nand nand;
   static uint8_t image[WII_SYSCONF_SIZE];
   const uint8_t *data = NULL;
   const uint8_t wire[6] = { 0x27, 0x5A, 0x00, 0x00, 0x1F, 0x32 };

   nand_test_root_create(&root);
   WII_CHECK(wii_nand_init(&nand, root.path));
   WII_CHECK_U32((uint32_t) wii_nand_install_defaults(&nand, NULL), WII_FS_OK);
   WII_CHECK_U32((uint32_t) wii_nand_register_remote(&nand, 0, wire), WII_FS_OK);

   char path[NAND_TEST_PATH_MAX];
   snprintf(path, sizeof(path), "%s/shared2/sys/SYSCONF", root.path);
   FILE *file = fopen(path, "rb");
   WII_CHECK(file != NULL);
   if (file) {
      WII_CHECK(fread(image, 1, sizeof(image), file) == sizeof(image));
      fclose(file);
   }
   WII_CHECK(wii_sysconf_find(image, sizeof(image), "BT.DINF", NULL, &data, NULL));
   WII_CHECK_U32(data[0], 1u);
   WII_CHECK_U32(data[1], 0x32u);
   WII_CHECK_U32(data[6], 0x27u);
   nand_test_root_destroy(&root);
}
