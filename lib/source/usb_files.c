/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/usb_files.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <malloc.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/iosupport.h>
#include <sys/stat.h>

#include <coreinit/mutex.h>

#include "vm/raw_device.h"
#include "wii/drive_files.h"

/* What the C library reads at once: a cluster of a Wii disc. */
#define BLOCK 0x8000u
#define BOUNCE 0x20000u
#define ALIGNMENT 0x40u

typedef struct usb_file
{
   wii_drive_file *file;
   uint64_t position;
} usb_file;

typedef struct usb_folder
{
   wii_drive_folder *folder;
} usb_folder;

static vm_raw_device s_device;
static uint8_t *s_bounce;
static bool s_mounted;
static bool s_registered;
static OSMutex s_lock;

/* ---- Sectors ---- */

static bool
read_sectors(void *context, uint64_t sector, uint32_t count, void *data)
{
   vm_raw_device *device = context;
   const uint32_t most = BOUNCE / device->sector_size;
   uint8_t *to = data;
   while (count > 0) {
      const uint32_t now = count < most ? count : most;
      const uint32_t bytes = now * device->sector_size;
      const bool aligned = ((uintptr_t) to & (ALIGNMENT - 1u)) == 0;
      if (!vm_raw_device_read(device, sector, now, aligned ? to : s_bounce)) {
         return false;
      }
      if (!aligned) {
         memcpy(to, s_bounce, bytes);
      }
      to += bytes;
      sector += now;
      count -= now;
   }
   return true;
}

/* ---- The C library's files ---- */

/* "usb:/games/a.iso" -> "/games/a.iso" */
static const char *
below(const char *path)
{
   const char *colon = strchr(path, ':');
   return colon ? colon + 1 : path;
}

static int
fail(struct _reent *r, int error)
{
   r->_errno = error;
   return -1;
}

static void
describe(struct stat *st, bool is_folder, uint64_t size)
{
   memset(st, 0, sizeof(*st));
   st->st_mode = is_folder ? S_IFDIR | 0555 : S_IFREG | 0444;
   st->st_nlink = 1;
   st->st_size = (off_t) size;
   st->st_blksize = BLOCK;
   st->st_blocks = (blkcnt_t) ((size + 511u) / 512u);
}

static int
usb_open(struct _reent *r, void *state, const char *path, int flags, int mode)
{
   (void) mode;
   usb_file *file = state;
   if ((flags & O_ACCMODE) != O_RDONLY) {
      return fail(r, EROFS);
   }
   OSLockMutex(&s_lock);
   file->file = s_mounted ? wii_drive_file_open(below(path)) : NULL;
   OSUnlockMutex(&s_lock);
   file->position = 0;
   return file->file ? 0 : fail(r, ENOENT);
}

static int
usb_close(struct _reent *r, void *state)
{
   (void) r;
   usb_file *file = state;
   OSLockMutex(&s_lock);
   wii_drive_file_close(file->file);
   OSUnlockMutex(&s_lock);
   file->file = NULL;
   return 0;
}

static ssize_t
usb_read(struct _reent *r, void *state, char *data, size_t size)
{
   usb_file *file = state;
   OSLockMutex(&s_lock);
   const int64_t got =
      s_mounted ? wii_drive_file_read(file->file, file->position, data, size) : -1;
   OSUnlockMutex(&s_lock);
   if (got < 0) {
      return fail(r, EIO);
   }
   file->position += (uint64_t) got;
   return (ssize_t) got;
}

static off_t
usb_seek(struct _reent *r, void *state, off_t offset, int from)
{
   usb_file *file = state;
   const int64_t start = from == SEEK_SET   ? 0
                         : from == SEEK_CUR ? (int64_t) file->position
                                            : (int64_t) wii_drive_file_size(file->file);
   if (start + offset < 0) {
      return fail(r, EINVAL);
   }
   file->position = (uint64_t) (start + offset);
   return (off_t) file->position;
}

static int
usb_fstat(struct _reent *r, void *state, struct stat *st)
{
   (void) r;
   const usb_file *file = state;
   describe(st, false, wii_drive_file_size(file->file));
   return 0;
}

static int
usb_stat(struct _reent *r, const char *path, struct stat *st)
{
   wii_drive_entry entry;
   OSLockMutex(&s_lock);
   const bool found = s_mounted && wii_drive_stat(below(path), &entry);
   OSUnlockMutex(&s_lock);
   if (!found) {
      return fail(r, ENOENT);
   }
   describe(st, entry.is_folder, entry.size);
   return 0;
}

