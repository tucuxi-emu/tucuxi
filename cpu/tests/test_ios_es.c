/* SPDX-License-Identifier: GPL-2.0-or-later */
/* /dev/es title and content calls through the IPC mailbox.
 *
 * Request layouts and ioctl numbers are written from libogc's es.c (the
 * guest side: IOCTL_ES_* and the IOS_IoctlvFormat strings), and the NAND
 * layout from WiiBrew's "Title database" and "/shared1/content.map", not
 * from ios.c. */
#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE

#include "test.h"

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "nand_test_root.h"
#include "wii/ios.h"
#include "wii/nand.h"

#define CMD_OPEN   1u
#define CMD_CLOSE  2u
#define CMD_IOCTLV 7u

/* libogc es.c */
#define ES_OPENCONTENT  0x09u /* "i:"   index */
#define ES_READCONTENT  0x0Au /* "i:d"  cfd, buffer */
#define ES_CLOSECONTENT 0x0Bu /* "i:"   cfd */
#define ES_GETDATADIR   0x1Du /* "q:d"  title, path[30] */
#define ES_GETTITLEID   0x20u /* ":d"   title */
#define ES_SEEKCONTENT  0x23u /* "iii:" cfd, offset, whence */
#define ES_GETVIEWCNT   0x12u /* "q:i"  title, count */
#define ES_GETVIEWS     0x13u /* "qi:d" title, count, views */
#define ES_GETCONSUMPTION 0x16u /* "q:di" ticket, records, count */
#define ES_DIGETVIEW    0x1Bu /* "d:d"  ticket or nothing, view */
#define ES_DIGETTMDSIZE 0x39u /* ":i"   size */
#define ES_DIGETTMD     0x3Au /* "i:d"  size, TMD */

#define ES_EINVAL (-1017)

#define REQUEST  0x90001000u
#define VECTORS  0x90002000u
#define BUFFER_A 0x90003000u
#define BUFFER_B 0x90004000u
#define BUFFER_C 0x90005000u
#define PHYS(guest) ((guest) - 0x80000000u)

#define TITLE 0x0001000154455354ull /* 00010001-"TEST" */

static const char k_normal[] = "normal content, index 0";
static const char k_shared[] = "shared content, index 1";
static const uint8_t k_shared_hash[20] = { 0x5A, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06,
                                           0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D,
                                           0x0E, 0x0F, 0x10, 0x11, 0x12, 0x13 };

typedef struct es_fixture
{
   uint8_t *mem1;
   uint8_t *mem2;
   wii_memory memory;
   wii_ios ios;
   wii_nand nand;
   nand_test_root root;
} es_fixture;

static void
put_host_file(es_fixture *f, const char *path, const void *data, size_t size)
{
   char full[NAND_TEST_PATH_MAX];
   snprintf(full, sizeof(full), "%s%s", f->root.path, path);
   for (char *slash = strchr(full + strlen(f->root.path) + 1, '/'); slash;
        slash = strchr(slash + 1, '/')) {
      *slash = '\0';
      mkdir(full, 0777);
      *slash = '/';
   }
   FILE *file = fopen(full, "wb");
   WII_CHECK(file != NULL);
   WII_CHECK(fwrite(data, 1, size, file) == size);
   fclose(file);
}

static void
be16(uint8_t *p, uint32_t v)
{
   p[0] = (uint8_t) (v >> 8);
   p[1] = (uint8_t) v;
}

static void
be32(uint8_t *p, uint32_t v)
{
   p[0] = (uint8_t) (v >> 24);
   p[1] = (uint8_t) (v >> 16);
   p[2] = (uint8_t) (v >> 8);
   p[3] = (uint8_t) v;
}

/* A title as ES leaves it installed: a TMD with a normal content (index 0,
 * id 5) and a shared one (index 1, type 0x8001), the normal content under
 * the title, the shared one in /shared1 under the name content.map gives
 * its hash. */
