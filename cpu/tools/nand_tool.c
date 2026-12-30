/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file nand_tool.c
 * @brief Look into the guest's NAND, and copy between a folder and a NAND file.
 *
 *     nand_tool info <nand>          size, state and installed titles
 *     nand_tool list <nand>          every file
 *     nand_tool check <nand.bin>     read all of it and compare the checksums
 *     nand_tool copy <from> <to>     copy everything into <to>
 *     nand_tool get <nand> <path>    write one file to the standard output
 *     nand_tool install <nand.bin> <file.wad> <otp.bin>
 *                                    install a channel, with the keys in your
 *                                    own console's OTP dump
 *
 * A name that ends in .bin is a NAND file (wii/nand_image.h), any other a
 * folder. `copy` adds to what <to> has and makes it if it is missing.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nand_host.h"
#include "wii/nand.h"
#include "wii/nand_image.h"
#include "wii/crypto.h"
#include "wii/title.h"
#include "wii/wad.h"

static bool
open_nand(wii_nand *nand, const char *path, bool create)
{
   const size_t length = strlen(path);
   const bool file = length > 4u && strcmp(path + length - 4u, ".bin") == 0;
   const bool missing = wii_nand_host_stat(path, NULL) == WII_NAND_HOST_MISSING;
   wii_nand_image_report report = { 0, false, false };
   if (file) {
      if (!wii_nand_open_image(nand, path, create && missing, &report)) {
         fprintf(stderr, "%s: no usable NAND, or in use\n", path);
         return false;
      }
      fprintf(stderr, "%s: state %llu%s%s\n", path, (unsigned long long) report.generation,
              report.rolled_back ? ", the newest one is damaged" : "",
              report.header_damaged ? ", one header is not whole" : "");
      return true;
   }
   if (create && missing) {
      (void) wii_nand_host_mkdir(path);
   }
   if (!wii_nand_init(nand, path)) {
      fprintf(stderr, "%s: no such folder\n", path);
      return false;
   }
   return true;
}

static int
info(wii_nand *nand)
{
   static wii_title titles[256];
   wii_nand_stats stats;
   if (wii_nand_get_stats(nand, &stats) != WII_FS_OK) {
      return 1;
   }
   printf("%u of %u clusters, %u of %u files and folders\n", (unsigned) stats.used_clusters,
          (unsigned) (stats.used_clusters + stats.free_clusters), (unsigned) stats.used_inodes,
          (unsigned) (stats.used_inodes + stats.free_inodes));
   const unsigned count = wii_title_scan(nand, titles, 256u);
   for (unsigned i = 0; i < count; i++) {
      printf("%-8s %s%s  %s\n", titles[i].code, WII_TITLE_NAND_PREFIX, titles[i].program,
             titles[i].name);
   }
   return 0;
}

typedef struct place
{
   wii_nand *nand;
   const char *path;
} place;

static bool
list_entry(void *ctx, const char *name)
{
   const place *in = ctx;
   char path[WII_NAND_PATH_MAX];
   int file;
   uint32_t size = 0;
   uint32_t position = 0;
   snprintf(path, sizeof(path), "%s/%s", strcmp(in->path, "/") == 0 ? "" : in->path, name);
   if (wii_nand_open(in->nand, path, WII_NAND_MODE_READ, &file) == WII_FS_OK) {
      (void) wii_nand_file_stats(in->nand, file, &size, &position);
      wii_nand_close(in->nand, file);
      printf("%10u %s\n", (unsigned) size, path);
   } else {
      place inside = { in->nand, path };
      uint32_t count = 0;
      printf("%10s %s/\n", "", path);
      (void) wii_nand_list_dir(in->nand, path, UINT32_MAX, list_entry, &inside, &count);
   }
   return true;
}

