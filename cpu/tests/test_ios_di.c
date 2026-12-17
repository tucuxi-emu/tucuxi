/* SPDX-License-Identifier: GPL-2.0-or-later */
/* /dev/di through the IPC mailbox, over a synthetic disc image.
 *
 * The command numbers, the 0x20-byte command block layout and the result
 * codes are written from Dolphin's Core/IOS/DI/DI.cpp (the retail IOS ABI),
 * not from ios.c, so a decoder mistake cannot hide behind a matching test.
 * The image is generated here: the project never ships disc data. */
#define _POSIX_C_SOURCE 200809L
/* macOS 27's SDK declares mkstemp only at __DARWIN_C_FULL, which a strict
 * _POSIX_C_SOURCE hides; _DARWIN_C_SOURCE restores it. Ignored elsewhere. */
#define _DARWIN_C_SOURCE

#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "wii/di.h"
#include "wii/ios.h"

/* IPC commands (libogc ipc.c). */
#define CMD_OPEN   1u
#define CMD_CLOSE  2u
#define CMD_IOCTL  6u

/* DI ioctls (Dolphin DIDevice::DIIoctl). */
#define DI_INQUIRY            0x12u
#define DI_READ_DISK_ID       0x70u
#define DI_READ               0x71u
#define DI_GET_LENGTH         0x83u
#define DI_GET_COVER_STATUS   0x88u
#define DI_RESET              0x8Au
#define DI_CLOSE_PARTITION    0x8Cu
#define DI_UNENCRYPTED_READ   0x8Du
#define DI_SEEK               0xABu
#define DI_REQUEST_ERROR      0xE0u

/* DI results (Dolphin DIDevice::DIResult). */
#define DI_SUCCESS          1u
#define DI_READ_TIMED_OUT  16u
#define DI_SECURITY_ERROR  32u

/* IPC result for an unsupported command or descriptor (ios.c). */
#define IPC_RESULT_INVALID 0xFFFFFFFCu

/* A 0x60000-byte image: large enough for the system area and some sector
 * reads, small enough to keep the test quick. */
#define IMAGE_SIZE 0x60000u
#define IMAGE_PATTERN(offset) ((uint8_t) ((offset) * 31u + 7u))

/* Guest addresses (MEM2) and their physical form, as libogc passes them. */
#define REQUEST  0x90001000u
#define INPUT    0x90002000u
#define OUTPUT   0x90003000u
#define OUTPUT2  0x90004000u
#define PATH     0x90005000u
#define PHYS(guest) ((guest) - 0x80000000u)

typedef struct di_fixture
{
   uint8_t *mem1;
   uint8_t *mem2;
   wii_memory memory;
   wii_ios ios;
   wii_di di;
   char image_path[256];
   bool attached;
} di_fixture;

static void
make_image(const char *path)
{
   uint8_t *data = malloc(IMAGE_SIZE);
   WII_CHECK(data != NULL);
   if (!data) {
      return;
   }
   for (unsigned i = 0; i < IMAGE_SIZE; i++) {
      data[i] = IMAGE_PATTERN(i);
   }
   /* Disc ID: a game code, then the Wii magic word at byte 0x18. */
   memcpy(data, "RTST01", 6);
   data[6] = 0; /* disc number */
   data[7] = 0; /* version */
   data[0x18] = 0x5D;
   data[0x19] = 0x1C;
   data[0x1A] = 0x9E;
   data[0x1B] = 0xA3;

   FILE *file = fopen(path, "wb");
   WII_CHECK(file != NULL);
   if (file) {
      WII_CHECK(fwrite(data, 1, IMAGE_SIZE, file) == IMAGE_SIZE);
      fclose(file);
   }
   free(data);
}

static void
make_temp_path(char *path, size_t capacity)
{
   const char *base = getenv("TMPDIR");
   snprintf(path, capacity, "%s/tucuxi-di-XXXXXX",
            base && base[0] ? base : "/tmp");
   const int fd = mkstemp(path);
   WII_CHECK(fd >= 0);
   if (fd >= 0) {
      close(fd);
   }
}

