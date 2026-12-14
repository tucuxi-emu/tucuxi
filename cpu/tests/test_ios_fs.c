/* SPDX-License-Identifier: GPL-2.0-or-later */
/* /dev/fs and NAND file descriptors through the IPC mailbox.
 *
 * Request layouts and ioctl numbers are written from libogc's ipc.c/isfs.c
 * (the guest side), not from ios.c, so a decoder mistake cannot hide behind
 * a matching test. */
#define _POSIX_C_SOURCE 200809L
/* macOS 27's SDK declares mkdtemp only at __DARWIN_C_FULL, which a strict
 * _POSIX_C_SOURCE hides; _DARWIN_C_SOURCE restores it. Ignored elsewhere. */
#define _DARWIN_C_SOURCE

#include "test.h"

#include <stdlib.h>
#include <string.h>

#include "nand_test_root.h"
#include "wii/ios.h"
#include "wii/nand.h"
#include "wii/sysconf.h"

/* IPC commands (libogc ipc.c). */
#define CMD_OPEN   1u
#define CMD_CLOSE  2u
#define CMD_READ   3u
#define CMD_WRITE  4u
#define CMD_SEEK   5u
#define CMD_IOCTL  6u
#define CMD_IOCTLV 7u

/* ISFS ioctls (libogc isfs.c). */
#define ISFS_FORMAT        1u
#define ISFS_GETSTATS      2u
#define ISFS_CREATEDIR     3u
#define ISFS_READDIR       4u
#define ISFS_SETATTR       5u
#define ISFS_GETATTR       6u
#define ISFS_DELETE        7u
#define ISFS_RENAME        8u
#define ISFS_CREATEFILE    9u
#define ISFS_GETFILESTATS 11u
#define ISFS_GETUSAGE     12u

/* Guest addresses (MEM2) and their physical form, as libogc passes them. */
#define REQUEST  0x90001000u
#define VECTORS  0x90002000u
#define BUFFER_A 0x90003000u
#define BUFFER_B 0x90004000u
#define BUFFER_C 0x90005000u
#define BUFFER_D 0x90006000u
#define PHYS(guest) ((guest) - 0x80000000u)

typedef struct fs_fixture
{
   uint8_t *mem1;
   uint8_t *mem2;
   wii_memory memory;
   wii_ios ios;
   wii_nand nand;
   nand_test_root root;
} fs_fixture;

static void
fixture_init(fs_fixture *f, bool with_nand)
{
   f->mem1 = calloc(1, 0x100000);
   f->mem2 = calloc(1, 0x100000);
   WII_CHECK(f->mem1 != NULL && f->mem2 != NULL);
   WII_CHECK(wii_memory_init(&f->memory, f->mem1, 0x100000, f->mem2, 0x100000));
   WII_CHECK(wii_ios_init(&f->ios, &f->memory));
   memset(&f->nand, 0, sizeof(f->nand));
   nand_test_root_create(&f->root);
   if (with_nand) {
      WII_CHECK(wii_nand_init(&f->nand, f->root.path));
      wii_ios_attach_nand(&f->ios, &f->nand);
   }
}

static void
fixture_free(fs_fixture *f)
{
   wii_nand_close_all(&f->nand);
   nand_test_root_destroy(&f->root);
   free(f->mem1);
   free(f->mem2);
}

/* Send one request: command, fd and the five argument words. */
static int32_t
send_request(fs_fixture *f, uint32_t command, uint32_t fd, uint32_t a0, uint32_t a1,
             uint32_t a2, uint32_t a3, uint32_t a4)
{
   const uint32_t words[8] = { command, 0, fd, a0, a1, a2, a3, a4 };
   uint32_t result = 0;
   for (unsigned i = 0; i < 8; i++) {
      WII_CHECK(wii_mem_write(&f->memory, REQUEST + i * 4u, 4, words[i]));
   }
   WII_CHECK(wii_mem_write(&f->memory, WII_IPC_BASE + 0u, 4, PHYS(REQUEST)));
   WII_CHECK(wii_mem_write(&f->memory, WII_IPC_BASE + 4u, 4, 1u));
   WII_CHECK(wii_mem_read(&f->memory, REQUEST + 4u, 4, &result));
   return (int32_t) result;
}