static void
install_title(es_fixture *f)
{
   uint8_t tmd[0x1E4 + 2 * 0x24] = { 0 };
   be32(tmd, 0x00010001u);
   be32(tmd + 0x18C, (uint32_t) (TITLE >> 32));
   be32(tmd + 0x190, (uint32_t) TITLE);
   be32(tmd + 0x184, 0x00000001u); /* system version: IOS 55 */
   be32(tmd + 0x188, 55u);
   be16(tmd + 0x1DE, 2u); /* content count */
   uint8_t *record = tmd + 0x1E4;
   be32(record, 5u);
   be16(record + 4, 0u);
   be16(record + 6, 0x0001u);
   be32(record + 12, sizeof(k_normal));
   record += 0x24;
   be32(record, 7u);
   be16(record + 4, 1u);
   be16(record + 6, 0x8001u);
   be32(record + 12, sizeof(k_shared));
   memcpy(record + 16, k_shared_hash, sizeof(k_shared_hash));
   put_host_file(f, "/title/00010001/54455354/content/title.tmd", tmd, sizeof(tmd));
   put_host_file(f, "/title/00010001/54455354/content/00000005.app", k_normal,
                 sizeof(k_normal));

   /* Another title's shared content comes first in the map. */
   uint8_t map[2 * 28];
   memset(map, 0xEE, sizeof(map));
   memcpy(map, "00000000", 8);
   memcpy(map + 28, "00000001", 8);
   memcpy(map + 36, k_shared_hash, sizeof(k_shared_hash));
   put_host_file(f, "/shared1/content.map", map, sizeof(map));
   put_host_file(f, "/shared1/00000000.app", "wrong", 5);
   put_host_file(f, "/shared1/00000001.app", k_shared, sizeof(k_shared));
}

static void
fixture_init(es_fixture *f)
{
   f->mem1 = calloc(1, 0x100000);
   f->mem2 = calloc(1, 0x100000);
   WII_CHECK(f->mem1 != NULL && f->mem2 != NULL);
   WII_CHECK(wii_memory_init(&f->memory, f->mem1, 0x100000, f->mem2, 0x100000));
   WII_CHECK(wii_ios_init(&f->ios, &f->memory));
   nand_test_root_create(&f->root);
   WII_CHECK(wii_nand_init(&f->nand, f->root.path));
   wii_ios_attach_nand(&f->ios, &f->nand);
}

static void
fixture_free(es_fixture *f)
{
   wii_nand_close_all(&f->nand);
   nand_test_root_destroy(&f->root);
   free(f->mem1);
   free(f->mem2);
}

static int32_t
send_request(es_fixture *f, uint32_t command, uint32_t fd, uint32_t a0, uint32_t a1,
             uint32_t a2, uint32_t a3)
{
   const uint32_t words[8] = { command, 0, fd, a0, a1, a2, a3, 0 };
   uint32_t result = 0;
   for (unsigned i = 0; i < 8; i++) {
      WII_CHECK(wii_mem_write(&f->memory, REQUEST + i * 4u, 4, words[i]));
   }
   WII_CHECK(wii_mem_write(&f->memory, WII_IPC_BASE + 0u, 4, PHYS(REQUEST)));
   WII_CHECK(wii_mem_write(&f->memory, WII_IPC_BASE + 4u, 4, 1u));
   WII_CHECK(wii_mem_read(&f->memory, REQUEST + 4u, 4, &result));
   return (int32_t) result;
}

static int32_t
open_es(es_fixture *f)
{
   WII_CHECK(wii_mem_write_bytes(&f->memory, BUFFER_C, "/dev/es", 8));
   return send_request(f, CMD_OPEN, 0, PHYS(BUFFER_C), 0, 0, 0);
}

static void
put_vector(es_fixture *f, unsigned index, uint32_t guest, uint32_t length)
{
   WII_CHECK(wii_mem_write(&f->memory, VECTORS + index * 8u, 4, PHYS(guest)));
   WII_CHECK(wii_mem_write(&f->memory, VECTORS + index * 8u + 4u, 4, length));
}

