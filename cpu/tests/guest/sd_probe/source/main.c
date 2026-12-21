/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * SD card fixture: libogc's real SD driver (__io_wiisd) and libfat against
 * the VM's /dev/sdio/slot0, doing what homebrew does with its card.
 *
 * Expects the card folder (WII_SD_ROOT) to hold:
 *   in.txt   "hello from the host"
 *   edit.txt "abc"
 *   old.txt  anything
 *   gone.txt anything
 *
 * Then it reads in.txt, appends "def" to edit.txt, renames old.txt to
 * "Renamed File.txt", deletes gone.txt, and writes 40000 bytes (two
 * clusters) to apps/sdprobe/data.bin in a new directory. After the run the
 * folder must show all of that.
 *
 * Results are stored at 0x80001000:
 *   [0] number of the first failed step, 0 when every step passed
 *   [1] the failed step's result (errno, or the value seen)
 *   [2] bytes read from in.txt (19 expected)
 *   [3] entries listed in the root directory
 */

#include <errno.h>
#include <fat.h>
#include <gccore.h>
#include <sdcard/wiisd_io.h>
#include <stdio.h>
#include <string.h>
#include <sys/dir.h>
#include <sys/stat.h>
#include <unistd.h>

#define OUT ((volatile u32 *) 0x80001000)
#define DATA_SIZE 40000u

static u32 s_step;
static u8 s_data[DATA_SIZE];

static bool
check(bool passed, s32 value)
{
   s_step++;
   if (!passed && OUT[0] == 0) {
      OUT[0] = s_step;
      OUT[1] = (u32) value;
   }
   return passed;
}

int
main(void)
{
   char text[64];
   memset((void *) OUT, 0xEE, 64);
   OUT[0] = 0;
   OUT[1] = 0;

   if (!check(fatMountSimple("sd", &__io_wiisd), 0)) {
      goto done;
   }

   FILE *file = fopen("sd:/in.txt", "rb");
   if (!check(file != NULL, errno)) {
      goto done;
   }
   const size_t got = fread(text, 1, sizeof(text) - 1u, file);
   fclose(file);
   text[got] = '\0';
   OUT[2] = (u32) got;
   check(strcmp(text, "hello from the host") == 0, (s32) got);

   file = fopen("sd:/edit.txt", "ab");
   if (check(file != NULL, errno)) {
      check(fwrite("def", 1, 3, file) == 3, errno);
      fclose(file);
   }

   check(rename("sd:/old.txt", "sd:/Renamed File.txt") == 0, errno);
   check(unlink("sd:/gone.txt") == 0, errno);

   check(mkdir("sd:/apps", 0777) == 0 || errno == EEXIST, errno);
   check(mkdir("sd:/apps/sdprobe", 0777) == 0, errno);
   for (u32 i = 0; i < DATA_SIZE; i++) {
      s_data[i] = (u8) (i * 7u + 3u);
   }
   file = fopen("sd:/apps/sdprobe/data.bin", "wb");
   if (check(file != NULL, errno)) {
      check(fwrite(s_data, 1, DATA_SIZE, file) == DATA_SIZE, errno);
      fclose(file);
   }

   DIR *dir = opendir("sd:/");
   u32 entries = 0;
   if (check(dir != NULL, errno)) {
      while (readdir(dir)) {
         entries++;
      }
      closedir(dir);
   }
   OUT[3] = entries;

   fatUnmount("sd");

done:
   /* The host and Wii U runners end the run at an sc with the exit marker
    * in r0 (WII_SC_EXIT_MARKER, "TUCX"); any other sc is a system call. */
   __asm__ volatile("lis 0, 0x5455\n\tori 0, 0, 0x4358\n\tsc" : : : "r0", "memory");

   for (;;) {
   }
   return 0;
}