static void
put_bytes(fs_fixture *f, uint32_t address, const void *data, size_t size)
{
   WII_CHECK(wii_mem_write_bytes(&f->memory, address, data, size));
}

static void
put_path(fs_fixture *f, uint32_t address, const char *path)
{
   uint8_t buffer[64] = { 0 };
   memcpy(buffer, path, strlen(path));
   put_bytes(f, address, buffer, sizeof(buffer));
}

static uint32_t
get_u32(fs_fixture *f, uint32_t address)
{
   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&f->memory, address, 4, &value));
   return value;
}

static int32_t
open_path(fs_fixture *f, const char *path, uint32_t mode)
{
   put_path(f, BUFFER_D, path);
   return send_request(f, CMD_OPEN, 0, PHYS(BUFFER_D), mode, 0, 0, 0);
}

static int32_t
ioctl(fs_fixture *f, uint32_t fd, uint32_t number, uint32_t in, uint32_t in_length,
      uint32_t out, uint32_t out_length)
{
   return send_request(f, CMD_IOCTL, fd, number, in ? PHYS(in) : 0, in_length,
                       out ? PHYS(out) : 0, out_length);
}

/* The 0x4C-byte attribute block libogc builds for CreateDir/CreateFile/SetAttr:
 * u32 owner, u16 group, path[64], owner/group/other permission, attributes. */
static void
put_attr_block(fs_fixture *f, uint32_t address, const char *path, uint32_t owner,
               uint16_t group, uint8_t owner_perm, uint8_t group_perm, uint8_t other_perm,
               uint8_t attributes)
{
   uint8_t block[0x4C] = { 0 };
   block[0] = (uint8_t) (owner >> 24);
   block[1] = (uint8_t) (owner >> 16);
   block[2] = (uint8_t) (owner >> 8);
   block[3] = (uint8_t) owner;
   block[4] = (uint8_t) (group >> 8);
   block[5] = (uint8_t) group;
   memcpy(block + 6, path, strlen(path));
   block[70] = owner_perm;
   block[71] = group_perm;
   block[72] = other_perm;
   block[73] = attributes;
   put_bytes(f, address, block, sizeof(block));
}

static int32_t
create(fs_fixture *f, uint32_t fd, uint32_t number, const char *path)
{
   put_attr_block(f, BUFFER_A, path, 0x1000u, 1u, 3u, 3u, 1u, 0u);
   return ioctl(f, fd, number, BUFFER_A, 0x4C, 0, 0);
}

static void
put_vector(fs_fixture *f, unsigned index, uint32_t guest, uint32_t length)
{
   WII_CHECK(wii_mem_write(&f->memory, VECTORS + index * 8u, 4, PHYS(guest)));
   WII_CHECK(wii_mem_write(&f->memory, VECTORS + index * 8u + 4u, 4, length));
}

static int32_t
ioctlv(fs_fixture *f, uint32_t fd, uint32_t number, uint32_t count_in, uint32_t count_io)
{
   return send_request(f, CMD_IOCTLV, fd, number, count_in, count_io, PHYS(VECTORS), 0);
}

WII_TEST(ios_fs_without_nand_keeps_previous_results)
{
   fs_fixture f;
   fixture_init(&f, false);
   const int32_t fd = open_path(&f, "/dev/fs", 0);
   WII_CHECK(fd > 0);
   WII_CHECK(open_path(&f, WII_SYSCONF_PATH, 1) == -6);
   WII_CHECK(ioctl(&f, (uint32_t) fd, ISFS_GETSTATS, 0, 0, BUFFER_B, 0x1C) == -4);
   fixture_free(&f);
}