/* Each 32-bit input gets its own 4-byte buffer, as IOS_IoctlvFormat does. */
static int32_t
es_call(es_fixture *f, uint32_t fd, uint32_t ioctl, unsigned count_in,
        const uint32_t *in, uint32_t out, uint32_t out_length)
{
   for (unsigned i = 0; i < count_in; i++) {
      const uint32_t at = BUFFER_A + i * 0x20u;
      WII_CHECK(wii_mem_write(&f->memory, at, 4, in[i]));
      put_vector(f, i, at, 4);
   }
   if (out) {
      put_vector(f, count_in, out, out_length);
   }
   return send_request(f, CMD_IOCTLV, fd, ioctl, count_in, out ? 1u : 0u, PHYS(VECTORS));
}

static int32_t
read_content(es_fixture *f, uint32_t fd, int32_t cfd, uint32_t length)
{
   const uint32_t in[1] = { (uint32_t) cfd };
   WII_CHECK(wii_mem_write_bytes(&f->memory, BUFFER_B, "\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC",
                                 8));
   return es_call(f, fd, ES_READCONTENT, 1, in, BUFFER_B, length);
}

static void
check_bytes(es_fixture *f, uint32_t address, const char *expected, size_t length)
{
   char buffer[64] = { 0 };
   WII_CHECK(length <= sizeof(buffer));
   WII_CHECK(wii_mem_read_bytes(&f->memory, address, buffer, length));
   WII_CHECK(memcmp(buffer, expected, length) == 0);
}

WII_TEST(ios_es_title_id_and_data_dir_follow_the_running_title)
{
   es_fixture f;
   fixture_init(&f);
   const int32_t fd = open_es(&f);
   WII_CHECK(fd >= 0);

   /* Without a title the guest runs as the System Menu, as before. */
   WII_CHECK(es_call(&f, (uint32_t) fd, ES_GETTITLEID, 0, NULL, BUFFER_B, 8) == 0);
   uint32_t high = 0;
   uint32_t low = 0;
   WII_CHECK(wii_mem_read(&f.memory, BUFFER_B, 4, &high));
   WII_CHECK(wii_mem_read(&f.memory, BUFFER_B + 4u, 4, &low));
   WII_CHECK_U32(high, 1u);
   WII_CHECK_U32(low, 2u);

   wii_ios_set_title(&f.ios, TITLE);
   WII_CHECK(es_call(&f, (uint32_t) fd, ES_GETTITLEID, 0, NULL, BUFFER_B, 8) == 0);
   WII_CHECK(wii_mem_read(&f.memory, BUFFER_B, 4, &high));
   WII_CHECK(wii_mem_read(&f.memory, BUFFER_B + 4u, 4, &low));
   WII_CHECK_U32(high, 0x00010001u);
   WII_CHECK_U32(low, 0x54455354u);

   /* GetDataDir: the title ID as one 8-byte input, a 30-byte path out. */
   WII_CHECK(wii_mem_write(&f.memory, BUFFER_A, 4, 0x00010001u));
   WII_CHECK(wii_mem_write(&f.memory, BUFFER_A + 4u, 4, 0x54455354u));
   put_vector(&f, 0, BUFFER_A, 8);
   put_vector(&f, 1, BUFFER_B, 30);
   WII_CHECK(send_request(&f, CMD_IOCTLV, (uint32_t) fd, ES_GETDATADIR, 1, 1,
                          PHYS(VECTORS)) == 0);
   check_bytes(&f, BUFFER_B, "/title/00010001/54455354/data", 30);

   fixture_free(&f);
}

/* WiiBrew "Ticket": 0x2A4 bytes with the version at 0x1BC, the ticket ID at
 * 0x1D0 and the title at 0x1DC. A view is 0xD8 bytes: the version as 32 bits,
 * then the ticket from its ID on, so the title is at 0x10. */
