/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * ISFS and SYSCONF fixture.
 *
 * Drives libogc's ISFS layer against the VM's /dev/fs: create a directory
 * and a file, write, seek, read back, file stats, attributes, directory
 * listing, usage, stats, rename and recursive delete, plus a path traversal
 * attempt. Then reads settings through CONF (SYS_Init already ran
 * CONF_Init on the SYSCONF and setting.txt the VM generated). run_guest
 * pairs its virtual remote: SYSCONF lists it as the one registered remote
 * and the active one in slot 0.
 *
 * Results are stored at 0x80001000 for run_guest to dump:
 *   [0] number of the first failed step, 0 when every step passed
 *   [1] the failed step's result (0 when every step passed)
 *   [2] CONF_GetLanguage()   (1, English, with the default SYSCONF)
 *   [3] CONF_GetPadSpeakerVolume() (0x58 with the default SYSCONF)
 *
 * setting.txt getters (CONF_GetRegion, CONF_GetArea, CONF_GetVideo) are left
 * out: libogc's __CONF_GetTxt calls newlib's strchr, which uses `eqv`, and
 * the interpreter does not have it yet.
 */

#include <gccore.h>
#include <string.h>

#define DIR_PATH  "/tmp/probe"
#define FILE_PATH "/tmp/probe/data.bin"
#define MOVED     "/tmp/probe/moved"

#define FS_EEXIST (-105)
#define FS_ENOENT (-106)
#define FS_EINVAL (-101)

static volatile u32 *const s_out = (volatile u32 *) 0x80001000;
static u32 s_step;

static const char s_message[32] ATTRIBUTE_ALIGN(32) = "Tucuxi NAND round trip ok!";
static u8 s_buffer[64] ATTRIBUTE_ALIGN(32);
static char s_names[13 * 4] ATTRIBUTE_ALIGN(32);
static fstats s_file_stats ATTRIBUTE_ALIGN(32);
static u32 s_fs_stats[8] ATTRIBUTE_ALIGN(32);
static conf_pads s_pads ATTRIBUTE_ALIGN(32);

/* Record the step; on the first failure, keep its number and result. */
static bool
check(bool passed, s32 result)
{
   s_step++;
   if (!passed && s_out[0] == 0) {
      s_out[0] = s_step;
      s_out[1] = (u32) result;
   }
   return passed;
}

static void
run_isfs(void)
{
   s32 ret;
   u32 count = 0;
   u32 owner = 0;
   u16 group = 0;
   u8 attributes = 0;
   u8 owner_perm = 0;
   u8 group_perm = 0;
   u8 other_perm = 0;
   u32 clusters = 0;
   u32 inodes = 0;

   ret = ISFS_Initialize();
   if (!check(ret == 0, ret)) {
      return;
   }
   /* A persistent NAND root may hold a previous run's tree. */
   ISFS_Delete(DIR_PATH);

   ret = ISFS_CreateDir(DIR_PATH, 0, ISFS_OPEN_RW, ISFS_OPEN_RW, ISFS_OPEN_READ);
   check(ret == 0, ret);
   ret = ISFS_CreateFile(FILE_PATH, 0, ISFS_OPEN_RW, ISFS_OPEN_RW, ISFS_OPEN_READ);
   check(ret == 0, ret);
   ret = ISFS_CreateFile(FILE_PATH, 0, ISFS_OPEN_RW, ISFS_OPEN_RW, ISFS_OPEN_READ);
   check(ret == FS_EEXIST, ret);

   const s32 fd = ISFS_Open(FILE_PATH, ISFS_OPEN_RW);
   if (!check(fd >= 0, fd)) {
      return;
   }
   ret = ISFS_Write(fd, s_message, sizeof(s_message));
   check(ret == (s32) sizeof(s_message), ret);
   ret = ISFS_Seek(fd, 0, 0);
   check(ret == 0, ret);
   ret = ISFS_Read(fd, s_buffer, sizeof(s_buffer));
   check(ret == (s32) sizeof(s_message) && memcmp(s_buffer, s_message, sizeof(s_message)) == 0,
         ret);
   ret = ISFS_GetFileStats(fd, &s_file_stats);
   check(ret == 0 && s_file_stats.file_length == sizeof(s_message) &&
            s_file_stats.file_pos == sizeof(s_message),
         ret);
   ret = ISFS_Close(fd);
   check(ret == 0, ret);

   ret = ISFS_GetAttr(FILE_PATH, &owner, &group, &attributes, &owner_perm, &group_perm,
                      &other_perm);
   check(ret == 0 && owner_perm == ISFS_OPEN_RW && group_perm == ISFS_OPEN_RW &&
            other_perm == ISFS_OPEN_READ,
         ret);

   ret = ISFS_ReadDir(DIR_PATH, NULL, &count);
   check(ret == 0 && count == 1, ret);
   count = 4;
   ret = ISFS_ReadDir(DIR_PATH, s_names, &count);
   check(ret == 0 && count == 1 && strcmp(s_names, "data.bin") == 0, ret);

   ret = ISFS_GetUsage(DIR_PATH, &clusters, &inodes);
   check(ret == 0 && clusters == 1 && inodes == 2, ret);
   ret = ISFS_GetStats(s_fs_stats);
   check(ret == 0 && s_fs_stats[0] == 0x4000, ret);

   ret = ISFS_Rename(FILE_PATH, MOVED);
   check(ret == 0, ret);
   ret = ISFS_Open(FILE_PATH, ISFS_OPEN_READ);
   check(ret == FS_ENOENT, ret);
   ret = ISFS_Delete(DIR_PATH);
   check(ret == 0, ret);
   ret = ISFS_GetAttr(DIR_PATH, &owner, &group, &attributes, &owner_perm, &group_perm,
                      &other_perm);
   check(ret == FS_ENOENT, ret);

   /* Nothing outside the NAND root is reachable. */
   ret = ISFS_Open("/../escape", ISFS_OPEN_READ);
   check(ret == FS_EINVAL, ret);
}

static void
run_conf(void)
{
   s32 ret = CONF_Init();
   check(ret == 0, ret);
   ret = CONF_GetPadDevices(&s_pads);
   check(ret == 0 && s_pads.num_registered == 1, ret);
   /* Slot 0's remote, wire order 32 1F 00 00 5A 27; SYSCONF stores it reversed. */
   static const u8 remote[6] = {0x27, 0x5A, 0x00, 0x00, 0x1F, 0x32};
   check(memcmp(s_pads.registered[0].bdaddr, remote, sizeof(remote)) == 0, 0);
   check(memcmp(s_pads.active[0].bdaddr, remote, sizeof(remote)) == 0, 0);
   s_out[2] = (u32) CONF_GetLanguage();
   s_out[3] = (u32) CONF_GetPadSpeakerVolume();
}

int
main(void)
{
   for (u32 i = 0; i < 4; i++) {
      s_out[i] = 0xEEEEEEEEu;
   }
   s_out[0] = 0;
   s_out[1] = 0;

   run_isfs();
   run_conf();

   /* The host and Wii U runners end the run at an sc with the exit marker
    * in r0 (WII_SC_EXIT_MARKER, "TUCX"); any other sc is a system call. */
   __asm__ volatile("lis 0, 0x5455\n\tori 0, 0, 0x4358\n\tsc" : : : "r0", "memory");

   for (;;) {
   }
   return 0;
}