WII_TEST(ios_fs_create_dir_and_get_attr)
{
   fs_fixture f;
   fixture_init(&f, true);
   const uint32_t fd = (uint32_t) open_path(&f, "/dev/fs", 0);
   WII_CHECK((int32_t) fd > 0);

   put_attr_block(&f, BUFFER_A, "/save", 0x00010001u, 0x3031u, 3u, 1u, 0u, 0u);
   WII_CHECK(ioctl(&f, fd, ISFS_CREATEDIR, BUFFER_A, 0x4C, 0, 0) == 0);
   WII_CHECK(ioctl(&f, fd, ISFS_CREATEDIR, BUFFER_A, 0x4C, 0, 0) == WII_FS_EEXIST);
   /* An attribute block shorter than IOS's 0x4A bytes is rejected. */
   WII_CHECK(ioctl(&f, fd, ISFS_CREATEDIR, BUFFER_A, 0x40, 0, 0) == WII_FS_EINVAL);

   put_path(&f, BUFFER_B, "/save");
   memset(f.mem2 + (BUFFER_C - 0x90000000u), 0xEE, 0x4C);
   WII_CHECK(ioctl(&f, fd, ISFS_GETATTR, BUFFER_B, 64, BUFFER_C, 0x4C) == 0);
   WII_CHECK_U32(get_u32(&f, BUFFER_C), 0x00010001u);
   const uint8_t *attr = f.mem2 + (BUFFER_C - 0x90000000u);
   WII_CHECK_U32((uint32_t) ((attr[4] << 8) | attr[5]), 0x3031u);
   WII_CHECK(memcmp(attr + 6, "/save", 6) == 0);
   WII_CHECK_U32(attr[70], 3u);
   WII_CHECK_U32(attr[71], 1u);
   WII_CHECK_U32(attr[72], 0u);
   WII_CHECK_U32(attr[73], 0u);

   put_attr_block(&f, BUFFER_A, "/save", 0x2u, 0x4u, 1u, 1u, 1u, 0x10u);
   WII_CHECK(ioctl(&f, fd, ISFS_SETATTR, BUFFER_A, 0x4C, 0, 0) == 0);
   WII_CHECK(ioctl(&f, fd, ISFS_GETATTR, BUFFER_B, 64, BUFFER_C, 0x4C) == 0);
   WII_CHECK_U32(get_u32(&f, BUFFER_C), 2u);
   WII_CHECK_U32(attr[73], 0x10u);

   put_path(&f, BUFFER_B, "/nothing");
   WII_CHECK(ioctl(&f, fd, ISFS_GETATTR, BUFFER_B, 64, BUFFER_C, 0x4C) == WII_FS_ENOENT);
   WII_CHECK(send_request(&f, CMD_CLOSE, fd, 0, 0, 0, 0, 0) == 0);
   fixture_free(&f);
}

WII_TEST(ios_fs_file_descriptor_roundtrip)
{
   fs_fixture f;
   fixture_init(&f, true);
   const uint32_t fs = (uint32_t) open_path(&f, "/dev/fs", 0);

   WII_CHECK(open_path(&f, "/data.bin", 3) == WII_FS_ENOENT);
   WII_CHECK(create(&f, fs, ISFS_CREATEFILE, "/data.bin") == 0);
   const int32_t fd = open_path(&f, "/data.bin", 3);
   WII_CHECK(fd > 0 && (uint32_t) fd != fs);

   put_bytes(&f, BUFFER_A, "hello, nand", 11);
   WII_CHECK(send_request(&f, CMD_WRITE, (uint32_t) fd, PHYS(BUFFER_A), 11, 0, 0, 0) == 11);
   WII_CHECK(send_request(&f, CMD_SEEK, (uint32_t) fd, 7, 0, 0, 0, 0) == 7);
   WII_CHECK(send_request(&f, CMD_READ, (uint32_t) fd, PHYS(BUFFER_B), 32, 0, 0, 0) == 4);
   WII_CHECK(memcmp(f.mem2 + (BUFFER_B - 0x90000000u), "nand", 4) == 0);
   /* Seeks past the end and from an unknown origin fail. */
   WII_CHECK(send_request(&f, CMD_SEEK, (uint32_t) fd, 12, 0, 0, 0, 0) == WII_FS_EINVAL);
   WII_CHECK(send_request(&f, CMD_SEEK, (uint32_t) fd, (uint32_t) -2, 2, 0, 0, 0) == 9);

   WII_CHECK(ioctl(&f, (uint32_t) fd, ISFS_GETFILESTATS, 0, 0, BUFFER_C, 8) == 0);
   WII_CHECK_U32(get_u32(&f, BUFFER_C), 11u);
   WII_CHECK_U32(get_u32(&f, BUFFER_C + 4u), 9u);
   /* Filesystem ioctls belong to /dev/fs, not to files. */
   WII_CHECK(ioctl(&f, (uint32_t) fd, ISFS_GETSTATS, 0, 0, BUFFER_C, 0x1C) == WII_FS_EINVAL);

   WII_CHECK(send_request(&f, CMD_CLOSE, (uint32_t) fd, 0, 0, 0, 0, 0) == 0);
   WII_CHECK(send_request(&f, CMD_READ, (uint32_t) fd, PHYS(BUFFER_B), 4, 0, 0, 0) == -4);
   /* Read and write are not file operations on /dev/fs itself. */
   WII_CHECK(send_request(&f, CMD_READ, fs, PHYS(BUFFER_B), 4, 0, 0, 0) == -4);
   fixture_free(&f);
}