static void
make_ticket(uint8_t ticket[0x2A4], uint64_t title, uint8_t id)
{
   for (unsigned i = 0; i < 0x2A4u; i++) {
      ticket[i] = (uint8_t) (i * 7u);
   }
   ticket[0x1BC] = 0;
   ticket[0x1D7] = id;
   be32(ticket + 0x1DC, (uint32_t) (title >> 32));
   be32(ticket + 0x1E0, (uint32_t) title);
}

static void
check_view(es_fixture *f, uint32_t at, const uint8_t ticket[0x2A4])
{
   uint8_t view[0xD8];
   WII_CHECK(wii_mem_read_bytes(&f->memory, at, view, sizeof(view)));
   WII_CHECK(view[0] == ticket[0x1BC] && view[1] == 0 && view[2] == 0 && view[3] == 0);
   WII_CHECK(memcmp(view + 4, ticket + 0x1D0, sizeof(view) - 4u) == 0);
}

static int32_t
view_count(es_fixture *f, uint32_t fd, uint64_t title, uint32_t *count)
{
   WII_CHECK(wii_mem_write(&f->memory, BUFFER_A, 4, (uint32_t) (title >> 32)));
   WII_CHECK(wii_mem_write(&f->memory, BUFFER_A + 4u, 4, (uint32_t) title));
   put_vector(f, 0, BUFFER_A, 8);
   put_vector(f, 1, BUFFER_B, 4);
   const int32_t result = send_request(f, CMD_IOCTLV, fd, ES_GETVIEWCNT, 1, 1, PHYS(VECTORS));
   WII_CHECK(wii_mem_read(&f->memory, BUFFER_B, 4, count));
   return result;
}

static int32_t
get_views(es_fixture *f, uint32_t fd, uint64_t title, uint32_t count)
{
   WII_CHECK(wii_mem_write(&f->memory, BUFFER_A, 4, (uint32_t) (title >> 32)));
   WII_CHECK(wii_mem_write(&f->memory, BUFFER_A + 4u, 4, (uint32_t) title));
   WII_CHECK(wii_mem_write(&f->memory, BUFFER_A + 0x20u, 4, count));
   put_vector(f, 0, BUFFER_A, 8);
   put_vector(f, 1, BUFFER_A + 0x20u, 4);
   put_vector(f, 2, BUFFER_B, count * 0xD8u);
   return send_request(f, CMD_IOCTLV, fd, ES_GETVIEWS, 2, 1, PHYS(VECTORS));
}

WII_TEST(ios_es_gives_ticket_views)
{
   es_fixture f;
   uint8_t tickets[2 * 0x2A4];
   uint32_t count = 99;
   fixture_init(&f);
   const uint32_t fd = (uint32_t) open_es(&f);
   make_ticket(tickets, TITLE, 1);
   make_ticket(tickets + 0x2A4, TITLE, 2);
   put_host_file(&f, "/ticket/00010001/54455354.tik", tickets, sizeof(tickets));

   WII_CHECK(view_count(&f, fd, TITLE, &count) == 0);
   WII_CHECK_U32(count, 2u);
   WII_CHECK(get_views(&f, fd, TITLE, 2) == 0);
   check_view(&f, BUFFER_B, tickets);
   check_view(&f, BUFFER_B + 0xD8u, tickets + 0x2A4);
   WII_CHECK(get_views(&f, fd, TITLE, 3) == ES_EINVAL); /* only two */
   WII_CHECK(get_views(&f, fd, TITLE, 0) == ES_EINVAL);

   /* No ticket: none for a title, but every IOS counts as installed. */
   WII_CHECK(view_count(&f, fd, TITLE + 1u, &count) == 0);
   WII_CHECK_U32(count, 0u);
   WII_CHECK(view_count(&f, fd, 0x0000000100000038ull, &count) == 0);
   WII_CHECK_U32(count, 1u);
   WII_CHECK(get_views(&f, fd, 0x0000000100000038ull, 1) == 0);
   WII_CHECK(wii_mem_read(&f.memory, BUFFER_B + 0x14u, 4, &count));
   WII_CHECK_U32(count, 0x38u);
   fixture_free(&f);
}