static DIR_ITER *
usb_diropen(struct _reent *r, DIR_ITER *state, const char *path)
{
   usb_folder *folder = state->dirStruct;
   OSLockMutex(&s_lock);
   folder->folder = s_mounted ? wii_drive_folder_open(below(path)) : NULL;
   OSUnlockMutex(&s_lock);
   if (!folder->folder) {
      r->_errno = ENOENT;
      return NULL;
   }
   return state;
}

static int
usb_dirreset(struct _reent *r, DIR_ITER *state)
{
   (void) state;
   return fail(r, ENOSYS);
}

static int
usb_dirnext(struct _reent *r, DIR_ITER *state, char *name, struct stat *st)
{
   usb_folder *folder = state->dirStruct;
   wii_drive_entry entry;
   OSLockMutex(&s_lock);
   /* A name that is longer in UTF-8 than the C library has room for is left out. */
   bool found;
   do {
      found = s_mounted && wii_drive_folder_next(folder->folder, &entry);
   } while (found && strlen(entry.name) > NAME_MAX);
   OSUnlockMutex(&s_lock);
   if (!found) {
      return fail(r, ENOENT);
   }
   strcpy(name, entry.name);
   if (st) {
      describe(st, entry.is_folder, entry.size);
   }
   return 0;
}

static int
usb_dirclose(struct _reent *r, DIR_ITER *state)
{
   (void) r;
   usb_folder *folder = state->dirStruct;
   OSLockMutex(&s_lock);
   wii_drive_folder_close(folder->folder);
   OSUnlockMutex(&s_lock);
   return 0;
}

static const devoptab_t s_files = {
   .name = "usb",
   .structSize = sizeof(usb_file),
   .open_r = usb_open,
   .close_r = usb_close,
   .read_r = usb_read,
   .seek_r = usb_seek,
   .fstat_r = usb_fstat,
   .stat_r = usb_stat,
   .lstat_r = usb_stat,
   .dirStateSize = sizeof(usb_folder),
   .diropen_r = usb_diropen,
   .dirreset_r = usb_dirreset,
   .dirnext_r = usb_dirnext,
   .dirclose_r = usb_dirclose,
};

/* ---- Mounting ---- */

vm_usb_result
vm_usb_files_mount(wii_drive_format *format)
{
   static const char *const paths[] = { "/dev/usb01", "/dev/usb02" };
   vm_usb_result result = VM_USB_NO_DRIVE;
   if (format) {
      *format = WII_DRIVE_UNKNOWN;
   }
   vm_usb_files_unmount();
   if (!s_registered) {
      OSInitMutex(&s_lock);
      s_registered = AddDevice(&s_files) >= 0;
   }
   if (!s_bounce) {
      s_bounce = memalign(ALIGNMENT, BOUNCE);
   }
   if (!s_registered || !s_bounce) {
      return result;
   }
   for (unsigned i = 0; i < sizeof(paths) / sizeof(paths[0]) && !s_mounted; i++) {
      if (!vm_raw_device_open(&s_device, paths[i])) {
         continue;
      }
      const wii_drive_source source = { read_sectors, &s_device, s_device.sector_size };
      const wii_drive_mounted mounted = wii_drive_mount(&source);
      if (mounted.ok) {
         s_mounted = true;
         result = VM_USB_OK;
      } else {
         vm_raw_device_close(&s_device);
         if (mounted.format != WII_DRIVE_UNKNOWN) {
            result = VM_USB_FORMAT;
         } else if (result == VM_USB_NO_DRIVE) {
            result = VM_USB_WII_U;
         }
      }
      if (format && mounted.format != WII_DRIVE_UNKNOWN) {
         *format = mounted.format;
      }
   }
   return result;
}

void
vm_usb_files_unmount(void)
{
   if (s_mounted) {
      OSLockMutex(&s_lock);
      s_mounted = false;
      wii_drive_unmount();
      vm_raw_device_close(&s_device);
      OSUnlockMutex(&s_lock);
   }
}

bool
vm_usb_files_has(const char *path)
{
   return strncmp(path, VM_USB_PREFIX, sizeof(VM_USB_PREFIX) - 1u) == 0;
}