static int
check(wii_nand *nand)
{
   uint32_t node = 0;
   if (!nand->image) {
      fprintf(stderr, "only a NAND file has checksums\n");
      return 2;
   }
   const int32_t damaged = wii_nand_image_check(nand->image, &node);
   if (damaged < 0) {
      fprintf(stderr, "cannot check (%d)\n", (int) damaged);
      return 1;
   }
   printf("%d damaged blocks\n", (int) damaged);
   return damaged != 0;
}

static bool
read_wad(void *context, uint32_t offset, void *data, uint32_t size)
{
   FILE *file = context;
   return fseek(file, (long) offset, SEEK_SET) == 0 && fread(data, 1, size, file) == size;
}

static int
install(wii_nand *nand, const char *wad_path, const char *otp_path)
{
   uint8_t otp[WII_OTP_SIZE];
   uint8_t key[16];
   wii_wad wad;
   FILE *otp_file = fopen(otp_path, "rb");
   FILE *file = fopen(wad_path, "rb");
   const bool have_otp = otp_file && fread(otp, 1, sizeof(otp), otp_file) == sizeof(otp);
   if (otp_file) {
      fclose(otp_file);
   }
   if (!have_otp || !file || fseek(file, 0, SEEK_END) != 0) {
      fprintf(stderr, "cannot read %s\n", have_otp ? wad_path : otp_path);
      if (file) {
         fclose(file);
      }
      wii_wipe(otp, sizeof(otp));
      return 1;
   }
   wii_wad_result result = wii_wad_open(&wad, read_wad, file, (uint32_t) ftell(file));
   if (result == WII_WAD_OK) {
      result = wii_wad_find_key(&wad, otp, key);
   }
   if (result == WII_WAD_OK) {
      result = wii_wad_install(&wad, key, nand, NULL, NULL);
   }
   wii_wipe(otp, sizeof(otp));
   wii_wipe(key, sizeof(key));
   wii_wad_close(&wad);
   fclose(file);
   printf("%s: %s\n", wad_path, wii_wad_result_text(result));
   return result != WII_WAD_OK;
}

int
main(int argc, char **argv)
{
   static wii_nand nands[2];
   const char *command = argc > 1 ? argv[1] : "";
   const bool two = strcmp(command, "copy") == 0 || strcmp(command, "get") == 0;
   const bool three = strcmp(command, "install") == 0;
   if (argc != (three ? 5 : two ? 4 : 3)) {
      fprintf(stderr,
              "usage: %s info|list|check <nand>, copy <from> <to>, get <nand> <path>, "
              "install <nand.bin> <file.wad> <otp.bin>\n",
              argv[0]);
      return 2;
   }
   if (!open_nand(&nands[0], argv[2], three)) {
      return 1;
   }
   int status = 2;
   if (strcmp(command, "info") == 0) {
      status = info(&nands[0]);
   } else if (strcmp(command, "list") == 0) {
      place root = { &nands[0], "/" };
      uint32_t count = 0;
      status = wii_nand_list_dir(&nands[0], "/", UINT32_MAX, list_entry, &root, &count) !=
               WII_FS_OK;
   } else if (strcmp(command, "check") == 0) {
      status = check(&nands[0]);
   } else if (strcmp(command, "get") == 0) {
      size_t size = 0;
      uint8_t *data = wii_nand_load(&nands[0], argv[3], &size);
      status = !data || fwrite(data, 1, size, stdout) != size;
      free(data);
   } else if (three) {
      status = install(&nands[0], argv[3], argv[4]);
   } else if (strcmp(command, "copy") == 0) {
      status = 1;
      if (open_nand(&nands[1], argv[3], true)) {
         const int32_t result = wii_nand_copy(&nands[0], &nands[1], NULL, NULL);
         if (result != WII_FS_OK) {
            fprintf(stderr, "copy stopped (%d)\n", (int) result);
         }
         status = result != WII_FS_OK;
         wii_nand_close_all(&nands[1]);
      }
   } else {
      fprintf(stderr, "%s: no such command\n", command);
   }
   wii_nand_close_all(&nands[0]);
   return status;
}