WII_TEST(ios_es_views_the_ticket_of_a_disc)
{
   es_fixture f;
   uint8_t given[0x2A4];
   uint32_t count = 0;
   fixture_init(&f);
   const uint32_t fd = (uint32_t) open_es(&f);
   put_vector(&f, 1, BUFFER_B, 0xD8);

   /* Nothing given: the running title's, which has none yet. */
   wii_ios_set_title(&f.ios, TITLE);
   put_vector(&f, 0, BUFFER_A, 0);
   WII_CHECK(send_request(&f, CMD_IOCTLV, fd, ES_DIGETVIEW, 1, 1, PHYS(VECTORS)) == ES_EINVAL);
   make_ticket(f.ios.disc_ticket, TITLE, 9);
   f.ios.have_disc_ticket = true;
   WII_CHECK(send_request(&f, CMD_IOCTLV, fd, ES_DIGETVIEW, 1, 1, PHYS(VECTORS)) == 0);
   check_view(&f, BUFFER_B, f.ios.disc_ticket);

   /* A ticket given, as read from a disc. */
   make_ticket(given, TITLE + 5u, 3);
   WII_CHECK(wii_mem_write_bytes(&f.memory, BUFFER_A, given, sizeof(given)));
   put_vector(&f, 0, BUFFER_A, sizeof(given));
   WII_CHECK(send_request(&f, CMD_IOCTLV, fd, ES_DIGETVIEW, 1, 1, PHYS(VECTORS)) == 0);
   check_view(&f, BUFFER_B, given);
   put_vector(&f, 0, BUFFER_A, 0x100);
   WII_CHECK(send_request(&f, CMD_IOCTLV, fd, ES_DIGETVIEW, 1, 1, PHYS(VECTORS)) == ES_EINVAL);

   WII_CHECK(view_count(&f, fd, TITLE, &count) == 0);
   WII_CHECK_U32(count, 1u);
   /* Another title does not have the disc's ticket. */
   wii_ios_set_title(&f.ios, TITLE);
   WII_CHECK(view_count(&f, fd, TITLE, &count) == 0);
   WII_CHECK_U32(count, 0u);
   fixture_free(&f);
}

WII_TEST(ios_es_gives_the_running_titles_tmd_and_no_consumption)
{
   es_fixture f;
   uint32_t value = 0;
   uint8_t tmd[0x1E4 + 2 * 0x24];
   fixture_init(&f);
   install_title(&f);
   const uint32_t fd = (uint32_t) open_es(&f);
   wii_ios_set_title(&f.ios, TITLE);

   WII_CHECK(es_call(&f, fd, ES_DIGETTMDSIZE, 0, NULL, BUFFER_B, 4) == 0);
   WII_CHECK(wii_mem_read(&f.memory, BUFFER_B, 4, &value));
   WII_CHECK_U32(value, sizeof(tmd));
   WII_CHECK(es_call(&f, fd, ES_DIGETTMD, 1, &value, BUFFER_B, value) == 0);
   WII_CHECK(wii_mem_read_bytes(&f.memory, BUFFER_B, tmd, sizeof(tmd)));
   WII_CHECK(tmd[0x18B] == 55u && tmd[0x193] == 0x54u && tmd[0x1DF] == 2u);
   const uint32_t short_size = 0x100;
   WII_CHECK(es_call(&f, fd, ES_DIGETTMD, 1, &short_size, BUFFER_B, short_size) == ES_EINVAL);
   wii_ios_set_title(&f.ios, TITLE + 1u);
   WII_CHECK(es_call(&f, fd, ES_DIGETTMDSIZE, 0, NULL, BUFFER_B, 4) == ES_EINVAL);

   /* No ticket here has a time limit. */
   put_vector(&f, 0, BUFFER_A, 8);
   put_vector(&f, 1, BUFFER_B, 0);
   put_vector(&f, 2, BUFFER_C, 4);
   WII_CHECK(wii_mem_write(&f.memory, BUFFER_C, 4, 77u));
   WII_CHECK(send_request(&f, CMD_IOCTLV, fd, ES_GETCONSUMPTION, 1, 2, PHYS(VECTORS)) == 0);
   WII_CHECK(wii_mem_read(&f.memory, BUFFER_C, 4, &value));
   WII_CHECK_U32(value, 0u);
   fixture_free(&f);
}