WII_TEST(ios_fs_large_transfer_crosses_chunks)
{
   fs_fixture f;
   fixture_init(&f, true);
   const uint32_t fs = (uint32_t) open_path(&f, "/dev/fs", 0);
   uint8_t *source = f.mem2 + (BUFFER_A - 0x90000000u);
   const uint32_t size = 0x2345u;

   for (uint32_t i = 0; i < size; i++) {
      source[i] = (uint8_t) (i * 7u);
   }
   WII_CHECK(create(&f, fs, ISFS_CREATEFILE, "/big") == 0);
   const uint32_t fd = (uint32_t) open_path(&f, "/big", 3);
   WII_CHECK(send_request(&f, CMD_WRITE, fd, PHYS(BUFFER_A), size, 0, 0, 0) == (int32_t) size);
   WII_CHECK(send_request(&f, CMD_SEEK, fd, 0, 0, 0, 0, 0) == 0);
   WII_CHECK(send_request(&f, CMD_READ, fd, PHYS(0x90010000u), 0x4000u, 0, 0, 0) ==
             (int32_t) size);
   WII_CHECK(memcmp(f.mem2 + 0x10000u, source, size) == 0);
   /* A buffer outside guest memory is refused before any data moves. */
   WII_CHECK(send_request(&f, CMD_READ, fd, 0x0FFFFFF0u, 0x100u, 0, 0, 0) == WII_FS_EINVAL);
   fixture_free(&f);
}

WII_TEST(ios_fs_open_modes_and_paths)
{
   fs_fixture f;
   fixture_init(&f, true);
   const uint32_t fs = (uint32_t) open_path(&f, "/dev/fs", 0);

   WII_CHECK(create(&f, fs, ISFS_CREATEFILE, "/ro") == 0);
   const uint32_t fd = (uint32_t) open_path(&f, "/ro", 1);
   put_bytes(&f, BUFFER_A, "x", 1);
   WII_CHECK(send_request(&f, CMD_WRITE, fd, PHYS(BUFFER_A), 1, 0, 0, 0) == WII_FS_EACCESS);
   WII_CHECK(open_path(&f, "/ro", 7) == WII_FS_EINVAL);
   WII_CHECK(open_path(&f, "/../etc/passwd", 1) == WII_FS_EINVAL);
   WII_CHECK(open_path(&f, "/a/../ro", 1) == WII_FS_EINVAL);
   /* Unknown devices still answer -6; device paths never reach the NAND. */
   WII_CHECK(open_path(&f, "/dev/nothing", 0) == -6);
   WII_CHECK(open_path(&f, "/dev/es", 0) > 0);
   fixture_free(&f);
}

WII_TEST(ios_fs_descriptors_run_out)
{
   fs_fixture f;
   fixture_init(&f, true);
   const uint32_t fs = (uint32_t) open_path(&f, "/dev/fs", 0);
   int32_t last = 0;

   WII_CHECK(create(&f, fs, ISFS_CREATEFILE, "/f") == 0);
   for (unsigned i = 0; i < WII_NAND_MAX_FILES; i++) {
      last = open_path(&f, "/f", 1);
      WII_CHECK(last > 0);
   }
   WII_CHECK(open_path(&f, "/f", 1) == WII_FS_EFDEXHAUSTED);
   WII_CHECK(send_request(&f, CMD_CLOSE, (uint32_t) last, 0, 0, 0, 0, 0) == 0);
   WII_CHECK(open_path(&f, "/f", 1) > 0);
   fixture_free(&f);
}