static void
fixture_init(di_fixture *f, bool with_image)
{
   memset(f, 0, sizeof(*f));
   f->mem1 = calloc(1, 0x100000);
   f->mem2 = calloc(1, 0x100000);
   WII_CHECK(f->mem1 != NULL && f->mem2 != NULL);
   WII_CHECK(wii_memory_init(&f->memory, f->mem1, 0x100000, f->mem2, 0x100000));
   WII_CHECK(wii_ios_init(&f->ios, &f->memory));
   make_temp_path(f->image_path, sizeof(f->image_path));
   make_image(f->image_path);
   if (with_image) {
      WII_CHECK(wii_di_init(&f->di, f->image_path));
      wii_ios_attach_di(&f->ios, &f->di);
      f->attached = true;
   }
}

static void
fixture_free(di_fixture *f)
{
   wii_di_close(&f->di);
   unlink(f->image_path);
   free(f->mem1);
   free(f->mem2);
}

/* Send one request: command, fd and the five argument words. */
static int32_t
send_request(di_fixture *f, uint32_t command, uint32_t fd, uint32_t a0, uint32_t a1,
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
put_bytes(di_fixture *f, uint32_t address, const void *data, size_t size)
{
   WII_CHECK(wii_mem_write_bytes(&f->memory, address, data, size));
}

static int32_t
open_di(di_fixture *f)
{
   uint8_t path[64] = { 0 };

   memcpy(path, "/dev/di", 7);
   put_bytes(f, PATH, path, sizeof(path));
   return send_request(f, CMD_OPEN, 0, PATH, 0, 0, 0, 0);
}

/* Lay down a command block: 0x20 bytes, parameters as big-endian words at
 * +4 (length or parameter) and +8 (position, in 32-bit words). */
static void
set_command(di_fixture *f, uint32_t parameter, uint32_t position)
{
   uint8_t block[0x20] = { 0 };

   block[4] = (uint8_t) (parameter >> 24);
   block[5] = (uint8_t) (parameter >> 16);
   block[6] = (uint8_t) (parameter >> 8);
   block[7] = (uint8_t) parameter;
   block[8] = (uint8_t) (position >> 24);
   block[9] = (uint8_t) (position >> 16);
   block[10] = (uint8_t) (position >> 8);
   block[11] = (uint8_t) position;
   put_bytes(f, INPUT, block, sizeof(block));
}

static int32_t
send_ioctl(di_fixture *f, uint32_t fd, uint32_t ioctl, uint32_t input_length,
           uint32_t output, uint32_t output_length)
{
   return send_request(f, CMD_IOCTL, fd, ioctl, INPUT, input_length, output,
                       output_length);
}

static uint8_t
image_byte(uint32_t offset)
{
   if (offset == 0x18u) {
      return 0x5Du;
   }
   if (offset == 0x19u) {
      return 0x1Cu;
   }
   if (offset == 0x1Au) {
      return 0x9Eu;
   }
   if (offset == 0x1Bu) {
      return 0xA3u;
   }
   if (offset < 6u) {
      return (uint8_t) "RTST01"[offset];
   }
   if (offset == 6u || offset == 7u) {
      return 0;
   }
   return IMAGE_PATTERN(offset);
}

static uint8_t
read_guest_byte(di_fixture *f, uint32_t address)
{
   uint32_t value = 0;

   WII_CHECK(wii_mem_read(&f->memory, address, 1, &value));
   return (uint8_t) value;
}

static uint32_t
read_guest_u32(di_fixture *f, uint32_t address)
{
   uint32_t value = 0;

   WII_CHECK(wii_mem_read(&f->memory, address, 4, &value));
   return value;
}

WII_TEST(di_open_without_image_fails_ioctls)
{
   di_fixture f;
   fixture_init(&f, false);

   const int32_t fd = open_di(&f);
   WII_CHECK(fd > 0);
   set_command(&f, 0, 0);
   WII_CHECK_U32((uint32_t) send_ioctl(&f, (uint32_t) fd, DI_READ_DISK_ID, 0x20,
                                       OUTPUT, 0x20),
                 IPC_RESULT_INVALID);
   fixture_free(&f);
}

/* Inquiry asks the drive itself, so it answers with or without a disc. The
 * reply starts with the revision level (u16), the device code (u16) and the
 * release date (u32); the values are a real Wii's drive, as recorded in
 * Dolphin's DI device. Channel loaders read the device code before booting
 * and refuse to start when Inquiry fails. */
static void
check_inquiry(di_fixture *f, int32_t fd)
{
   set_command(f, 0, 0);
   WII_CHECK_U32((uint32_t) send_ioctl(f, (uint32_t) fd, DI_INQUIRY, 0x20, OUTPUT, 0x20),
                 DI_SUCCESS);
   WII_CHECK_U32(read_guest_u32(f, OUTPUT), 0x00000002u);
   WII_CHECK_U32(read_guest_u32(f, OUTPUT + 4u), 0x20060526u);
}

WII_TEST(di_inquiry_answers_with_and_without_a_disc)
{
   di_fixture f;
   fixture_init(&f, false);
   check_inquiry(&f, open_di(&f));
   fixture_free(&f);

   fixture_init(&f, true);
   check_inquiry(&f, open_di(&f));
   fixture_free(&f);
}

WII_TEST(di_reads_disk_id)
{
   di_fixture f;
   fixture_init(&f, true);
   const int32_t fd = open_di(&f);
   WII_CHECK(fd > 0);

   set_command(&f, 0, 0);
   WII_CHECK_U32((uint32_t) send_ioctl(&f, (uint32_t) fd, DI_READ_DISK_ID, 0x20,
                                       OUTPUT, 0x20),
                 DI_SUCCESS);
   for (uint32_t i = 0; i < 0x20; i++) {
      WII_CHECK_U32(read_guest_byte(&f, OUTPUT + i), image_byte(i));
   }
   WII_CHECK_U32(read_guest_u32(&f, OUTPUT + 0x18), 0x5D1C9EA3u);
   fixture_free(&f);
}

WII_TEST(di_reads_image_data)
{
   di_fixture f;
   fixture_init(&f, true);
   const int32_t fd = open_di(&f);
   WII_CHECK(fd > 0);

   /* Position is in 32-bit words: 0x8000 means byte 0x20000. */
   set_command(&f, 0x40, 0x8000);
   WII_CHECK_U32((uint32_t) send_ioctl(&f, (uint32_t) fd, DI_READ, 0x20, OUTPUT,
                                       0x40),
                 DI_SUCCESS);
   for (uint32_t i = 0; i < 0x40; i++) {
      WII_CHECK_U32(read_guest_byte(&f, OUTPUT + i),
                    IMAGE_PATTERN(0x20000u + i));
   }
   /* GetLength reports the last transfer. */
   set_command(&f, 0, 0);
   WII_CHECK_U32((uint32_t) send_ioctl(&f, (uint32_t) fd, DI_GET_LENGTH, 0x20,
                                       OUTPUT2, 4),
                 DI_SUCCESS);
   WII_CHECK_U32(read_guest_u32(&f, OUTPUT2), 0x40u);
   fixture_free(&f);
}

WII_TEST(di_rejects_short_output_and_short_image)
{
   di_fixture f;
   fixture_init(&f, true);
   const int32_t fd = open_di(&f);
   WII_CHECK(fd > 0);

   set_command(&f, 0x40, 0x8000);
   WII_CHECK_U32((uint32_t) send_ioctl(&f, (uint32_t) fd, DI_READ, 0x20, OUTPUT,
                                       0x20),
                 DI_READ_TIMED_OUT);

   /* Byte 0x5FFFF is the last one in the image; a word there is out of it. */
   set_command(&f, 0x10, (IMAGE_SIZE - 4u) / 4u);
   WII_CHECK_U32((uint32_t) send_ioctl(&f, (uint32_t) fd, DI_READ, 0x20, OUTPUT,
                                       0x10),
                 DI_READ_TIMED_OUT);
   fixture_free(&f);
}

WII_TEST(di_unencrypted_read_restricts_the_system_area)
{
   di_fixture f;
   fixture_init(&f, true);
   const int32_t fd = open_di(&f);
   WII_CHECK(fd > 0);

   set_command(&f, 0x20, 0x10); /* byte 0x40, inside the system area */
   WII_CHECK_U32((uint32_t) send_ioctl(&f, (uint32_t) fd, DI_UNENCRYPTED_READ,
                                       0x20, OUTPUT, 0x20),
                 DI_SUCCESS);
   for (uint32_t i = 0; i < 0x20; i++) {
      WII_CHECK_U32(read_guest_byte(&f, OUTPUT + i), IMAGE_PATTERN(0x40u + i));
   }

   /* Byte 0x50000 is the first byte after the system area. */
   set_command(&f, 4, WII_DI_SYSTEM_AREA_SIZE / 4u);
   WII_CHECK_U32((uint32_t) send_ioctl(&f, (uint32_t) fd, DI_UNENCRYPTED_READ,
                                       0x20, OUTPUT, 4),
                 DI_SECURITY_ERROR);
   fixture_free(&f);
}

WII_TEST(di_drive_commands_succeed)
{
   di_fixture f;
   fixture_init(&f, true);
   const int32_t fd = open_di(&f);
   WII_CHECK(fd > 0);

   set_command(&f, 0, 0);
   WII_CHECK_U32((uint32_t) send_ioctl(&f, (uint32_t) fd, DI_SEEK, 0x20, 0, 0),
                 DI_SUCCESS);
   WII_CHECK_U32((uint32_t) send_ioctl(&f, (uint32_t) fd, DI_RESET, 0x20, 0, 0),
                 DI_SUCCESS);
   WII_CHECK_U32((uint32_t) send_ioctl(&f, (uint32_t) fd, DI_CLOSE_PARTITION,
                                       0x20, 0, 0),
                 DI_SUCCESS);

   /* RequestError reports no error. */
   WII_CHECK_U32((uint32_t) send_ioctl(&f, (uint32_t) fd, DI_REQUEST_ERROR, 0x20,
                                       OUTPUT, 4),
                 DI_SUCCESS);
   WII_CHECK_U32(read_guest_u32(&f, OUTPUT), 0u);

   /* 2: cover closed, disc inserted. */
   WII_CHECK_U32((uint32_t) send_ioctl(&f, (uint32_t) fd, DI_GET_COVER_STATUS,
                                       0x20, OUTPUT, 4),
                 DI_SUCCESS);
   WII_CHECK_U32(read_guest_u32(&f, OUTPUT), 2u);

   /* Inquiry fills 0x20 bytes. */
   set_command(&f, 0, 0);
   WII_CHECK_U32((uint32_t) send_ioctl(&f, (uint32_t) fd, DI_INQUIRY, 0x20, OUTPUT,
                                       0x20),
                 DI_SUCCESS);
   fixture_free(&f);
}

WII_TEST(di_rejects_malformed_commands)
{
   di_fixture f;
   fixture_init(&f, true);
   const int32_t fd = open_di(&f);
   WII_CHECK(fd > 0);

   /* A command block is always 0x20 bytes. */
   set_command(&f, 0, 0);
   WII_CHECK_U32((uint32_t) send_ioctl(&f, (uint32_t) fd, DI_READ_DISK_ID, 0x10,
                                       OUTPUT, 0x20),
                 DI_SECURITY_ERROR);
   WII_CHECK_U32((uint32_t) send_ioctl(&f, (uint32_t) fd, 0x99u, 0x20, OUTPUT,
                                       0x20),
                 DI_SECURITY_ERROR);
   fixture_free(&f);
}

WII_TEST(di_one_descriptor_and_close)
{
   di_fixture f;
   fixture_init(&f, true);
   const int32_t fd = open_di(&f);
   WII_CHECK(fd > 0);
   WII_CHECK_U32((uint32_t) open_di(&f), IPC_RESULT_INVALID);

   WII_CHECK_U32((uint32_t) send_request(&f, CMD_CLOSE, (uint32_t) fd, 0, 0, 0, 0, 0),
                 0u);
   /* Gone from the ioctl dispatch: back to the unsupported path. */
   set_command(&f, 0, 0);
   WII_CHECK_U32((uint32_t) send_ioctl(&f, (uint32_t) fd, DI_READ_DISK_ID, 0x20,
                                       OUTPUT, 0x20),
                 IPC_RESULT_INVALID);
   /* And it can be opened again. */
   WII_CHECK(open_di(&f) > 0);
   fixture_free(&f);
}

WII_TEST(di_rejects_missing_image)
{
   wii_di di;

   WII_CHECK(!wii_di_init(&di, "/nonexistent/tucuxi-disc.iso"));
   WII_CHECK(!wii_di_init(NULL, "/tmp/x"));
}