typedef struct request_log
{
   uint32_t command;
   uint32_t descriptor;
   int32_t result;
   unsigned count;
} request_log;

static void
log_request(void *ctx, const uint32_t words[8], int32_t result)
{
   request_log *log = ctx;
   log->command = words[0];
   log->descriptor = words[2];
   log->result = result;
   log->count++;
}

WII_TEST(ios_tells_about_each_request)
{
   es_fixture f;
   request_log log = { 0 };
   fixture_init(&f);
   wii_ios_set_request_fn(&f.ios, log_request, &log);
   const int32_t fd = open_es(&f);
   WII_CHECK(log.count == 1 && log.command == CMD_OPEN && log.result == fd);
   WII_CHECK(es_call(&f, (uint32_t) fd, ES_GETDATADIR, 0, NULL, 0, 0) == ES_EINVAL);
   WII_CHECK(log.count == 2 && log.command == CMD_IOCTLV && log.result == ES_EINVAL);
   WII_CHECK_U32(log.descriptor, (uint32_t) fd);
   wii_ios_set_request_fn(&f.ios, NULL, NULL);
   WII_CHECK(send_request(&f, CMD_CLOSE, (uint32_t) fd, 0, 0, 0, 0) == 0);
   WII_CHECK_U32(log.count, 2u);
   fixture_free(&f);
}

WII_TEST(ios_es_reads_normal_and_shared_contents)
{
   es_fixture f;
   fixture_init(&f);
   install_title(&f);
   wii_ios_set_title(&f.ios, TITLE);
   const int32_t fd = open_es(&f);
   WII_CHECK(fd >= 0);

   const uint32_t index0[1] = { 0u };
   const uint32_t index1[1] = { 1u };
   const int32_t normal = es_call(&f, (uint32_t) fd, ES_OPENCONTENT, 1, index0, 0, 0);
   const int32_t shared = es_call(&f, (uint32_t) fd, ES_OPENCONTENT, 1, index1, 0, 0);
   WII_CHECK(normal >= 0);
   WII_CHECK(shared >= 0);
   WII_CHECK(normal != shared);

   WII_CHECK(read_content(&f, (uint32_t) fd, normal, 6) == 6);
   check_bytes(&f, BUFFER_B, "normal\xCC\xCC", 8);
   WII_CHECK(read_content(&f, (uint32_t) fd, shared, sizeof(k_shared)) ==
             (int32_t) sizeof(k_shared));
   check_bytes(&f, BUFFER_B, k_shared, sizeof(k_shared));

   /* Seek from the start, the current position and the end. */
   const uint32_t set[3] = { (uint32_t) normal, 7u, 0u };
   WII_CHECK(es_call(&f, (uint32_t) fd, ES_SEEKCONTENT, 3, set, 0, 0) == 7);
   WII_CHECK(read_content(&f, (uint32_t) fd, normal, 7) == 7);
   check_bytes(&f, BUFFER_B, "content", 7);
   const uint32_t back[3] = { (uint32_t) normal, (uint32_t) -7, 1u };
   WII_CHECK(es_call(&f, (uint32_t) fd, ES_SEEKCONTENT, 3, back, 0, 0) == 7);
   const uint32_t end[3] = { (uint32_t) normal, (uint32_t) -3, 2u };
   WII_CHECK(es_call(&f, (uint32_t) fd, ES_SEEKCONTENT, 3, end, 0, 0) ==
             (int32_t) sizeof(k_normal) - 3);

   const uint32_t close[1] = { (uint32_t) normal };
   WII_CHECK(es_call(&f, (uint32_t) fd, ES_CLOSECONTENT, 1, close, 0, 0) == 0);
   WII_CHECK(read_content(&f, (uint32_t) fd, normal, 4) == ES_EINVAL);
   WII_CHECK(es_call(&f, (uint32_t) fd, ES_CLOSECONTENT, 1, close, 0, 0) == ES_EINVAL);

   /* Closing /dev/es closes its contents too. */
   WII_CHECK(send_request(&f, CMD_CLOSE, (uint32_t) fd, 0, 0, 0, 0) == 0);
   const int32_t again = open_es(&f);
   WII_CHECK(read_content(&f, (uint32_t) again, shared, 4) == ES_EINVAL);

   fixture_free(&f);
}