WII_TEST(ios_fs_read_dir_ioctlv)
{
   fs_fixture f;
   fixture_init(&f, true);
   const uint32_t fs = (uint32_t) open_path(&f, "/dev/fs", 0);

   WII_CHECK(create(&f, fs, ISFS_CREATEDIR, "/d") == 0);
   WII_CHECK(create(&f, fs, ISFS_CREATEFILE, "/d/zeta") == 0);
   WII_CHECK(create(&f, fs, ISFS_CREATEFILE, "/d/alpha") == 0);

   /* Count only: 1 in (path), 1 out (count). */
   put_path(&f, BUFFER_A, "/d");
   put_vector(&f, 0, BUFFER_A, 64);
   put_vector(&f, 1, BUFFER_B, 4);
   WII_CHECK(ioctlv(&f, fs, ISFS_READDIR, 1, 1) == 0);
   WII_CHECK_U32(get_u32(&f, BUFFER_B), 2u);

   /* Names: 2 in (path, max count), 2 out (names, count), as libogc sends. */
   WII_CHECK(wii_mem_write(&f.memory, BUFFER_B, 4, 2u));
   put_vector(&f, 0, BUFFER_A, 64);
   put_vector(&f, 1, BUFFER_B, 4);
   put_vector(&f, 2, BUFFER_C, 2u * 13u);
   put_vector(&f, 3, BUFFER_B, 4);
   WII_CHECK(ioctlv(&f, fs, ISFS_READDIR, 2, 2) == 0);
   WII_CHECK_U32(get_u32(&f, BUFFER_B), 2u);
   WII_CHECK(memcmp(f.mem2 + (BUFFER_C - 0x90000000u), "alpha\0zeta\0", 11) == 0);

   put_path(&f, BUFFER_A, "/d/zeta");
   put_vector(&f, 0, BUFFER_A, 64);
   put_vector(&f, 1, BUFFER_B, 4);
   WII_CHECK(ioctlv(&f, fs, ISFS_READDIR, 1, 1) == WII_FS_EINVAL);
   put_path(&f, BUFFER_A, "/none");
   WII_CHECK(ioctlv(&f, fs, ISFS_READDIR, 1, 1) == WII_FS_ENOENT);
   /* A wrong vector count is invalid. */
   WII_CHECK(ioctlv(&f, fs, ISFS_READDIR, 1, 2) == WII_FS_EINVAL);
   fixture_free(&f);
}

WII_TEST(ios_fs_get_usage_and_stats)
{
   fs_fixture f;
   fixture_init(&f, true);
   const uint32_t fs = (uint32_t) open_path(&f, "/dev/fs", 0);

   WII_CHECK(create(&f, fs, ISFS_CREATEDIR, "/d") == 0);
   WII_CHECK(create(&f, fs, ISFS_CREATEFILE, "/d/f") == 0);
   const uint32_t fd = (uint32_t) open_path(&f, "/d/f", 2);
   WII_CHECK(send_request(&f, CMD_WRITE, fd, PHYS(BUFFER_C), 0x10u, 0, 0, 0) == 0x10);

   put_path(&f, BUFFER_A, "/d");
   put_vector(&f, 0, BUFFER_A, 64);
   put_vector(&f, 1, BUFFER_B, 4);
   put_vector(&f, 2, BUFFER_B + 4u, 4);
   WII_CHECK(ioctlv(&f, fs, ISFS_GETUSAGE, 1, 2) == 0);
   WII_CHECK_U32(get_u32(&f, BUFFER_B), 1u);
   WII_CHECK_U32(get_u32(&f, BUFFER_B + 4u), 2u);

   WII_CHECK(ioctl(&f, fs, ISFS_GETSTATS, 0, 0, BUFFER_C, 0x1C) == 0);
   WII_CHECK_U32(get_u32(&f, BUFFER_C), 0x4000u);
   WII_CHECK_U32(get_u32(&f, BUFFER_C + 8u), 1u);
   WII_CHECK_U32(get_u32(&f, BUFFER_C + 24u), 3u);
   WII_CHECK(ioctl(&f, fs, ISFS_GETSTATS, 0, 0, BUFFER_C, 0x18) == WII_FS_EINVAL);
   fixture_free(&f);
}

WII_TEST(ios_fs_delete_and_rename)
{
   fs_fixture f;
   fixture_init(&f, true);
   const uint32_t fs = (uint32_t) open_path(&f, "/dev/fs", 0);

   WII_CHECK(create(&f, fs, ISFS_CREATEDIR, "/tmp") == 0);
   WII_CHECK(create(&f, fs, ISFS_CREATEFILE, "/tmp/a") == 0);

   /* Rename takes old and new paths back to back, 64 bytes each. */
   put_path(&f, BUFFER_A, "/tmp/a");
   put_path(&f, BUFFER_A + 64u, "/a");
   WII_CHECK(ioctl(&f, fs, ISFS_RENAME, BUFFER_A, 128, 0, 0) == 0);
   WII_CHECK(open_path(&f, "/tmp/a", 1) == WII_FS_ENOENT);
   WII_CHECK(ioctl(&f, fs, ISFS_RENAME, BUFFER_A, 128, 0, 0) == WII_FS_ENOENT);
   WII_CHECK(ioctl(&f, fs, ISFS_RENAME, BUFFER_A, 64, 0, 0) == WII_FS_EINVAL);

   put_path(&f, BUFFER_B, "/tmp");
   WII_CHECK(ioctl(&f, fs, ISFS_DELETE, BUFFER_B, 64, 0, 0) == 0);
   WII_CHECK(ioctl(&f, fs, ISFS_DELETE, BUFFER_B, 64, 0, 0) == WII_FS_ENOENT);
   put_path(&f, BUFFER_B, "/..");
   WII_CHECK(ioctl(&f, fs, ISFS_DELETE, BUFFER_B, 64, 0, 0) == WII_FS_EINVAL);
   /* A path with no terminator inside its 64 bytes is invalid. */
   memset(f.mem2 + (BUFFER_B - 0x90000000u), 'a', 64);
   WII_CHECK(ioctl(&f, fs, ISFS_DELETE, BUFFER_B, 64, 0, 0) == WII_FS_EINVAL);
   fixture_free(&f);
}

WII_TEST(ios_fs_refuses_format_and_unknown_ioctls)
{
   fs_fixture f;
   fixture_init(&f, true);
   const uint32_t fs = (uint32_t) open_path(&f, "/dev/fs", 0);
   WII_CHECK(ioctl(&f, fs, ISFS_FORMAT, 0, 0, 0, 0) == WII_FS_EACCESS);
   WII_CHECK(ioctl(&f, fs, 0x55u, 0, 0, 0, 0) == WII_FS_EINVAL);
   WII_CHECK(ioctlv(&f, fs, 0x55u, 0, 0) == WII_FS_EINVAL);
   fixture_free(&f);
}

WII_TEST(ios_fs_serves_default_sysconf)
{
   fs_fixture f;
   fixture_init(&f, true);
   WII_CHECK(wii_nand_install_defaults(&f.nand, NULL) == WII_FS_OK);

   /* What libogc's CONF_Init does: open read-only, read 0x4000 bytes. */
   const int32_t fd = open_path(&f, WII_SYSCONF_PATH, 1);
   WII_CHECK(fd > 0);
   WII_CHECK(send_request(&f, CMD_READ, (uint32_t) fd, PHYS(0x90010000u), WII_SYSCONF_SIZE,
                          0, 0, 0) == (int32_t) WII_SYSCONF_SIZE);
   WII_CHECK(memcmp(f.mem2 + 0x10000u, "SCv0", 4) == 0);
   WII_CHECK(send_request(&f, CMD_CLOSE, (uint32_t) fd, 0, 0, 0, 0, 0) == 0);

   const int32_t txt = open_path(&f, WII_SETTING_TXT_PATH, 1);
   WII_CHECK(txt > 0);
   WII_CHECK(send_request(&f, CMD_READ, (uint32_t) txt, PHYS(0x90010000u),
                          WII_SETTING_TXT_SIZE, 0, 0, 0) == (int32_t) WII_SETTING_TXT_SIZE);

   /* CONF_SaveChanges writes the whole file back through mode 2. */
   const int32_t writer = open_path(&f, WII_SYSCONF_PATH, 2);
   WII_CHECK(writer > 0);
   WII_CHECK(send_request(&f, CMD_WRITE, (uint32_t) writer, PHYS(0x90010000u),
                          WII_SYSCONF_SIZE, 0, 0, 0) == (int32_t) WII_SYSCONF_SIZE);
   fixture_free(&f);
}