WII_TEST(ios_es_open_content_errors)
{
   es_fixture f;
   fixture_init(&f);
   const int32_t fd = open_es(&f);
   const uint32_t index0[1] = { 0u };
   const uint32_t index5[1] = { 5u };

   /* The running title is not installed: no TMD. */
   wii_ios_set_title(&f.ios, TITLE);
   WII_CHECK(es_call(&f, (uint32_t) fd, ES_OPENCONTENT, 1, index0, 0, 0) == WII_FS_ENOENT);

   install_title(&f);
   /* An index the TMD does not list. */
   WII_CHECK(es_call(&f, (uint32_t) fd, ES_OPENCONTENT, 1, index5, 0, 0) == ES_EINVAL);
   /* The wrong number of vectors. */
   WII_CHECK(es_call(&f, (uint32_t) fd, ES_OPENCONTENT, 0, NULL, 0, 0) == ES_EINVAL);

   /* A shared content missing from content.map. */
   const uint8_t map[28] = { '0', '0', '0', '0', '0', '0', '0', '0' };
   put_host_file(&f, "/shared1/content.map", map, sizeof(map));
   const uint32_t index1[1] = { 1u };
   WII_CHECK(es_call(&f, (uint32_t) fd, ES_OPENCONTENT, 1, index1, 0, 0) == WII_FS_ENOENT);

   fixture_free(&f);
}

/* The IOS a title runs under is its TMD's system version; the revision is
 * that IOS's own title version when it is installed, else the latest one
 * shipped (IOS55 on a vWii: 5919, WiiBrew "IOS55"). */
WII_TEST(ios_es_title_ios_comes_from_the_tmd)
{
   es_fixture f;
   fixture_init(&f);
   uint32_t number = 0;
   uint16_t revision = 0xFFFFu;

   /* No TMD for the default title (the System Menu) in an empty NAND. */
   WII_CHECK(!wii_ios_title_ios(&f.ios, &number, &revision));

   install_title(&f);
   wii_ios_set_title(&f.ios, TITLE);
   WII_CHECK(wii_ios_title_ios(&f.ios, &number, &revision));
   WII_CHECK_U32(number, 55u);
   WII_CHECK_U32(revision, 5919u);

   uint8_t ios_tmd[0x1E4] = { 0 };
   be32(ios_tmd + 0x18C, 1u);
   be32(ios_tmd + 0x190, 55u);
   be16(ios_tmd + 0x1DC, 0x161Eu); /* title version */
   put_host_file(&f, "/title/00000001/00000037/content/title.tmd", ios_tmd, sizeof(ios_tmd));
   WII_CHECK(wii_ios_title_ios(&f.ios, &number, &revision));
   WII_CHECK_U32(number, 55u);
   WII_CHECK_U32(revision, 0x161Eu);

   fixture_free(&f);
}
