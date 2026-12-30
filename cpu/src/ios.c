/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/ios.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wii/bt_remote.h"
#include "wii/di.h"

#define IPC_REG_PPCMSG  0u
#define IPC_REG_PPCCTRL 1u
#define IPC_REG_ARMMSG  2u
#define IPC_REG_ARMCTRL 3u

#define IPC_CMD_OPEN  1u
#define IPC_CMD_CLOSE 2u
#define IPC_CMD_READ  3u
#define IPC_CMD_WRITE 4u
#define IPC_CMD_SEEK  5u
#define IPC_CMD_IOCTL 6u
#define IPC_CMD_IOCTLV 7u
#define IPC_CMD_REPLY  8u

#define IPC_RESULT_INVALID 0xFFFFFFFCu /* -4 */
#define IPC_RESULT_NOENT   0xFFFFFFFAu /* -6 */
#define IPC_RESULT_ES_INVALID 0xFFFFFC07u /* -1017 */

#define WPAD_WIRE_SIZE 32u

/* USB V0 ioctlv numbers (/dev/usb/oh0 and /dev/usb/oh1 devices). */
#define USBV0_IOCTL_CTRLMSG 0u
#define USBV0_IOCTL_BLKMSG  1u
#define USBV0_IOCTL_INTRMSG 2u

/* Endpoints of the Wii's Bluetooth dongle, as libbte addresses them. */
#define BT_EP_HCI_EVENT 0x81u
#define BT_EP_ACL_IN    0x82u
#define BT_EP_ACL_OUT   0x02u

/* bmRequestType of an HCI command: class request to the device. */
#define BT_HCI_COMMAND_REQUEST_TYPE 0x20u

/* Largest HCI command (3-byte header + 255 parameter bytes) or ACL packet. */
#define BT_TRANSFER_MAX 1024u

/* The GX write-gather pipe, as gx_mmio decodes it. */
#define GATHER_PIPE_BASE 0xCC008000u
#define GATHER_PIPE_SIZE 0x40u

static bool
is_ipc_address(uint32_t address, unsigned *register_index)
{
   if ((address & 3u) != 0) {
      return false;
   }
   if (address >= WII_IPC_BASE && address < WII_IPC_BASE + 0x10u) {
      *register_index = (address - WII_IPC_BASE) / 4u;
      return true;
   }
   if (address >= WII_IPC_ALT_BASE && address < WII_IPC_ALT_BASE + 0x10u) {
      *register_index = (address - WII_IPC_ALT_BASE) / 4u;
      return true;
   }
   return false;
}

/* Wii software stores physical addresses in IPC messages. */
static uint32_t
physical_to_guest(uint32_t address)
{
   if (address >= WII_MEM1_BASE || address >= WII_MEM2_BASE) {
      return address;
   }
   if (address < WII_MEM1_SIZE) {
      return WII_MEM1_BASE + address;
   }
   if (address >= 0x10000000u && address < 0x10000000u + WII_MEM2_SIZE) {
      return WII_MEM2_BASE + (address - 0x10000000u);
   }
   return 0;
}

static bool
read_string(wii_memory *memory, uint32_t address, char *out, size_t capacity)
{
   if (!address || capacity == 0) {
      return false;
   }

   for (size_t i = 0; i + 1 < capacity; i++) {
      uint32_t byte = 0;
      if (!wii_mem_read(memory, address + (uint32_t) i, 1, &byte)) {
         return false;
      }
      out[i] = (char) byte;
      if (byte == 0) {
         return i > 0;
      }
   }
   out[capacity - 1] = '\0';
   return false;
}

/* Complete a request the way IOS does: the result goes to +4, the original
 * command moves to +8 and +0 becomes IPC_CMD_REPLY. libogc's reply handler
 * reads +8 (req_cmd) to translate the request's buffer pointers back from
 * physical to virtual addresses; without it, every buffer the guest frees
 * after an IOCTL/IOCTLV is still physical and its heap leaks. Call it once
 * per request: a second call would see IPC_CMD_REPLY as the command. */
static void
write_request_result(wii_ios *ios, uint32_t request, uint32_t result)
{
   uint32_t command = 0;
   wii_mem_read(ios->memory, request, 4, &command);
   if (ios->request_fn) {
      uint32_t words[8] = { 0 };
      for (unsigned i = 0; i < 8u; i++) {
         wii_mem_read(ios->memory, request + i * 4u, 4, &words[i]);
      }
      ios->request_fn(ios->request_ctx, words, (int32_t) result);
   }
   wii_mem_write(ios->memory, request + 4u, 4, result);
   wii_mem_write(ios->memory, request + 8u, 4, command);
   wii_mem_write(ios->memory, request, 4, IPC_CMD_REPLY);
}

static bool
write_wire_u8(wii_memory *memory, uint32_t address, uint8_t value)
{
   return wii_mem_write(memory, address, 1, value);
}

static bool
write_wire_u16(wii_memory *memory, uint32_t address, uint16_t value)
{
   return wii_mem_write(memory, address, 2, value);
}

static bool
write_wire_u32(wii_memory *memory, uint32_t address, uint32_t value)
{
   return wii_mem_write(memory, address, 4, value);
}

/* Internal vIOS probe wire format. Keep this in sync with the IOS test and
 * the guest fixture; it is deliberately separate from the retail WPAD ABI. */
static bool
write_wpad_wire(wii_ios *ios, uint32_t output, const wii_wpad_report *report)
{
   return write_wire_u32(ios->memory, output + 0u, report->buttons) &&
          write_wire_u16(ios->memory, output + 4u,
                         (uint16_t) report->accel[0]) &&
          write_wire_u16(ios->memory, output + 6u,
                         (uint16_t) report->accel[1]) &&
          write_wire_u16(ios->memory, output + 8u,
                         (uint16_t) report->accel[2]) &&
          write_wire_u16(ios->memory, output + 10u,
                         (uint16_t) report->ir[0]) &&
          write_wire_u16(ios->memory, output + 12u,
                         (uint16_t) report->ir[1]) &&
          write_wire_u16(ios->memory, output + 14u,
                         (uint16_t) report->extension_buttons) &&
          write_wire_u8(ios->memory, output + 16u,
                        report->connected ? 1u : 0u) &&
          write_wire_u8(ios->memory, output + 17u,
                        report->ir_valid ? 1u : 0u) &&
          write_wire_u8(ios->memory, output + 18u,
                        (uint8_t) report->extension) &&
          write_wire_u8(ios->memory, output + 19u,
                        (uint8_t) report->battery) &&
          write_wire_u32(ios->memory, output + 20u, report->sequence) &&
          write_wire_u32(ios->memory, output + 24u, report->buttons_down) &&
          write_wire_u32(ios->memory, output + 28u, report->buttons_up);
}

/* Write only the result word of a request whose reply is deferred. */
static void
write_deferred_result(wii_ios *ios, uint32_t request_physical, uint32_t result)
{
   const uint32_t request = physical_to_guest(request_physical);
   if (request) {
      write_request_result(ios, request, result);
   }
}

/* Queue a completed request for publication by wii_ios_tick, `extra` ticks
 * later than most. The queue is in the order the replies are due in: one that
 * takes long does not hold up those after it. */
static void
queue_reply_after(wii_ios *ios, uint32_t request_physical, uint64_t extra)
{
   if (ios->reply_count == WII_IOS_REPLY_QUEUE) {
      ios->reply_overflow++;
      return;
   }
   const uint64_t due = ios->tb ? *ios->tb + WII_IOS_REPLY_LATENCY + extra : 0u;
   unsigned place = ios->reply_count++;
   for (; place > 0; place--) {
      const unsigned before = (ios->reply_head + place - 1u) % WII_IOS_REPLY_QUEUE;
      if (ios->reply_due[before] <= due) {
         break;
      }
      const unsigned after = (before + 1u) % WII_IOS_REPLY_QUEUE;
      ios->replies[after] = ios->replies[before];
      ios->reply_due[after] = ios->reply_due[before];
   }
   const unsigned slot = (ios->reply_head + place) % WII_IOS_REPLY_QUEUE;
   ios->replies[slot] = request_physical;
   ios->reply_due[slot] = due;
}

static void
queue_reply(wii_ios *ios, uint32_t request_physical)
{
   queue_reply_after(ios, request_physical, 0);
}

/* Move queued controller packets into waiting reads, oldest first. */
static void
service_endpoint(wii_ios *ios, wii_ios_usb_endpoint *endpoint, wii_bt_queue *queue)
{
   while (endpoint->count > 0 && queue->count > 0) {
      const wii_ios_usb_read read = endpoint->reads[0];
      uint8_t packet[WII_BT_ACL_MAX];
      size_t length = 0;

      memmove(&endpoint->reads[0], &endpoint->reads[1],
              (endpoint->count - 1u) * sizeof(endpoint->reads[0]));
      endpoint->count--;

      wii_bt_pop(queue, packet, read.capacity < sizeof(packet) ? read.capacity
                                                                : sizeof(packet),
                 &length);
      if (wii_mem_write_bytes(ios->memory, read.buffer, packet, length)) {
         write_deferred_result(ios, read.request, (uint32_t) length);
      } else {
         write_deferred_result(ios, read.request, IPC_RESULT_INVALID);
      }
      queue_reply(ios, read.request);
   }
}

static void
service_bt(wii_ios *ios)
{
   if (ios->bt && ios->bt_fd >= 0) {
      if (ios->wpad) {
         wii_bt_remote_update(ios->bt, ios->bt->remote, ios->wpad);
      }
      service_endpoint(ios, &ios->bt_event_reads, &ios->bt->events);
      service_endpoint(ios, &ios->bt_acl_reads, &ios->bt->acl_in);
   }
}

/* ---- /dev/stm --------------------------------------------------------- */

#define STM_EVENTHOOK  0x1000u
#define STM_RELEASE_EH 0x3002u

/* Complete the waiting event hook with @p result and @p event. */
static bool
stm_complete_hook(wii_ios *ios, uint32_t result, uint32_t event)
{
   if (!ios->stm_hook_request) {
      return false;
   }
   if (result == 0 && ios->stm_hook_output_length >= 4u) {
      (void) wii_mem_write(ios->memory, ios->stm_hook_output, 4, event);
   }
   write_deferred_result(ios, ios->stm_hook_request, result);
   queue_reply(ios, ios->stm_hook_request);
   ios->stm_hook_request = 0;
   return true;
}

/* An STM ioctl. Returns true when the request completed now, false when it
 * waits for an event. */
static bool
stm_ioctl(wii_ios *ios, uint32_t request, uint32_t fd, uint32_t ioctl, uint32_t output,
          uint32_t output_length)
{
   if (fd == (uint32_t) ios->stm_eventhook_fd) {
      if (ioctl != STM_EVENTHOOK || ios->stm_hook_request) {
         write_request_result(ios, request, IPC_RESULT_INVALID);
         return true;
      }
      ios->stm_hook_request = ios->ppcmsg;
      ios->stm_hook_output = output;
      ios->stm_hook_output_length = output_length;
      return false;
   }

   if (ioctl == STM_RELEASE_EH) {
      /* The hook returns with event 0; the SDK unregisters it this way. */
      write_request_result(ios, request,
                           stm_complete_hook(ios, 0, 0) ? 0u : IPC_RESULT_NOENT);
      return true;
   }
   /* Idle, shutdown, hot reset, LEDs and dimming: nothing to model yet. */
   write_request_result(ios, request, 0);
   return true;
}

bool
wii_ios_stm_event(wii_ios *ios, uint32_t event)
{
   if (ios) {
      wii_ios_tick_touch(ios);
   }
   return ios && stm_complete_hook(ios, 0, event);
}

/* Fail every read still waiting on an endpoint, e.g. when the device closes. */
static void
cancel_endpoint(wii_ios *ios, wii_ios_usb_endpoint *endpoint)
{
   for (unsigned i = 0; i < endpoint->count; i++) {
      write_deferred_result(ios, endpoint->reads[i].request, IPC_RESULT_INVALID);
      queue_reply(ios, endpoint->reads[i].request);
   }
   endpoint->count = 0;
}

static bool
read_vector(wii_memory *memory, uint32_t address, uint32_t *data, uint32_t *length)
{
   return wii_mem_read(memory, address, 4, data) &&
          wii_mem_read(memory, address + 4u, 4, length);
}

/* Resolve ioctlv vector `index` to a mapped guest buffer. */
static bool
read_mapped_vector(wii_memory *memory, uint32_t vectors, uint32_t index,
                   uint32_t *guest, uint32_t *length)
{
   uint32_t data = 0;
   if (!read_vector(memory, vectors + index * 8u, &data, length)) {
      return false;
   }
   *guest = physical_to_guest(data);
   return *guest != 0 && wii_mem_is_mapped(memory, *guest, *length);
}

/* ---- /dev/fs and NAND files ------------------------------------------- *
 *
 * Layouts follow libogc isfs.c (the caller) and Dolphin's Core/IOS/FS
 * (FileSystemProxy.cpp). An IOS FS result is returned as the request result,
 * so the handlers return int32_t and the caller writes it.
 */

/* /dev/fs ioctl numbers (libogc isfs.c ISFS_IOCTL_*). */
#define FS_IOCTL_FORMAT          1u
#define FS_IOCTL_GETSTATS        2u
#define FS_IOCTL_CREATEDIR       3u
#define FS_IOCTLV_READDIR        4u
#define FS_IOCTL_SETATTR         5u
#define FS_IOCTL_GETATTR         6u
#define FS_IOCTL_DELETE          7u
#define FS_IOCTL_RENAME          8u
#define FS_IOCTL_CREATEFILE      9u
#define FS_IOCTL_SETFILEVERCTRL 10u
#define FS_IOCTL_GETFILESTATS   11u
#define FS_IOCTLV_GETUSAGE      12u
#define FS_IOCTL_SHUTDOWN       13u

/* ISFS attribute block (libogc struct isfs_cb fsattr, Dolphin ISFSParams):
 * u32 owner, u16 group, char path[64], owner/group/other permission bytes,
 * attribute byte. libogc pads it to 0x4C; IOS uses the first 0x4A bytes. */
#define FS_ATTR_OWNER       0u
#define FS_ATTR_GROUP       4u
#define FS_ATTR_PATH        6u
#define FS_ATTR_OWNER_PERM 70u
#define FS_ATTR_GROUP_PERM 71u
#define FS_ATTR_OTHER_PERM 72u
#define FS_ATTR_ATTRIBUTES 73u
#define FS_ATTR_SIZE     0x4Au

/* GetStats returns seven words; GetFileStats returns size and position. */
#define FS_STATS_SIZE     0x1Cu
#define FS_FILESTATS_SIZE 8u
/* Rename takes two 64-byte paths back to back. */
#define FS_RENAME_SIZE    (2u * WII_NAND_PATH_MAX)

/* Bytes moved between guest memory and the host file per step. */
#define FS_TRANSFER_CHUNK 2048u

static wii_ios_fs_handle *
find_fs_handle(wii_ios *ios, uint32_t fd)
{
   if (!ios->nand) {
      return NULL;
   }
   for (unsigned i = 0; i < WII_IOS_FS_HANDLES; i++) {
      if (ios->fs_handles[i].kind != WII_IOS_FS_FREE && ios->fs_handles[i].fd == fd) {
         return &ios->fs_handles[i];
      }
   }
   return NULL;
}

static wii_ios_fs_handle *
free_fs_handle(wii_ios *ios)
{
   for (unsigned i = 0; i < WII_IOS_FS_HANDLES; i++) {
      if (ios->fs_handles[i].kind == WII_IOS_FS_FREE) {
         return &ios->fs_handles[i];
      }
   }
   return NULL;
}

/* Copy a NUL-terminated path from a guest buffer of @p length bytes. IOS
 * paths are at most 63 characters; an unterminated path is invalid. */
static int32_t
read_guest_path(wii_ios *ios, uint32_t guest, uint32_t length, char *path)
{
   const uint32_t limit = length < WII_NAND_PATH_MAX ? length : WII_NAND_PATH_MAX;
   uint8_t bytes[WII_NAND_PATH_MAX];

   if (!guest || limit == 0 || !wii_mem_read_bytes(ios->memory, guest, bytes, limit)) {
      return WII_FS_EINVAL;
   }
   const uint8_t *end = memchr(bytes, 0, limit);
   if (!end) {
      return WII_FS_EINVAL;
   }
   memcpy(path, bytes, (size_t) (end - bytes) + 1u);
   return WII_FS_OK;
}

/* Translate an ioctl buffer and check that @p need bytes of it are mapped. */
static uint32_t
fs_buffer(wii_ios *ios, uint32_t physical, uint32_t length, uint32_t need)
{
   const uint32_t guest = physical_to_guest(physical);
   if (!guest || length < need || !wii_mem_is_mapped(ios->memory, guest, need)) {
      return 0;
   }
   return guest;
}

/* Parse an attribute block: path and attributes. */
static int32_t
read_fs_attr(wii_ios *ios, uint32_t guest, char *path, wii_nand_attr *attr)
{
   uint32_t owner = 0;
   uint32_t group = 0;
   uint32_t owner_perm = 0;
   uint32_t group_perm = 0;
   uint32_t other_perm = 0;
   uint32_t attributes = 0;

   if (!wii_mem_read(ios->memory, guest + FS_ATTR_OWNER, 4, &owner) ||
       !wii_mem_read(ios->memory, guest + FS_ATTR_GROUP, 2, &group) ||
       !wii_mem_read(ios->memory, guest + FS_ATTR_OWNER_PERM, 1, &owner_perm) ||
       !wii_mem_read(ios->memory, guest + FS_ATTR_GROUP_PERM, 1, &group_perm) ||
       !wii_mem_read(ios->memory, guest + FS_ATTR_OTHER_PERM, 1, &other_perm) ||
       !wii_mem_read(ios->memory, guest + FS_ATTR_ATTRIBUTES, 1, &attributes)) {
      return WII_FS_EINVAL;
   }
   attr->owner_id = owner;
   attr->group_id = (uint16_t) group;
   attr->owner_perm = (uint8_t) owner_perm;
   attr->group_perm = (uint8_t) group_perm;
   attr->other_perm = (uint8_t) other_perm;
   attr->attributes = (uint8_t) attributes;
   return read_guest_path(ios, guest + FS_ATTR_PATH, WII_NAND_PATH_MAX, path);
}

static int32_t
write_fs_attr(wii_ios *ios, uint32_t guest, const char *path, const wii_nand_attr *attr)
{
   uint8_t path_bytes[WII_NAND_PATH_MAX];

   memset(path_bytes, 0, sizeof(path_bytes));
   memcpy(path_bytes, path, strlen(path) + 1u);
   const bool written =
      wii_mem_write(ios->memory, guest + FS_ATTR_OWNER, 4, attr->owner_id) &&
      wii_mem_write(ios->memory, guest + FS_ATTR_GROUP, 2, attr->group_id) &&
      wii_mem_write_bytes(ios->memory, guest + FS_ATTR_PATH, path_bytes,
                          sizeof(path_bytes)) &&
      wii_mem_write(ios->memory, guest + FS_ATTR_OWNER_PERM, 1, attr->owner_perm) &&
      wii_mem_write(ios->memory, guest + FS_ATTR_GROUP_PERM, 1, attr->group_perm) &&
      wii_mem_write(ios->memory, guest + FS_ATTR_OTHER_PERM, 1, attr->other_perm) &&
      wii_mem_write(ios->memory, guest + FS_ATTR_ATTRIBUTES, 1, attr->attributes);
   return written ? WII_FS_OK : WII_FS_EINVAL;
}

static int32_t
fs_get_stats(wii_ios *ios, uint32_t output)
{
   wii_nand_stats stats;
   const int32_t result = wii_nand_get_stats(ios->nand, &stats);
   if (result != WII_FS_OK) {
      return result;
   }
   const uint32_t words[7] = {
      stats.cluster_size, stats.free_clusters, stats.used_clusters, stats.bad_clusters,
      stats.reserved_clusters, stats.free_inodes, stats.used_inodes,
   };
   for (unsigned i = 0; i < 7; i++) {
      if (!wii_mem_write(ios->memory, output + i * 4u, 4, words[i])) {
         return WII_FS_EINVAL;
      }
   }
   return WII_FS_OK;
}

/* An ioctl on /dev/fs. Buffers are physical addresses. */
static int32_t
fs_device_ioctl(wii_ios *ios, uint32_t ioctl, uint32_t input, uint32_t input_length,
                uint32_t output, uint32_t output_length)
{
   char path[WII_NAND_PATH_MAX];
   char path_new[WII_NAND_PATH_MAX];
   wii_nand_attr attr;
   uint32_t guest = 0;
   int32_t result = WII_FS_OK;

   switch (ioctl) {
   case FS_IOCTL_FORMAT:
      /* Only the system menu (uid 0) may format; refuse everyone. */
      return WII_FS_EACCESS;
   case FS_IOCTL_GETSTATS:
      guest = fs_buffer(ios, output, output_length, FS_STATS_SIZE);
      return guest ? fs_get_stats(ios, guest) : WII_FS_EINVAL;
   case FS_IOCTL_CREATEDIR:
   case FS_IOCTL_CREATEFILE:
   case FS_IOCTL_SETATTR:
      guest = fs_buffer(ios, input, input_length, FS_ATTR_SIZE);
      if (!guest) {
         return WII_FS_EINVAL;
      }
      result = read_fs_attr(ios, guest, path, &attr);
      if (result != WII_FS_OK) {
         return result;
      }
      if (ioctl == FS_IOCTL_CREATEDIR) {
         return wii_nand_create_dir(ios->nand, path, &attr);
      }
      if (ioctl == FS_IOCTL_CREATEFILE) {
         return wii_nand_create_file(ios->nand, path, &attr);
      }
      return wii_nand_set_attr(ios->nand, path, &attr);
   case FS_IOCTL_GETATTR: {
      const uint32_t in = fs_buffer(ios, input, input_length, 1);
      guest = fs_buffer(ios, output, output_length, FS_ATTR_SIZE);
      if (!in || !guest) {
         return WII_FS_EINVAL;
      }
      result = read_guest_path(ios, in, input_length, path);
      if (result == WII_FS_OK) {
         result = wii_nand_get_attr(ios->nand, path, &attr);
      }
      return result == WII_FS_OK ? write_fs_attr(ios, guest, path, &attr) : result;
   }
   case FS_IOCTL_DELETE:
      guest = fs_buffer(ios, input, input_length, 1);
      if (!guest) {
         return WII_FS_EINVAL;
      }
      result = read_guest_path(ios, guest, input_length, path);
      return result == WII_FS_OK ? wii_nand_delete(ios->nand, path) : result;
   case FS_IOCTL_RENAME:
      guest = fs_buffer(ios, input, input_length, FS_RENAME_SIZE);
      if (!guest) {
         return WII_FS_EINVAL;
      }
      result = read_guest_path(ios, guest, WII_NAND_PATH_MAX, path);
      if (result == WII_FS_OK) {
         result = read_guest_path(ios, guest + WII_NAND_PATH_MAX, WII_NAND_PATH_MAX,
                                  path_new);
      }
      return result == WII_FS_OK ? wii_nand_rename(ios->nand, path, path_new) : result;
   case FS_IOCTL_SETFILEVERCTRL:
      /* Obsolete in retail IOS; accepted and ignored. */
      return WII_FS_OK;
   case FS_IOCTL_SHUTDOWN:
      /* Nothing is cached: every write is already on the host. */
      return WII_FS_OK;
   default:
      return WII_FS_EINVAL;
   }
}

/* GetFileStats on a file descriptor. */
static int32_t
fs_file_ioctl(wii_ios *ios, const wii_ios_fs_handle *handle, uint32_t ioctl,
              uint32_t output, uint32_t output_length)
{
   uint32_t size = 0;
   uint32_t position = 0;

   if (ioctl != FS_IOCTL_GETFILESTATS) {
      return WII_FS_EINVAL;
   }
   const uint32_t guest = fs_buffer(ios, output, output_length, FS_FILESTATS_SIZE);
   if (!guest) {
      return WII_FS_EINVAL;
   }
   const int32_t result = wii_nand_file_stats(ios->nand, handle->file, &size, &position);
   if (result != WII_FS_OK) {
      return result;
   }
   if (!wii_mem_write(ios->memory, guest, 4, size) ||
       !wii_mem_write(ios->memory, guest + 4u, 4, position)) {
      return WII_FS_EINVAL;
   }
   return WII_FS_OK;
}

/* Writes ReadDir names into guest memory, packed and NUL-terminated. */
typedef struct guest_names
{
   wii_memory *memory;
   uint32_t address;
   uint32_t capacity;
   uint32_t used;
} guest_names;

static bool
write_guest_name(void *ctx, const char *name)
{
   guest_names *names = ctx;
   const uint32_t length = (uint32_t) strlen(name) + 1u;
   if (names->used + length > names->capacity ||
       !wii_mem_write_bytes(names->memory, names->address + names->used, name, length)) {
      return false;
   }
   names->used += length;
   return true;
}

/* ReadDir: 1 in (path) + 1 out (count), or 2 in (path, max count) + 2 out
 * (names, count). */
static int32_t
fs_read_dir(wii_ios *ios, uint32_t count_in, uint32_t count_io, uint32_t vectors)
{
   char path[WII_NAND_PATH_MAX];
   uint32_t path_guest = 0;
   uint32_t path_length = 0;
   uint32_t count_guest = 0;
   uint32_t count_length = 0;
   uint32_t count = 0;
   int32_t result = WII_FS_OK;

   if (!((count_in == 1 && count_io == 1) || (count_in == 2 && count_io == 2)) ||
       !read_mapped_vector(ios->memory, vectors, 0, &path_guest, &path_length) ||
       !read_mapped_vector(ios->memory, vectors, count_in + count_io - 1u, &count_guest,
                           &count_length) ||
       count_length < 4) {
      return WII_FS_EINVAL;
   }
   result = read_guest_path(ios, path_guest, path_length, path);
   if (result != WII_FS_OK) {
      return result;
   }

   if (count_in == 1) {
      result = wii_nand_list_dir(ios->nand, path, 0, NULL, NULL, &count);
   } else {
      uint32_t max_guest = 0;
      uint32_t max_length = 0;
      uint32_t max_count = 0;
      guest_names names = { ios->memory, 0, 0, 0 };
      if (!read_mapped_vector(ios->memory, vectors, 1, &max_guest, &max_length) ||
          max_length < 4 || !wii_mem_read(ios->memory, max_guest, 4, &max_count) ||
          !read_mapped_vector(ios->memory, vectors, 2, &names.address, &names.capacity)) {
         return WII_FS_EINVAL;
      }
      result = wii_nand_list_dir(ios->nand, path, max_count, write_guest_name, &names,
                                 &count);
   }
   if (result != WII_FS_OK) {
      return result;
   }
   return wii_mem_write(ios->memory, count_guest, 4, count) ? WII_FS_OK : WII_FS_EINVAL;
}

/* GetUsage: 1 in (path) + 2 out (clusters, inodes). */
static int32_t
fs_get_usage(wii_ios *ios, uint32_t count_in, uint32_t count_io, uint32_t vectors)
{
   char path[WII_NAND_PATH_MAX];
   uint32_t path_guest = 0;
   uint32_t path_length = 0;
   uint32_t clusters_guest = 0;
   uint32_t clusters_length = 0;
   uint32_t inodes_guest = 0;
   uint32_t inodes_length = 0;
   uint32_t clusters = 0;
   uint32_t inodes = 0;

   if (count_in != 1 || count_io != 2 ||
       !read_mapped_vector(ios->memory, vectors, 0, &path_guest, &path_length) ||
       !read_mapped_vector(ios->memory, vectors, 1, &clusters_guest, &clusters_length) ||
       !read_mapped_vector(ios->memory, vectors, 2, &inodes_guest, &inodes_length) ||
       clusters_length < 4 || inodes_length < 4) {
      return WII_FS_EINVAL;
   }
   int32_t result = read_guest_path(ios, path_guest, path_length, path);
   if (result == WII_FS_OK) {
      result = wii_nand_get_usage(ios->nand, path, &clusters, &inodes);
   }
   if (result != WII_FS_OK) {
      return result;
   }
   if (!wii_mem_write(ios->memory, clusters_guest, 4, clusters) ||
       !wii_mem_write(ios->memory, inodes_guest, 4, inodes)) {
      return WII_FS_EINVAL;
   }
   return WII_FS_OK;
}

static int32_t
fs_device_ioctlv(wii_ios *ios, uint32_t ioctl, uint32_t count_in, uint32_t count_io,
                 uint32_t vectors)
{
   switch (ioctl) {
   case FS_IOCTLV_READDIR:
      return fs_read_dir(ios, count_in, count_io, vectors);
   case FS_IOCTLV_GETUSAGE:
      return fs_get_usage(ios, count_in, count_io, vectors);
   default:
      return WII_FS_EINVAL;
   }
}

/* IOS_Open of /dev/fs or a NAND path, once a NAND is attached. */
static int32_t
fs_open(wii_ios *ios, const char *path, uint32_t mode)
{
   wii_ios_fs_handle *handle = free_fs_handle(ios);
   if (!handle) {
      return WII_FS_EFDEXHAUSTED;
   }
   if (strcmp(path, "/dev/fs") == 0) {
      handle->kind = WII_IOS_FS_DEVICE;
      handle->file = -1;
   } else {
      int file = -1;
      const int32_t result = wii_nand_open(ios->nand, path, mode, &file);
      if (result != WII_FS_OK) {
         return result;
      }
      handle->kind = WII_IOS_FS_FILE;
      handle->file = file;
   }
   handle->fd = (uint32_t) ios->next_fd++;
   return (int32_t) handle->fd;
}

/* An error means that what was written could not be kept. */
static int32_t
fs_close(wii_ios *ios, wii_ios_fs_handle *handle)
{
   int32_t result = WII_FS_OK;
   if (handle->kind == WII_IOS_FS_FILE) {
      result = wii_nand_close(ios->nand, handle->file);
   }
   memset(handle, 0, sizeof(*handle));
   return result;
}

/* IOS_Read / IOS_Write on a NAND file: +12 buffer (physical), +16 length.
 * Data moves in chunks so no host buffer of the guest's size is needed. */
static int32_t
fs_transfer(wii_ios *ios, const wii_ios_fs_handle *handle, uint32_t request, bool write)
{
   uint32_t buffer = 0;
   uint32_t length = 0;
   uint8_t chunk[FS_TRANSFER_CHUNK];

   if (!wii_mem_read(ios->memory, request + 12u, 4, &buffer) ||
       !wii_mem_read(ios->memory, request + 16u, 4, &length) || length > INT32_MAX) {
      return WII_FS_EINVAL;
   }
   const uint32_t guest = physical_to_guest(buffer);
   if (length > 0 && (!guest || !wii_mem_is_mapped(ios->memory, guest, length))) {
      return WII_FS_EINVAL;
   }

   uint32_t done = 0;
   while (done < length) {
      const uint32_t step = length - done < sizeof(chunk) ? length - done
                                                          : (uint32_t) sizeof(chunk);
      int32_t moved = 0;
      if (write) {
         if (!wii_mem_read_bytes(ios->memory, guest + done, chunk, step)) {
            return WII_FS_EINVAL;
         }
         moved = wii_nand_write(ios->nand, handle->file, chunk, step);
      } else {
         moved = wii_nand_read(ios->nand, handle->file, chunk, step);
         if (moved > 0 &&
             !wii_mem_write_bytes(ios->memory, guest + done, chunk, (size_t) moved)) {
            return WII_FS_EINVAL;
         }
      }
      if (moved < 0) {
         /* An error after some data was moved reports the partial count. */
         return done > 0 ? (int32_t) done : moved;
      }
      done += (uint32_t) moved;
      if ((uint32_t) moved < step) {
         break;
      }
   }
   return (int32_t) done;
}

/* IOS_Seek on a NAND file: +12 offset, +16 whence. */
static int32_t
fs_seek(wii_ios *ios, const wii_ios_fs_handle *handle, uint32_t request)
{
   uint32_t offset = 0;
   uint32_t whence = 0;

   if (!wii_mem_read(ios->memory, request + 12u, 4, &offset) ||
       !wii_mem_read(ios->memory, request + 16u, 4, &whence)) {
      return WII_FS_EINVAL;
   }
   return wii_nand_seek(ios->nand, handle->file, (int32_t) offset, whence);
}

/* IOS_Read, IOS_Write and IOS_Seek. Only NAND files support them here. */
static void
handle_file_command(wii_ios *ios, uint32_t request, uint32_t command)
{
   uint32_t fd = 0;
   const wii_ios_fs_handle *handle = NULL;

   if (wii_mem_read(ios->memory, request + 8u, 4, &fd)) {
      handle = find_fs_handle(ios, fd);
   }
   if (!handle || handle->kind != WII_IOS_FS_FILE) {
      write_request_result(ios, request, IPC_RESULT_INVALID);
      return;
   }

   int32_t result = WII_FS_EINVAL;
   if (command == IPC_CMD_READ) {
      result = fs_transfer(ios, handle, request, false);
   } else if (command == IPC_CMD_WRITE) {
      result = fs_transfer(ios, handle, request, true);
   } else {
      result = fs_seek(ios, handle, request);
   }
   write_request_result(ios, request, (uint32_t) result);
}

/* Read the two parameter words of a DI command block: the transfer length
 * (or command parameter) at +4 and the position at +8. */
static uint32_t
di_parameters(wii_ios *ios, uint32_t input, uint32_t input_length,
              uint32_t *parameter, uint32_t *position)
{
   const uint32_t guest = physical_to_guest(input);

   if (input_length != WII_DI_COMMAND_SIZE) {
      return WII_DI_SECURITY_ERROR;
   }
   if (!guest ||
       !wii_mem_read(ios->memory, guest + 4u, 4, parameter) ||
       !wii_mem_read(ios->memory, guest + 8u, 4, position)) {
      return WII_DI_SECURITY_ERROR;
   }
   return WII_DI_SUCCESS;
}

/* Write one big-endian word to an ioctl output buffer. */
static uint32_t
di_write_word(wii_ios *ios, uint32_t output, uint32_t output_length, uint32_t value)
{
   const uint32_t guest = physical_to_guest(output);

   if (output_length < 4u || !guest ||
       !wii_mem_is_mapped(ios->memory, guest, 4)) {
      return WII_DI_SECURITY_ERROR;
   }
   return wii_mem_write(ios->memory, guest, 4, value) ? WII_DI_SUCCESS
                                                      : WII_DI_SECURITY_ERROR;
}

/* Read in parts: a game loads many megabytes with one command. */
#define DI_PART 0x10000u

/* Copy from the open partition, or from the image as it is, to an ioctl
 * output buffer. */
static bool
di_copy(wii_ios *ios, bool partition, uint64_t offset, uint32_t length, uint32_t guest)
{
   uint8_t *buffer = length != 0 ? malloc(length < DI_PART ? length : DI_PART) : NULL;
   bool ok = buffer != NULL || length == 0;
   for (uint32_t done = 0; ok && done < length;) {
      const uint32_t now = length - done < DI_PART ? length - done : DI_PART;
      ok = (partition ? wii_disc_partition_read(&ios->di->partition, offset + done, buffer, now)
                      : wii_di_read(ios->di, offset + done, buffer, now)) &&
           wii_mem_write_bytes(ios->memory, guest + done, buffer, now);
      done += now;
   }
   free(buffer);
   ios->request_ticks = WII_DI_READ_START + (uint64_t) length * WII_VI_TB_HZ / WII_DI_READ_RATE;
   return ok;
}

/* Copy an image region into an ioctl output buffer. A short output buffer is
 * a timed-out DMA transfer, as on hardware; a short image read is too. */
static uint32_t
di_transfer(wii_ios *ios, wii_di *di, uint32_t position, uint32_t length,
            uint32_t output, uint32_t output_length)
{
   const uint64_t offset = (uint64_t) position * 4u;
   const uint32_t guest = physical_to_guest(output);

   if (output_length < length) {
      return WII_DI_READ_TIMED_OUT;
   }
   if (length != 0 && (!guest || !wii_mem_is_mapped(ios->memory, guest, length))) {
      return WII_DI_BAD_ARGUMENT;
   }
   if (!di_copy(ios, false, offset, length, guest)) {
      return WII_DI_READ_TIMED_OUT;
   }
   di->last_length = length;
   return WII_DI_SUCCESS;
}

/* The drive refuses, and RequestError says why. */
static uint32_t
di_error(wii_ios *ios, uint32_t error)
{
   ios->di->last_error = error;
   return WII_DI_DRIVE_ERROR;
}

/* Read decrypted data from the open partition. */
static uint32_t
di_read(wii_ios *ios, uint32_t position, uint32_t length, uint32_t output,
        uint32_t output_length)
{
   const uint64_t offset = (uint64_t) position * 4u;
   const uint32_t guest = physical_to_guest(output);
   wii_di *di = ios->di;

   if (!di->open || output_length < length) {
      return WII_DI_SECURITY_ERROR;
   }
   if (length != 0 && (!guest || !wii_mem_is_mapped(ios->memory, guest, length))) {
      return WII_DI_BAD_ARGUMENT;
   }
   di->last_length = position; /* IOS's own mistake */
   if (offset > di->partition.size || length > di->partition.size - offset) {
      return di_error(ios, WII_DI_ERROR_RANGE);
   }
   return di_copy(ios, true, offset, length, guest) ? WII_DI_SUCCESS
                                                    : di_error(ios, WII_DI_ERROR_READ);
}

/* Read what is not encrypted. Besides the system area, newer versions of IOS
 * let a game read just past the end of a disc with one layer and of one with
 * two, where a drive gives an error and a copy's may not. */
static uint32_t
di_unencrypted_read(wii_ios *ios, uint32_t position, uint32_t length, uint32_t output,
                    uint32_t output_length)
{
   static const uint32_t past[] = { 0x460A0000u, 0x7ED40000u };
   const uint64_t offset = (uint64_t) position * 4u;

   for (unsigned i = 0; i < sizeof(past) / sizeof(past[0]); i++) {
      if (position >= past[i] && position - past[i] <= 8u &&
          length / 4u <= 8u - (position - past[i])) {
         return offset + length > ios->di->disc.size
                   ? di_error(ios, WII_DI_ERROR_RANGE)
                   : di_transfer(ios, ios->di, position, length, output, output_length);
      }
   }
   if (offset > WII_DI_SYSTEM_AREA_SIZE ||
       (uint64_t) length > WII_DI_SYSTEM_AREA_SIZE - offset) {
      return WII_DI_SECURITY_ERROR;
   }
   return di_transfer(ios, ios->di, position, length, output, output_length);
}

/* Inquiry: the drive's revision level (u16), device code (u16) and release
 * date (u32), zero-padded to 0x20 bytes. The values are a real Wii's drive,
 * as recorded in Dolphin's DI device. The drive answers without a disc. */
static uint32_t
di_inquiry(wii_ios *ios, uint32_t output, uint32_t output_length)
{
   static const uint8_t reply[WII_DI_DISK_ID_SIZE] = { 0x00, 0x00, 0x00, 0x02,
                                                       0x20, 0x06, 0x05, 0x26 };
   const uint32_t guest = physical_to_guest(output);

   if (output_length < sizeof(reply)) {
      return WII_DI_READ_TIMED_OUT;
   }
   if (!guest || !wii_mem_is_mapped(ios->memory, guest, sizeof(reply))) {
      return WII_DI_BAD_ARGUMENT;
   }
   return wii_mem_write_bytes(ios->memory, guest, reply, sizeof(reply))
             ? WII_DI_SUCCESS
             : WII_DI_READ_TIMED_OUT;
}

/* `/dev/di` ioctl: a 0x20-byte command block in, a result code out. */
static uint32_t
di_ioctl(wii_ios *ios, uint32_t ioctl, uint32_t input, uint32_t input_length,
         uint32_t output, uint32_t output_length)
{
   uint32_t parameter = 0;
   uint32_t position = 0;

   const uint32_t decoded =
      di_parameters(ios, input, input_length, &parameter, &position);
   if (decoded != WII_DI_SUCCESS) {
      return decoded;
   }

   switch (ioctl) {
   case WII_DI_INQUIRY:
      return di_inquiry(ios, output, output_length);
   case WII_DI_READ_DISK_ID: {
      const uint32_t guest = physical_to_guest(output);
      uint8_t id[WII_DI_DISK_ID_SIZE];

      if (output_length < WII_DI_DISK_ID_SIZE) {
         return WII_DI_READ_TIMED_OUT;
      }
      if (!guest || !wii_mem_is_mapped(ios->memory, guest, sizeof(id))) {
         return WII_DI_BAD_ARGUMENT;
      }
      if (!wii_di_read(ios->di, 0, id, sizeof(id))) {
         return WII_DI_READ_TIMED_OUT;
      }
      if (!wii_mem_write_bytes(ios->memory, guest, id, sizeof(id))) {
         return WII_DI_READ_TIMED_OUT;
      }
      ios->di->last_length = WII_DI_DISK_ID_SIZE;
      return WII_DI_SUCCESS;
   }
   case WII_DI_READ:
      return wii_di_partitioned(ios->di)
                ? di_read(ios, position, parameter, output, output_length)
                : di_transfer(ios, ios->di, position, parameter, output, output_length);
   case WII_DI_GET_LENGTH:
      return di_write_word(ios, output, output_length, ios->di->last_length);
   case WII_DI_GET_COVER_STATUS:
      /* 2: the cover is closed and a disc is inserted. */
      return di_write_word(ios, output, output_length, 2u);
   case WII_DI_WAIT_COVER_CLOSE:
      return WII_DI_COVER_CLOSED;
   case WII_DI_GET_COVER_REGISTER:   /* closed, and nothing pending */
   case WII_DI_GET_IMMEDIATE:
   case WII_DI_GET_STATUS_REGISTER:
   case WII_DI_GET_CONTROL_REGISTER: /* no command under way */
   case WII_DI_REQUEST_DISC_STATUS:
   case WII_DI_REQUEST_RETRY_NUMBER:
   case WII_DI_STOP_MOTOR:
   case WII_DI_AUDIO_BUFFER_CONFIG:
      return output_length != 0 ? di_write_word(ios, output, output_length, 0u) : WII_DI_SUCCESS;
   case WII_DI_MASK_COVER:
   case WII_DI_CLEAR_COVER:
   case WII_DI_UNMASK_STATUS:
   case WII_DI_UNMASK_COVER:
   case WII_DI_OFFSET:
   case WII_DI_STOP_LASER:
   case WII_DI_SET_MAXIMUM_ROTATION:
      return WII_DI_SUCCESS;
   case WII_DI_NOTIFY_RESET:
   case WII_DI_RESET:
   case WII_DI_CLOSE_PARTITION:
      wii_di_close_partition(ios->di);
      return WII_DI_SUCCESS;
   case WII_DI_UNENCRYPTED_READ:
      return di_unencrypted_read(ios, position, parameter, output, output_length);
   case WII_DI_SEEK:
      return WII_DI_SUCCESS;
   case WII_DI_READ_PHYSICAL:
   case WII_DI_READ_COPYRIGHT:
   case WII_DI_READ_DISC_KEY:
   case WII_DI_REPORT_KEY:
   case WII_DI_READ_DVD:
   case WII_DI_READ_DVD_CONFIG:
      /* For DVD-Video; a Wii disc has none of it. */
      return di_error(ios, WII_DI_ERROR_COMMAND);
   case WII_DI_REQUEST_ERROR: {
      const uint32_t error = ios->di->last_error;
      ios->di->last_error = 0;
      return di_write_word(ios, output, output_length, error);
   }
   default:
      return WII_DI_SECURITY_ERROR;
   }
}

/* An ioctlv vector's guest address and length; 0 for one that is not there. */
static uint32_t
di_vector(wii_ios *ios, uint32_t vectors, unsigned index, uint32_t *length)
{
   uint32_t address = 0;
   *length = 0;
   if (!wii_mem_read(ios->memory, vectors + index * 8u, 4, &address) ||
       !wii_mem_read(ios->memory, vectors + index * 8u + 4u, 4, length) || *length == 0) {
      return 0;
   }
   return physical_to_guest(address);
}

/* OpenPartition: in, a command block, a ticket and certificates (which IOS
 * reads from the disc when they are not given; here always); out, the TMD
 * and what ES says of its signature. */
static uint32_t
di_ioctlv(wii_ios *ios, uint32_t ioctl, uint32_t count_in, uint32_t count_io, uint32_t vectors)
{
   uint32_t command_size, tmd_room, error_size;
   uint32_t offset = 0;

   if (ioctl != WII_DI_OPEN_PARTITION || count_in != 3u || count_io != 2u) {
      return WII_DI_BAD_ARGUMENT;
   }
   const uint32_t command = di_vector(ios, vectors, 0, &command_size);
   const uint32_t tmd = di_vector(ios, vectors, 3, &tmd_room);
   const uint32_t error = di_vector(ios, vectors, 4, &error_size);
   if (!command || command_size < 8u || !wii_mem_read(ios->memory, command + 4u, 4, &offset) ||
       !tmd || !error || error_size < 4u) {
      return WII_DI_BAD_ARGUMENT;
   }
   const wii_disc_result result = wii_di_open_partition(ios->di, (uint64_t) offset * 4u);
   if (result != WII_DISC_OK) {
      return result == WII_DISC_NO_KEY || result == WII_DISC_WRONG_KEY
                ? WII_DI_VERIFY_ERROR
                : di_error(ios, WII_DI_ERROR_READ);
   }
   const wii_disc_partition *partition = &ios->di->partition;
   const uint32_t size = partition->tmd_size < tmd_room ? partition->tmd_size : tmd_room;
   if (!wii_mem_write_bytes(ios->memory, tmd, partition->tmd, size) ||
       !wii_mem_write(ios->memory, error, 4, 0u)) {
      return WII_DI_BAD_ARGUMENT;
   }
   wii_ios_set_disc_title(ios);
   return WII_DI_SUCCESS;
}

/* ---- /dev/net ---------------------------------------------------------- *
 *
 * The guest's network ABI is IOS's, which follows FreeBSD: one 8-byte
 * sockaddr_in (length, family, port, address), `IOCTL_SO_*` calls on
 * `/dev/net/ip/top` for control, and `IOCTLV_SO_SENDTO`/`RECVFROM` for data.
 * libogc's network_wii.c is the reference client. The host sockets are
 * nonblocking, so a call that would block returns -EAGAIN and the guest has
 * to poll, as it would with a nonblocking IOS socket.
 */

/* /dev/net/ip/top ioctl and ioctlv numbers (libogc network_wii.c). */
#define NET_IOCTL_SO_ACCEPT        0x01u
#define NET_IOCTL_SO_BIND          0x02u
#define NET_IOCTL_SO_CLOSE         0x03u
#define NET_IOCTL_SO_CONNECT       0x04u
#define NET_IOCTL_SO_FCNTL         0x05u
#define NET_IOCTL_SO_GETPEERNAME   0x06u
#define NET_IOCTL_SO_GETSOCKNAME   0x07u
#define NET_IOCTL_SO_SETSOCKOPT    0x09u
#define NET_IOCTL_SO_LISTEN        0x0Au
#define NET_IOCTL_SO_POLL          0x0Bu
#define NET_IOCTLV_SO_RECVFROM     0x0Cu
#define NET_IOCTLV_SO_SENDTO       0x0Du
#define NET_IOCTL_SO_SHUTDOWN      0x0Eu
#define NET_IOCTL_SO_SOCKET        0x0Fu
#define NET_IOCTL_SO_GETHOSTID     0x10u
#define NET_IOCTL_SO_GETHOSTBYNAME 0x11u

/* SO_GETHOSTBYNAME output: a hostent followed by the data it points to, all
 * as physical addresses inside the buffer. libogc's net_gethostbyname()
 * relocates the pointers on the assumption that the name starts right
 * after the 16-byte hostent; the address pointer list sits at 0x340, which
 * SDK code also assumes (as in Dolphin). */
#define NET_HOSTENT_SIZE        0x460u
#define NET_HOSTENT_NAME        0x10u
#define NET_HOSTENT_NAME_MAX    0x100u
#define NET_HOSTENT_ADDRESSES   0x110u
#define NET_HOSTENT_POINTERS    0x340u
#define NET_IOCTLV_SO_GETINTERFACEOPT 0x1Cu
#define NET_IOCTL_SO_STARTUP       0x1Fu

/* /dev/net/ncd/manage and /dev/net/kd/request (libogc network_wii.c). */
#define NET_IOCTL_NCD_SETIFCONFIG3 0x03u
#define NET_IOCTL_NCD_SETIFCONFIG4 0x04u
#define NET_IOCTLV_NCD_GETLINKSTATUS 0x07u
#define NET_IOCTLV_NCD_GETMACADDRESS 0x08u
#define NET_IOCTL_NWC24_STARTUP    0x06u

/* SO_GETINTERFACEOPT options. */
#define NET_SO_GETINTERFACEOPT_ERROR         0x1003u
#define NET_SO_GETINTERFACEOPT_MAC           0x1004u
#define NET_SO_GETINTERFACEOPT_LINKSTATE     0x1005u
#define NET_SO_GETINTERFACEOPT_IPCONFIG      0x4003u
#define NET_SO_GETINTERFACEOPT_ROUTING_SIZE  0x4005u
#define NET_SO_GETINTERFACEOPT_ROUTING       0x4006u

#define NET_SOCKADDR_SIZE 8u
#define NET_SOCKET_OPTION_MAX 20u
#define NET_TRANSFER_MAX (64u * 1024u)

/* Guest socket option numbers that carry a 4-byte integer. */
#define NET_SO_REUSEADDR  0x0004u
#define NET_SO_KEEPALIVE  0x0008u
#define NET_SO_BROADCAST  0x0020u
#define NET_SO_OOBINLINE  0x0100u
#define NET_SO_REUSEPORT  0x0200u
#define NET_SO_SNDBUF     0x1001u
#define NET_SO_RCVBUF     0x1002u
#define NET_SO_SNDLOWAT   0x1003u
#define NET_SO_RCVLOWAT   0x1004u
#define NET_SO_ERROR      0x1007u
#define NET_SO_TYPE       0x1008u

#define NET_MSG_NONBLOCK 0x04u

#define NET_RESULT_INVALID (-28) /* IOS EINVAL */
#define NET_RESULT_NOMEM   (-49) /* IOS ENOMEM */
/* Results that mean "not yet" on a nonblocking socket. */
#define NET_RESULT_AGAIN      (-6)  /* IOS EAGAIN */
#define NET_RESULT_ALREADY    (-7)  /* IOS EALREADY */
#define NET_RESULT_INPROGRESS (-26) /* IOS EINPROGRESS */

static bool
net_guest_read_u32(wii_ios *ios, uint32_t guest, uint32_t *value)
{
   return wii_mem_read(ios->memory, guest, 4, value);
}

static bool
net_read_sockaddr(wii_ios *ios, uint32_t guest, uint8_t address[4], uint16_t *port)
{
   uint32_t length = 0;
   uint32_t family = 0;
   uint32_t value = 0;

   if (!wii_mem_read(ios->memory, guest, 1, &length) ||
       !wii_mem_read(ios->memory, guest + 1u, 1, &family) ||
       family != 2u ||
       !wii_mem_read(ios->memory, guest + 2u, 2, &value) ||
       !wii_mem_read_bytes(ios->memory, guest + 4u, address, 4)) {
      return false;
   }
   (void) length;
   *port = (uint16_t) value;
   return true;
}

static bool
net_write_sockaddr(wii_ios *ios, uint32_t guest, uint32_t length,
                   const uint8_t address[4], uint16_t port)
{
   return length >= NET_SOCKADDR_SIZE && guest != 0 &&
          wii_mem_write(ios->memory, guest, 1, NET_SOCKADDR_SIZE) &&
          wii_mem_write(ios->memory, guest + 1u, 1, 2u) &&
          wii_mem_write(ios->memory, guest + 2u, 2, port) &&
          wii_mem_write_bytes(ios->memory, guest + 4u, address, 4);
}

static bool
net_option_is_int(uint32_t option)
{
   switch (option) {
   case NET_SO_REUSEADDR:
   case NET_SO_KEEPALIVE:
   case NET_SO_BROADCAST:
   case NET_SO_OOBINLINE:
   case NET_SO_REUSEPORT:
   case NET_SO_SNDBUF:
   case NET_SO_RCVBUF:
   case NET_SO_SNDLOWAT:
   case NET_SO_RCVLOWAT:
      return true;
   default:
      return false;
   }
}

static void
net_store_be32(uint8_t *p, uint32_t value)
{
   p[0] = (uint8_t) (value >> 24);
   p[1] = (uint8_t) (value >> 16);
   p[2] = (uint8_t) (value >> 8);
   p[3] = (uint8_t) value;
}

/* SO_GETHOSTBYNAME: resolve the name in `input` and build the hostent in
 * `output` (physical addresses, as the request carries them). */
static int32_t
net_gethostbyname(wii_ios *ios, uint32_t input, uint32_t input_length, uint32_t output,
                  uint32_t output_length)
{
   char name[NET_HOSTENT_NAME_MAX];
   const uint32_t base = output;
   input = fs_buffer(ios, input, input_length, 1);
   output = fs_buffer(ios, output, output_length, NET_HOSTENT_SIZE);
   if (!input || !output) {
      return NET_RESULT_INVALID;
   }
   const uint32_t copy = input_length < sizeof(name) ? input_length : sizeof(name);
   if (!wii_mem_read_bytes(ios->memory, input, name, copy)) {
      return NET_RESULT_INVALID;
   }
   if (!memchr(name, '\0', copy)) {
      return NET_RESULT_INVALID;
   }
   uint8_t addresses[WII_NET_MAX_ADDRESSES][4];
   const int count = wii_net_resolve(ios->net, name, addresses, WII_NET_MAX_ADDRESSES);
   if (count < 0) {
      return count;
   }

   uint8_t buffer[NET_HOSTENT_SIZE];
   memset(buffer, 0, sizeof(buffer));
   const size_t name_length = strlen(name) + 1u;
   const uint32_t pointers = base + NET_HOSTENT_POINTERS;
   /* The aliases list is empty: it points at the address list's terminator. */
   const uint32_t aliases = pointers + (uint32_t) count * 4u;
   net_store_be32(buffer + 0u, base + NET_HOSTENT_NAME);
   net_store_be32(buffer + 4u, aliases);
   net_store_be32(buffer + 8u, 0x00020004u); /* AF_INET, 4-byte addresses */
   net_store_be32(buffer + 12u, pointers);
   memcpy(buffer + NET_HOSTENT_NAME, name, name_length);
   for (int i = 0; i < count; i++) {
      memcpy(buffer + NET_HOSTENT_ADDRESSES + (unsigned) i * 4u, addresses[i], 4);
      net_store_be32(buffer + NET_HOSTENT_POINTERS + (unsigned) i * 4u,
                     base + NET_HOSTENT_ADDRESSES + (uint32_t) i * 4u);
   }
   if (!wii_mem_write_bytes(ios->memory, output, buffer, sizeof(buffer))) {
      return NET_RESULT_INVALID;
   }
   return 0;
}

/* /dev/net/ip/top IOCTL. `input` and `output` are physical addresses. A
 * call that can block sets `*wait_sd` to its socket. */
static int32_t
net_device_ioctl(wii_ios *ios, uint32_t ioctl, uint32_t input, uint32_t input_length,
                 uint32_t output, uint32_t output_length, int *wait_sd)
{
   uint32_t sd = 0;
   uint32_t value = 0;
   uint32_t guest = 0;

   switch (ioctl) {
   case NET_IOCTL_SO_SOCKET: {
      guest = fs_buffer(ios, input, input_length, 12);
      uint32_t domain = 0;
      uint32_t type = 0;
      uint32_t protocol = 0;
      if (!guest || !net_guest_read_u32(ios, guest, &domain) ||
          !net_guest_read_u32(ios, guest + 4u, &type) ||
          !net_guest_read_u32(ios, guest + 8u, &protocol)) {
         return NET_RESULT_INVALID;
      }
      return wii_net_open_socket(ios->net, (int) domain, (int) type, (int) protocol);
   }
   case NET_IOCTL_SO_CLOSE:
      guest = fs_buffer(ios, input, input_length, 4);
      if (!guest || !net_guest_read_u32(ios, guest, &sd)) {
         return NET_RESULT_INVALID;
      }
      return wii_net_close(ios->net, (int) sd);
   case NET_IOCTL_SO_SHUTDOWN: {
      guest = fs_buffer(ios, input, input_length, 8);
      uint32_t how = 0;
      if (!guest || !net_guest_read_u32(ios, guest, &sd) ||
          !net_guest_read_u32(ios, guest + 4u, &how)) {
         return NET_RESULT_INVALID;
      }
      return wii_net_socket_shutdown(ios->net, (int) sd, (int) how);
   }
   case NET_IOCTL_SO_BIND:
   case NET_IOCTL_SO_CONNECT: {
      guest = fs_buffer(ios, input, input_length, 36);
      uint8_t address[4];
      uint16_t port = 0;
      if (!guest || !net_guest_read_u32(ios, guest, &sd) ||
          !net_guest_read_u32(ios, guest + 4u, &value)) {
         return NET_RESULT_INVALID;
      }
      memset(address, 0, sizeof(address));
      if (value != 0 && !net_read_sockaddr(ios, guest + 8u, address, &port)) {
         return NET_RESULT_INVALID;
      }
      if (ioctl == NET_IOCTL_SO_BIND) {
         return wii_net_bind(ios->net, (int) sd, address, port);
      }
      *wait_sd = (int) sd;
      return wii_net_connect(ios->net, (int) sd, address, port);
   }
   case NET_IOCTL_SO_LISTEN: {
      guest = fs_buffer(ios, input, input_length, 8);
      uint32_t backlog = 0;
      if (!guest || !net_guest_read_u32(ios, guest, &sd) ||
          !net_guest_read_u32(ios, guest + 4u, &backlog)) {
         return NET_RESULT_INVALID;
      }
      return wii_net_listen(ios->net, (int) sd, (int) backlog);
   }
   case NET_IOCTL_SO_ACCEPT: {
      guest = fs_buffer(ios, input, input_length, 4);
      const uint32_t out = fs_buffer(ios, output, output_length, NET_SOCKADDR_SIZE);
      uint8_t address[4];
      uint16_t port = 0;
      int accepted = -1;
      if (!guest || !out || !net_guest_read_u32(ios, guest, &sd)) {
         return NET_RESULT_INVALID;
      }
      *wait_sd = (int) sd;
      const int result = wii_net_accept(ios->net, (int) sd, &accepted, address, &port);
      if (result < 0) {
         return result;
      }
      if (!net_write_sockaddr(ios, out, output_length, address, port)) {
         (void) wii_net_close(ios->net, accepted);
         return NET_RESULT_INVALID;
      }
      return accepted;
   }
   case NET_IOCTL_SO_GETSOCKNAME:
   case NET_IOCTL_SO_GETPEERNAME: {
      guest = fs_buffer(ios, input, input_length, 4);
      const uint32_t out = fs_buffer(ios, output, output_length, NET_SOCKADDR_SIZE);
      uint8_t address[4];
      uint16_t port = 0;
      if (!guest || !out || !net_guest_read_u32(ios, guest, &sd)) {
         return NET_RESULT_INVALID;
      }
      const int result = ioctl == NET_IOCTL_SO_GETSOCKNAME
                            ? wii_net_getsockname(ios->net, (int) sd, address, &port)
                            : wii_net_getpeername(ios->net, (int) sd, address, &port);
      if (result < 0) {
         return result;
      }
      return net_write_sockaddr(ios, out, output_length, address, port) ? 0
                                                                       : NET_RESULT_INVALID;
   }
   case NET_IOCTL_SO_FCNTL: {
      guest = fs_buffer(ios, input, input_length, 12);
      uint32_t command = 0;
      if (!guest || !net_guest_read_u32(ios, guest, &sd) ||
          !net_guest_read_u32(ios, guest + 4u, &command)) {
         return NET_RESULT_INVALID;
      }
      /* The mode is the guest's: the host socket is always nonblocking, and
       * a blocking socket's calls are held until they complete. */
      if (command == 3u) { /* F_GETFL */
         if (sd >= WII_NET_MAX_SOCKETS || !ios->net->sockets[sd].open) {
            return -8; /* IOS EBADF */
         }
         return wii_net_is_nonblocking(ios->net, (int) sd) ? (int32_t) NET_MSG_NONBLOCK : 0;
      }
      if (command == 4u) { /* F_SETFL */
         uint32_t flags = 0;
         if (!net_guest_read_u32(ios, guest + 8u, &flags)) {
            return NET_RESULT_INVALID;
         }
         return wii_net_set_nonblocking(ios->net, (int) sd, (flags & NET_MSG_NONBLOCK) != 0);
      }
      return NET_RESULT_INVALID;
   }
   case NET_IOCTL_SO_SETSOCKOPT: {
      guest = fs_buffer(ios, input, input_length, 16);
      uint32_t level = 0;
      uint32_t option = 0;
      uint32_t option_length = 0;
      uint8_t raw[NET_SOCKET_OPTION_MAX];
      int integer = 0;
      if (!guest || !net_guest_read_u32(ios, guest, &sd) ||
          !net_guest_read_u32(ios, guest + 4u, &level) ||
          !net_guest_read_u32(ios, guest + 8u, &option) ||
          !net_guest_read_u32(ios, guest + 12u, &option_length) ||
          option_length > NET_SOCKET_OPTION_MAX ||
          !wii_mem_is_mapped(ios->memory, guest + 16u, option_length)) {
         return NET_RESULT_INVALID;
      }
      if (net_option_is_int(option)) {
         if (option_length != 4u || !net_guest_read_u32(ios, guest + 16u, &value)) {
            return NET_RESULT_INVALID;
         }
         integer = (int) (int32_t) value;
         return wii_net_setsockopt(ios->net, (int) sd, (int) level, (int) option,
                                   &integer, 4);
      }
      if (option_length &&
          !wii_mem_read_bytes(ios->memory, guest + 16u, raw, option_length)) {
         return NET_RESULT_INVALID;
      }
      return wii_net_setsockopt(ios->net, (int) sd, (int) level, (int) option, raw,
                                option_length);
   }
   case NET_IOCTL_SO_GETHOSTID:
      return (int32_t) wii_net_gethostid(ios->net);
   case NET_IOCTL_SO_GETHOSTBYNAME:
      return net_gethostbyname(ios, input, input_length, output, output_length);
   case NET_IOCTL_SO_STARTUP:
      return 0;
   default:
      return NET_RESULT_INVALID;
   }
}

/* Read a mapped ioctlv vector, allowing a zero-length one. */
static bool
net_read_vector(wii_memory *memory, uint32_t vectors, uint32_t index, uint32_t *guest,
                uint32_t *length)
{
   uint32_t data = 0;
   if (!read_vector(memory, vectors + index * 8u, &data, length)) {
      return false;
   }
   *guest = data ? physical_to_guest(data) : 0;
   if (*length && (!*guest || !wii_mem_is_mapped(memory, *guest, *length))) {
      return false;
   }
   return true;
}

/* /dev/net/ip/top IOCTLV: sendto, recvfrom and the interface options. A
 * call that can block sets `*wait_sd` to its socket. */
static int32_t
net_device_ioctlv(wii_ios *ios, int *wait_sd, uint32_t ioctl, uint32_t count_in,
                  uint32_t count_io, uint32_t vectors)
{
   switch (ioctl) {
   case NET_IOCTLV_SO_SENDTO: {
      uint32_t data = 0;
      uint32_t length = 0;
      uint32_t params = 0;
      uint32_t params_length = 0;
      if (count_in != 2 || count_io != 0 ||
          !net_read_vector(ios->memory, vectors, 0, &data, &length) ||
          !net_read_vector(ios->memory, vectors, 1, &params, &params_length) ||
          params_length < 20 || length > NET_TRANSFER_MAX) {
         return NET_RESULT_INVALID;
      }
      uint32_t sd = 0;
      uint32_t flags = 0;
      uint32_t has_destination = 0;
      uint8_t address[4];
      uint16_t port = 0;
      if (!net_guest_read_u32(ios, params, &sd) ||
          !net_guest_read_u32(ios, params + 4u, &flags) ||
          !net_guest_read_u32(ios, params + 8u, &has_destination)) {
         return NET_RESULT_INVALID;
      }
      if (has_destination != 0 &&
          !net_read_sockaddr(ios, params + 12u, address, &port)) {
         return NET_RESULT_INVALID;
      }
      if (!(flags & NET_MSG_NONBLOCK)) {
         *wait_sd = (int) sd;
      }
      void *buffer = length ? malloc(length) : NULL;
      if (length && (!buffer || !wii_mem_read_bytes(ios->memory, data, buffer, length))) {
         free(buffer);
         return NET_RESULT_INVALID;
      }
      const int result = wii_net_send(ios->net, (int) sd, buffer, length,
                                      flags & ~NET_MSG_NONBLOCK,
                                      has_destination ? address : NULL, port);
      free(buffer);
      return result;
   }
   case NET_IOCTLV_SO_RECVFROM: {
      uint32_t params = 0;
      uint32_t params_length = 0;
      uint32_t data = 0;
      uint32_t length = 0;
      uint32_t from = 0;
      uint32_t from_length = 0;
      if (count_in != 1 || count_io != 2 ||
          !net_read_vector(ios->memory, vectors, 0, &params, &params_length) ||
          !net_read_vector(ios->memory, vectors, 1, &data, &length) ||
          !net_read_vector(ios->memory, vectors, 2, &from, &from_length) ||
          params_length < 8 || length > NET_TRANSFER_MAX) {
         return NET_RESULT_INVALID;
      }
      uint32_t sd = 0;
      uint32_t flags = 0;
      if (!net_guest_read_u32(ios, params, &sd) ||
          !net_guest_read_u32(ios, params + 4u, &flags)) {
         return NET_RESULT_INVALID;
      }
      if (!(flags & NET_MSG_NONBLOCK)) {
         *wait_sd = (int) sd;
      }
      void *buffer = length ? malloc(length) : NULL;
      if (length && !buffer) {
         return NET_RESULT_NOMEM;
      }
      uint8_t address[4];
      uint16_t port = 0;
      bool has_address = false;
      const int received = wii_net_recv(ios->net, (int) sd, buffer, length,
                                        flags & ~NET_MSG_NONBLOCK, address, &port,
                                        &has_address);
      if (received < 0) {
         free(buffer);
         return received;
      }
      const uint32_t copied = (uint32_t) received < length ? (uint32_t) received : length;
      const bool written = copied == 0 ||
                           wii_mem_write_bytes(ios->memory, data, buffer, copied);
      free(buffer);
      if (!written) {
         return NET_RESULT_INVALID;
      }
      if (has_address && from_length >= NET_SOCKADDR_SIZE && from != 0 &&
          !net_write_sockaddr(ios, from, from_length, address, port)) {
         return NET_RESULT_INVALID;
      }
      return received;
   }
   case NET_IOCTLV_SO_GETINTERFACEOPT: {
      uint32_t params = 0;
      uint32_t params_length = 0;
      uint32_t data = 0;
      uint32_t data_length = 0;
      uint32_t response = 0;
      uint32_t response_length = 0;
      if (count_in != 1 || count_io != 2 ||
          !net_read_vector(ios->memory, vectors, 0, &params, &params_length) ||
          !net_read_vector(ios->memory, vectors, 1, &data, &data_length) ||
          !net_read_vector(ios->memory, vectors, 2, &response, &response_length) ||
          params_length < 8 || response_length < 4) {
         return NET_RESULT_INVALID;
      }
      uint32_t magic = 0;
      uint32_t option = 0;
      if (!net_guest_read_u32(ios, params, &magic) ||
          !net_guest_read_u32(ios, params + 4u, &option) || magic != 0xFFFEu) {
         return NET_RESULT_INVALID;
      }
      uint32_t written = 0;
      bool ok = true;
      switch (option) {
      case NET_SO_GETINTERFACEOPT_ERROR:
         ok = data_length >= 4 && wii_mem_write(ios->memory, data, 4, 0);
         written = 4;
         break;
      case NET_SO_GETINTERFACEOPT_MAC:
         ok = data_length >= 6 &&
              wii_mem_write_bytes(ios->memory, data, ios->net->mac, 6);
         written = 6;
         break;
      case NET_SO_GETINTERFACEOPT_LINKSTATE:
         ok = data_length >= 4 && wii_mem_write(ios->memory, data, 4, 1);
         written = 4;
         break;
      case NET_SO_GETINTERFACEOPT_IPCONFIG:
         ok = data_length >= 12 &&
              wii_mem_write_bytes(ios->memory, data, ios->net->ip, 4) &&
              wii_mem_write_bytes(ios->memory, data + 4u, ios->net->netmask, 4) &&
              wii_mem_write_bytes(ios->memory, data + 8u, ios->net->broadcast, 4);
         written = 12;
         break;
      case NET_SO_GETINTERFACEOPT_ROUTING_SIZE:
         ok = data_length >= 4 && wii_mem_write(ios->memory, data, 4, 1);
         written = 4;
         break;
      case NET_SO_GETINTERFACEOPT_ROUTING: {
         /* One default route: destination and netmask zero, then the
          * gateway and the flags libogc tests for bit 0. */
         ok = data_length >= 24 &&
              wii_mem_write(ios->memory, data, 4, 0) &&
              wii_mem_write(ios->memory, data + 4u, 4, 0) &&
              wii_mem_write_bytes(ios->memory, data + 8u, ios->net->gateway, 4) &&
              wii_mem_write(ios->memory, data + 12u, 4, 1) &&
              wii_mem_write(ios->memory, data + 16u, 4, 0) &&
              wii_mem_write(ios->memory, data + 20u, 4, 0);
         written = 24;
         break;
      }
      default:
         return NET_RESULT_INVALID;
      }
      if (!ok || !wii_mem_write(ios->memory, response, 4, written)) {
         return NET_RESULT_INVALID;
      }
      return 0;
   }
   default:
      return NET_RESULT_INVALID;
   }
}

/* /dev/net/ncd/manage: link status, MAC address and interface configuration. */
static int32_t
net_manage_ioctl(wii_ios *ios, uint32_t ioctl, uint32_t output, uint32_t output_length)
{
   switch (ioctl) {
   case NET_IOCTL_NCD_SETIFCONFIG3:
   case NET_IOCTL_NCD_SETIFCONFIG4:
      return 0;
   default:
      /* Without a wireless driver there is nothing to configure by hand; the
       * host's address is what the guest gets. */
      (void) ios;
      (void) output;
      (void) output_length;
      return NET_RESULT_INVALID;
   }
}

static int32_t
net_manage_ioctlv(wii_ios *ios, uint32_t ioctl, uint32_t count_in, uint32_t count_io,
                  uint32_t vectors)
{
   if (ioctl == NET_IOCTLV_NCD_GETLINKSTATUS) {
      uint32_t out = 0;
      uint32_t out_length = 0;
      if (count_in != 0 || count_io != 1 ||
          !net_read_vector(ios->memory, vectors, 0, &out, &out_length) ||
          out_length < 4) {
         return NET_RESULT_INVALID;
      }
      /* A non-negative result is the link status; report the interface up. */
      return wii_mem_write(ios->memory, out, 4, 1) ? 0 : NET_RESULT_INVALID;
   }
   if (ioctl == NET_IOCTLV_NCD_GETMACADDRESS) {
      uint32_t status = 0;
      uint32_t status_length = 0;
      uint32_t mac = 0;
      uint32_t mac_length = 0;
      if (count_in != 0 || count_io != 2 ||
          !net_read_vector(ios->memory, vectors, 0, &status, &status_length) ||
          !net_read_vector(ios->memory, vectors, 1, &mac, &mac_length) ||
          status_length < 4 || mac_length < 6) {
         return NET_RESULT_INVALID;
      }
      return wii_mem_write(ios->memory, status, 4, 0) &&
                   wii_mem_write_bytes(ios->memory, mac, ios->net->mac, 6)
                ? 0
                : NET_RESULT_INVALID;
   }
   return NET_RESULT_INVALID;
}

/* /dev/net/kd/request: NWC24 startup, which libogc does before SO_STARTUP. */
static int32_t
net_kd_ioctl(wii_ios *ios, uint32_t ioctl, uint32_t output, uint32_t output_length)
{
   if (ioctl != NET_IOCTL_NWC24_STARTUP) {
      return NET_RESULT_INVALID;
   }
   const uint32_t guest = fs_buffer(ios, output, output_length, 4);
   if (!guest) {
      return NET_RESULT_INVALID;
   }
   return wii_mem_write(ios->memory, guest, 4, 0) ? 0 : NET_RESULT_INVALID;
}

/* ---- /dev/sdio/slot0 --------------------------------------------------- *
 *
 * The layout follows libogc's wiisd.c (the caller) and WiiBrew's
 * "/dev/sdio". The status says that a card is in the slot but not set up, so
 * the guest sets it up and learns from ACMD41 that it is an SDHC card.
 * libogc 1.7.0 takes a card that is already set up for a small one, which is
 * addressed in bytes, and never looks at the SDHC bit. The guest then selects
 * the card, sets the block length and bus width and moves sectors with
 * CMD18/CMD25. Command responses are four words;
 * R2 (CID, CSD) is the 128-bit register without its CRC byte, low word
 * first, which is how libogc's TRAN_SPEED and CCC macros index it. */

#define SDIO_IOCTL_WRITEHCREG 0x01u
#define SDIO_IOCTL_READHCREG  0x02u
#define SDIO_IOCTL_RESETCARD  0x04u
#define SDIO_IOCTL_SETCLK     0x06u
#define SDIO_IOCTL_SENDCMD    0x07u
#define SDIO_IOCTL_SETBUSWIDTH 0x08u
#define SDIO_IOCTL_GETSTATUS  0x0Bu
#define SDIO_IOCTL_GETOCR     0x0Cu

/* Real IOS also has 0x00010000 (set up) and 0x00100000 (SDHC). */
#define SDIO_STATUS_INSERTED 0x00000001u

#define SDIO_RCA 0x0001u
/* R1 card status: ready for data, in the transfer state. */
#define SDIO_R1_TRANSFER 0x00000900u
#define SDIO_R1_APP_CMD  0x00000020u
#define SDIO_OCR 0xC0FF8000u /* powered up, high capacity, 2.7-3.6 V */
#define SDIO_REQUEST_SIZE 36u
#define SDIO_RESPONSE_SIZE 16u
/* Bytes moved per step of a transfer; libogc sends an aligned buffer of
 * any size as one command, so larger transfers go through in steps. */
#define SDIO_CHUNK (128u * 1024u)

/* A 128-bit register given as its 16 bytes, most significant first, laid
 * out as IOS returns it: bits 127..8 (no CRC), lowest word first. */
static void
sdio_r2(const uint8_t reg[16], uint32_t response[4])
{
   for (unsigned w = 0; w < 4; w++) {
      /* Word w holds bits 8 + 32w + 31 .. 8 + 32w. */
      const unsigned top = 15u - 1u - 4u * w; /* byte index of its MSB */
      uint32_t value = 0;
      for (unsigned b = 0; b < 4; b++) {
         const int index = (int) top - 3 + (int) b;
         value = (value << 8) | (index >= 0 ? reg[index] : 0u);
      }
      response[w] = value;
   }
}

static void
sdio_csd(const wii_sd *sd, uint32_t response[4])
{
   /* CSD version 2.0: capacity (C_SIZE + 1) * 512 KiB. Command classes
    * 0x1B5 leave out class 10, so libogc does not try CMD6 high speed. */
   const uint32_t c_size = wii_sd_sectors(sd) / 1024u - 1u;
   const uint8_t csd[16] = {
      0x40, 0x0E, 0x00, 0x32, 0x1B, 0x59, 0x00,
      (uint8_t) ((c_size >> 16) & 0x3Fu), (uint8_t) (c_size >> 8), (uint8_t) c_size,
      0x7F, 0x80, 0x0A, 0x40, 0x00, 0x01,
   };
   sdio_r2(csd, response);
}

static void
sdio_cid(uint32_t response[4])
{
   const uint8_t cid[16] = { 0x03, 'S', 'D', 'T', 'U', 'C', 'U', 'X', 0x10,
                             0x00, 0x00, 0x00, 0x01, 0x01, 0x9A, 0x01 };
   sdio_r2(cid, response);
}

/* Run one SD command. @p buffer is the guest data buffer (0 for none).
 * Returns the IOS result; fills @p response. */
static int32_t
sdio_command(wii_ios *ios, uint32_t cmd, uint32_t arg, uint32_t blocks, uint32_t block_size,
             uint32_t buffer, uint32_t buffer_length, uint32_t response[4])
{
   const bool app = ios->sdio_app_cmd;
   ios->sdio_app_cmd = false;
   memset(response, 0, 4u * sizeof(*response));

   switch (cmd) {
   case 0u: /* GO_IDLE_STATE */
      return 0;
   case 2u: /* ALL_SEND_CID */
   case 10u: /* SEND_CID */
      sdio_cid(response);
      return 0;
   case 3u: /* SEND_RELATIVE_ADDR */
      response[0] = SDIO_RCA << 16;
      return 0;
   case 8u: /* SEND_IF_COND: echo the voltage and check pattern */
      response[0] = arg & 0xFFFu;
      return 0;
   case 9u: /* SEND_CSD */
      sdio_csd(ios->sd, response);
      return 0;
   case 41u: /* SD_SEND_OP_COND (ACMD41) */
      response[0] = SDIO_OCR;
      return app ? 0 : (int32_t) IPC_RESULT_INVALID;
   case 55u: /* APP_CMD */
      ios->sdio_app_cmd = true;
      response[0] = SDIO_R1_TRANSFER | SDIO_R1_APP_CMD;
      return 0;
   case 6u: /* ACMD6 bus width; CMD6 SWITCH_FUNC is not offered (CSD) */
   case 7u: /* SELECT/DESELECT_CARD */
   case 12u: /* STOP_TRANSMISSION */
   case 13u: /* SEND_STATUS */
   case 16u: /* SET_BLOCKLEN */
      response[0] = SDIO_R1_TRANSFER;
      return (cmd == 6u && !app) ? (int32_t) IPC_RESULT_INVALID : 0;
   case 17u: /* READ_SINGLE_BLOCK */
   case 18u: /* READ_MULTIPLE_BLOCK */
   case 24u: /* WRITE_BLOCK */
   case 25u: /* WRITE_MULTIPLE_BLOCK */ {
      const bool write = cmd >= 24u;
      const uint32_t count = cmd == 17u || cmd == 24u ? 1u : blocks;
      const uint64_t bytes = (uint64_t) count * WII_SD_SECTOR;
      if (block_size != WII_SD_SECTOR || count == 0 || bytes > buffer_length || !buffer ||
          !wii_mem_is_mapped(ios->memory, buffer, (uint32_t) bytes)) {
         return (int32_t) IPC_RESULT_INVALID;
      }
      static uint8_t data[SDIO_CHUNK];
      bool ok = true;
      for (uint32_t done = 0; ok && done < count;) {
         const uint32_t left = count - done;
         const uint32_t step = left < SDIO_CHUNK / WII_SD_SECTOR ? left : SDIO_CHUNK / WII_SD_SECTOR;
         const uint32_t at = buffer + done * WII_SD_SECTOR;
         const size_t size = (size_t) step * WII_SD_SECTOR;
         if (write) {
            ok = wii_mem_read_bytes(ios->memory, at, data, size) &&
                 wii_sd_write(ios->sd, arg + done, step, data);
         } else {
            ok = wii_sd_read(ios->sd, arg + done, step, data) &&
                 wii_mem_write_bytes(ios->memory, at, data, size);
         }
         done += step;
      }
      response[0] = SDIO_R1_TRANSFER;
      return ok ? 0 : (int32_t) IPC_RESULT_INVALID;
   }
   default:
      return (int32_t) IPC_RESULT_INVALID;
   }
}

/* Read a SENDCMD request block; false if it is not mapped. */
static bool
sdio_read_request(wii_ios *ios, uint32_t guest, uint32_t words[9])
{
   if (!guest || !wii_mem_is_mapped(ios->memory, guest, SDIO_REQUEST_SIZE)) {
      return false;
   }
   for (unsigned i = 0; i < 9; i++) {
      if (!wii_mem_read(ios->memory, guest + 4u * i, 4, &words[i])) {
         return false;
      }
   }
   return true;
}

static void
sdio_write_response(wii_ios *ios, uint32_t guest, uint32_t length, const uint32_t response[4])
{
   if (!guest || length < SDIO_RESPONSE_SIZE ||
       !wii_mem_is_mapped(ios->memory, guest, SDIO_RESPONSE_SIZE)) {
      return;
   }
   for (unsigned i = 0; i < 4; i++) {
      (void) wii_mem_write(ios->memory, guest + 4u * i, 4, response[i]);
   }
}

static uint32_t
sdio_hcr_read(const wii_ios *ios, uint32_t reg, uint32_t size)
{
   uint32_t value = 0;
   for (uint32_t i = 0; i < size && reg + i < sizeof(ios->sdio_hcr); i++) {
      value |= (uint32_t) ios->sdio_hcr[reg + i] << (8u * i);
   }
   return value;
}

static void
sdio_hcr_write(wii_ios *ios, uint32_t reg, uint32_t size, uint32_t value)
{
   if (reg == 0x2Fu) {
      value = 0; /* software reset completes at once */
   } else if (reg == 0x2Cu) {
      value |= (value & 1u) << 1; /* internal clock enabled: stable */
   }
   for (uint32_t i = 0; i < size && reg + i < sizeof(ios->sdio_hcr); i++) {
      ios->sdio_hcr[reg + i] = (uint8_t) (value >> (8u * i));
   }
}

static int32_t
sdio_ioctl(wii_ios *ios, uint32_t ioctl, uint32_t input, uint32_t input_length,
           uint32_t output, uint32_t output_length)
{
   const uint32_t in = physical_to_guest(input);
   const uint32_t out = physical_to_guest(output);
   switch (ioctl) {
   case SDIO_IOCTL_GETSTATUS: {
      const uint32_t status = ios->sd ? SDIO_STATUS_INSERTED : 0u;
      const uint32_t guest = fs_buffer(ios, output, output_length, 4);
      return guest && wii_mem_write(ios->memory, guest, 4, status) ? 0
                                                                    : (int32_t) IPC_RESULT_INVALID;
   }
   case SDIO_IOCTL_RESETCARD: {
      if (!ios->sd) {
         return (int32_t) IPC_RESULT_INVALID;
      }
      const uint32_t guest = fs_buffer(ios, output, output_length, 4);
      return guest && wii_mem_write(ios->memory, guest, 4, SDIO_RCA << 16)
                ? 0
                : (int32_t) IPC_RESULT_INVALID;
   }
   case SDIO_IOCTL_GETOCR: {
      const uint32_t guest = fs_buffer(ios, output, output_length, 4);
      return guest && wii_mem_write(ios->memory, guest, 4, SDIO_OCR)
                ? 0
                : (int32_t) IPC_RESULT_INVALID;
   }
   case SDIO_IOCTL_WRITEHCREG:
   case SDIO_IOCTL_READHCREG: {
      uint32_t reg = 0;
      uint32_t size = 0;
      uint32_t value = 0;
      if (!in || input_length < 24u || !wii_mem_read(ios->memory, in, 4, &reg) ||
          !wii_mem_read(ios->memory, in + 12u, 4, &size) ||
          !wii_mem_read(ios->memory, in + 16u, 4, &value) || reg >= 0x100u || size > 4u) {
         return (int32_t) IPC_RESULT_INVALID;
      }
      if (ioctl == SDIO_IOCTL_WRITEHCREG) {
         sdio_hcr_write(ios, reg, size, value);
         return 0;
      }
      const uint32_t guest = fs_buffer(ios, output, output_length, 4);
      return guest && wii_mem_write(ios->memory, guest, 4, sdio_hcr_read(ios, reg, size))
                ? 0
                : (int32_t) IPC_RESULT_INVALID;
   }
   case SDIO_IOCTL_SETCLK:
   case SDIO_IOCTL_SETBUSWIDTH:
      return 0;
   case SDIO_IOCTL_SENDCMD: {
      uint32_t words[9];
      uint32_t response[4];
      if (!ios->sd || input_length < SDIO_REQUEST_SIZE || !sdio_read_request(ios, in, words)) {
         return (int32_t) IPC_RESULT_INVALID;
      }
      /* The plain ioctl carries no data buffer. */
      const int32_t result =
         sdio_command(ios, words[0], words[3], words[4], words[5], 0, 0, response);
      sdio_write_response(ios, out, output_length, response);
      return result;
   }
   default:
      return (int32_t) IPC_RESULT_INVALID;
   }
}

/* SENDCMD as an ioctlv: request and data buffer in, response out. */
static int32_t
sdio_ioctlv(wii_ios *ios, uint32_t ioctl, uint32_t count_in, uint32_t count_io,
            uint32_t vectors)
{
   uint32_t request = 0;
   uint32_t request_length = 0;
   uint32_t buffer = 0;
   uint32_t buffer_length = 0;
   uint32_t out = 0;
   uint32_t out_length = 0;
   uint32_t words[9];
   uint32_t response[4];
   if (ioctl != SDIO_IOCTL_SENDCMD || !ios->sd || count_in < 2u || count_io < 1u ||
       !read_mapped_vector(ios->memory, vectors, 0, &request, &request_length) ||
       request_length < SDIO_REQUEST_SIZE || !sdio_read_request(ios, request, words)) {
      return (int32_t) IPC_RESULT_INVALID;
   }
   uint32_t data = 0;
   if (read_vector(ios->memory, vectors + 8u, &data, &buffer_length)) {
      buffer = buffer_length ? physical_to_guest(data) : 0u;
   }
   if (!read_mapped_vector(ios->memory, vectors, count_in, &out, &out_length)) {
      out = 0;
   }
   const int32_t result = sdio_command(ios, words[0], words[3], words[4], words[5], buffer,
                                       buffer_length, response);
   sdio_write_response(ios, out, out_length, response);
   return result;
}

/* Returns true when the request completed now, false when it was deferred. */
/* Run a /dev/net/ip/top request (guest address). Returns false, leaving
 * `*result` unused, when the call would block on a socket the guest left
 * blocking: IOS would not reply yet. */
static bool
net_attempt(wii_ios *ios, uint32_t request, int32_t *result)
{
   /* command, result, fd, ioctl, then four arguments. */
   uint32_t words[8] = { 0 };
   for (unsigned i = 0; i < 8; i++) {
      if (!wii_mem_read(ios->memory, request + i * 4u, 4, &words[i])) {
         *result = NET_RESULT_INVALID;
         return true;
      }
   }
   const uint32_t command = words[0];
   const uint32_t ioctl = words[3];
   int wait_sd = -1;
   if (command == IPC_CMD_IOCTL) {
      *result = net_device_ioctl(ios, ioctl, words[4], words[5], words[6], words[7],
                                 &wait_sd);
   } else if (command == IPC_CMD_IOCTLV) {
      const uint32_t vectors = physical_to_guest(words[6]);
      *result = vectors ? net_device_ioctlv(ios, &wait_sd, ioctl, words[4], words[5],
                                            vectors)
                        : NET_RESULT_INVALID;
   } else {
      *result = NET_RESULT_INVALID;
   }
   const bool not_yet = *result == NET_RESULT_AGAIN || *result == NET_RESULT_ALREADY ||
                        *result == NET_RESULT_INPROGRESS;
   return !(not_yet && wait_sd >= 0 && !wii_net_is_nonblocking(ios->net, wait_sd));
}

/* Answer a /dev/net/ip/top request, or hold it while its blocking socket
 * waits (wii_ios_tick retries it). Returns false when held. */
static bool
net_request(wii_ios *ios, uint32_t request)
{
   int32_t result = 0;
   if (net_attempt(ios, request, &result)) {
      write_request_result(ios, request, (uint32_t) result);
      return true;
   }
   if (ios->net_wait_count == WII_IOS_NET_WAITS) {
      /* No room to hold it: answer as a nonblocking socket would. */
      write_request_result(ios, request, (uint32_t) NET_RESULT_AGAIN);
      return true;
   }
   ios->net_waits[ios->net_wait_count++] = ios->ppcmsg;
   return false;
}

/* Once a millisecond of guest time: read what has arrived on the guest's
 * streams into vIOS (wii_net_pump), then retry held socket requests and
 * reply to those that have completed. */
static void
net_retry_waits(wii_ios *ios)
{
   if (!ios->net) {
      return;
   }
   if (ios->tb) {
      if (*ios->tb < ios->net_retry_due) {
         return;
      }
      ios->net_retry_due = *ios->tb + WII_IOS_NET_RETRY;
   }
   wii_net_pump(ios->net);
   unsigned kept = 0;
   for (unsigned i = 0; i < ios->net_wait_count; i++) {
      const uint32_t physical = ios->net_waits[i];
      const uint32_t request = physical_to_guest(physical);
      int32_t result = NET_RESULT_INVALID;
      if (request && !net_attempt(ios, request, &result)) {
         ios->net_waits[kept++] = physical;
         continue;
      }
      write_deferred_result(ios, physical, (uint32_t) result);
      queue_reply(ios, physical);
   }
   ios->net_wait_count = kept;
}

static bool
handle_ioctl(wii_ios *ios, uint32_t request)
{
   uint32_t fd = 0;
   uint32_t ioctl = 0;
   uint32_t input = 0;
   uint32_t input_length = 0;
   uint32_t output = 0;
   uint32_t output_length = 0;

   if (!wii_mem_read(ios->memory, request + 8u, 4, &fd) ||
       !wii_mem_read(ios->memory, request + 12u, 4, &ioctl) ||
       !wii_mem_read(ios->memory, request + 16u, 4, &input) ||
       !wii_mem_read(ios->memory, request + 20u, 4, &input_length) ||
       !wii_mem_read(ios->memory, request + 24u, 4, &output) ||
       !wii_mem_read(ios->memory, request + 28u, 4, &output_length)) {
      write_request_result(ios, request, IPC_RESULT_INVALID);
      return true;
   }
   if ((ios->stm_immediate_fd >= 0 && fd == (uint32_t) ios->stm_immediate_fd) ||
       (ios->stm_eventhook_fd >= 0 && fd == (uint32_t) ios->stm_eventhook_fd)) {
      return stm_ioctl(ios, request, fd, ioctl, physical_to_guest(output), output_length);
   }
   const wii_ios_fs_handle *fs = find_fs_handle(ios, fd);
   if (fs && fs->kind == WII_IOS_FS_DEVICE) {
      write_request_result(ios, request, (uint32_t) fs_device_ioctl(
                                            ios, ioctl, input, input_length, output,
                                            output_length));
      return true;
   }
   if (fs) {
      write_request_result(ios, request,
                           (uint32_t) fs_file_ioctl(ios, fs, ioctl, output, output_length));
      return true;
   }

   if (ios->di_fd >= 0 && fd == (uint32_t) ios->di_fd) {
      if (ios->di) {
         write_request_result(ios, request,
                              di_ioctl(ios, ioctl, input, input_length, output, output_length));
      } else if (ioctl == WII_DI_INQUIRY && input_length == WII_DI_COMMAND_SIZE) {
         /* No disc: only the drive itself answers. */
         write_request_result(ios, request, di_inquiry(ios, output, output_length));
      } else {
         write_request_result(ios, request, IPC_RESULT_INVALID);
      }
      return true;
   }

   if (ios->net_fd >= 0 && fd == (uint32_t) ios->net_fd) {
      return net_request(ios, request);
   }
   if (ios->sdio_fd >= 0 && fd == (uint32_t) ios->sdio_fd) {
      write_request_result(ios, request,
                           (uint32_t) sdio_ioctl(ios, ioctl, input, input_length, output,
                                                 output_length));
      return true;
   }
   if (ios->net_manage_fd >= 0 && fd == (uint32_t) ios->net_manage_fd) {
      write_request_result(ios, request,
                           (uint32_t) net_manage_ioctl(ios, ioctl, output, output_length));
      return true;
   }
   if (ios->net_kd_fd >= 0 && fd == (uint32_t) ios->net_kd_fd) {
      write_request_result(ios, request,
                           (uint32_t) net_kd_ioctl(ios, ioctl, output, output_length));
      return true;
   }

   if (ios->wpad && ios->wpad_fd >= 0 && fd == (uint32_t) ios->wpad_fd &&
       (ioctl & 0xFFu) == WII_WPAD_IOCTL_READ) {
      const unsigned slot = (ioctl >> WII_WPAD_IOCTL_SLOT_SHIFT) & 0xFFu;
      const uint32_t guest = physical_to_guest(output);
      wii_wpad_report report;

      if (slot >= WII_WPAD_MAX_SLOTS || output_length < WPAD_WIRE_SIZE ||
          !guest || !wii_mem_is_mapped(ios->memory, guest, WPAD_WIRE_SIZE) ||
          !wii_wpad_read(ios->wpad, slot, &report) ||
          !write_wpad_wire(ios, guest, &report)) {
         write_request_result(ios, request, IPC_RESULT_INVALID);
         return true;
      }
      write_request_result(ios, request, 0);
      return true;
   }

   write_request_result(ios, request, IPC_RESULT_INVALID);
   return true;
}

/* USB control message (6 in, 1 io): bmRequestType, bRequest, wValue, wIndex,
 * wLength (the three 16-bit fields little-endian), a pad byte, then data.
 * The only one the dongle needs is an HCI command (class request 0x20). */
static uint32_t
bt_control_message(wii_ios *ios, uint32_t vectors)
{
   uint32_t type_address = 0;
   uint32_t type_length = 0;
   uint32_t data = 0;
   uint32_t length = 0;
   uint32_t request_type = 0;
   uint8_t command[BT_TRANSFER_MAX];

   if (!read_mapped_vector(ios->memory, vectors, 0, &type_address, &type_length) ||
       type_length < 1 ||
       !wii_mem_read(ios->memory, type_address, 1, &request_type) ||
       !read_mapped_vector(ios->memory, vectors, 6, &data, &length) ||
       length > sizeof(command)) {
      return IPC_RESULT_INVALID;
   }
   if (request_type != BT_HCI_COMMAND_REQUEST_TYPE) {
      return IPC_RESULT_INVALID;
   }
   if (!wii_mem_read_bytes(ios->memory, data, command, length)) {
      return IPC_RESULT_INVALID;
   }
   wii_bt_hci_command(ios->bt, command, length);
   return length;
}

/* USB interrupt or bulk message (2 in, 1 io): endpoint, length, data. Reads
 * wait for the controller; ACL writes go straight to it. Returns true when
 * the request completed now, false when it was deferred. */
static bool
bt_transfer(wii_ios *ios, uint32_t request_physical, uint32_t ioctl,
            uint32_t vectors, uint32_t *result)
{
   uint32_t endpoint_address = 0;
   uint32_t endpoint_length = 0;
   uint32_t endpoint = 0;
   uint32_t data = 0;
   uint32_t length = 0;

   *result = IPC_RESULT_INVALID;
   if (!read_mapped_vector(ios->memory, vectors, 0, &endpoint_address, &endpoint_length) ||
       endpoint_length < 1 ||
       !wii_mem_read(ios->memory, endpoint_address, 1, &endpoint) ||
       !read_mapped_vector(ios->memory, vectors, 2, &data, &length)) {
      return true;
   }

   wii_ios_usb_endpoint *reads = NULL;
   if (ioctl == USBV0_IOCTL_INTRMSG && endpoint == BT_EP_HCI_EVENT) {
      reads = &ios->bt_event_reads;
   } else if (ioctl == USBV0_IOCTL_BLKMSG && endpoint == BT_EP_ACL_IN) {
      reads = &ios->bt_acl_reads;
   } else if (ioctl == USBV0_IOCTL_BLKMSG && endpoint == BT_EP_ACL_OUT) {
      uint8_t packet[BT_TRANSFER_MAX];
      if (length > sizeof(packet) ||
          !wii_mem_read_bytes(ios->memory, data, packet, length)) {
         return true;
      }
      wii_bt_acl_out(ios->bt, packet, length);
      *result = length;
      return true;
   } else {
      return true;
   }

   if (reads->count == WII_IOS_BT_READS) {
      return true;
   }
   reads->reads[reads->count].request = request_physical;
   reads->reads[reads->count].buffer = data;
   reads->reads[reads->count].capacity = length;
   reads->count++;
   return false;
}

/* Returns true when the request completed now, false when it was deferred. */
static bool
handle_bt_ioctlv(wii_ios *ios, uint32_t request, uint32_t ioctl,
                 uint32_t count_in, uint32_t count_io, uint32_t vectors)
{
   uint32_t result = IPC_RESULT_INVALID;
   bool complete = true;

   if (ioctl == USBV0_IOCTL_CTRLMSG && count_in == 6 && count_io == 1) {
      result = bt_control_message(ios, vectors);
   } else if ((ioctl == USBV0_IOCTL_INTRMSG || ioctl == USBV0_IOCTL_BLKMSG) &&
              count_in == 2 && count_io == 1) {
      complete = bt_transfer(ios, ios->ppcmsg, ioctl, vectors, &result);
   }

   if (complete) {
      write_request_result(ios, request, result);
   }
   return complete;
}

/* Returns true when the request completed now, false when it was deferred. */
/* ---- /dev/es: the running title and its contents ----------------------- *
 *
 * Argument layouts follow libogc es.c (IOCTL_ES_* and its IOS_IoctlvFormat
 * strings); the installed-title layout follows WiiBrew ("Title database",
 * "/shared1/content.map"), as tools/wad.py writes it. A result is returned
 * as the request result.
 */

#define ES_IOCTLV_OPENCONTENT  0x09u /* "i:"   index -> cfd */
#define ES_IOCTLV_READCONTENT  0x0Au /* "i:d"  cfd, buffer -> bytes */
#define ES_IOCTLV_CLOSECONTENT 0x0Bu /* "i:"   cfd */
#define ES_IOCTLV_GETVIEWCOUNT 0x12u /* "q:i"  title, count */
#define ES_IOCTLV_GETVIEWS     0x13u /* "qi:d" title, count, views */
#define ES_IOCTLV_GETCONSUMPTION 0x16u /* "q:di" ticket, records, count */
#define ES_IOCTLV_DIGETTMDSIZE 0x39u /* ":i"   size */
#define ES_IOCTLV_DIGETTMD     0x3Au /* "i:d"  size, TMD */
#define ES_IOCTLV_DIGETVIEW    0x1Bu /* "d:d"  ticket or nothing, view */
#define ES_IOCTLV_GETDATADIR   0x1Du /* "q:d"  title, path[30] */
#define ES_IOCTLV_SEEKCONTENT  0x23u /* "iii:" cfd, offset, whence -> position */

#define ES_EINVAL ((int32_t) IPC_RESULT_ES_INVALID)

#define TMD_SYSTEM_VERSION 0x184u
#define TMD_TITLE_VERSION  0x1DCu
#define TMD_CONTENT_COUNT  0x1DEu
#define TMD_CONTENTS       0x1E4u
#define TMD_CONTENT_SIZE   0x24u
#define TMD_CONTENT_SHARED 0x8000u
#define CONTENT_MAP_ENTRY  28u

static uint32_t
load_be32(const uint8_t *p)
{
   return ((uint32_t) p[0] << 24) | ((uint32_t) p[1] << 16) | ((uint32_t) p[2] << 8) | p[3];
}

static uint16_t
load_be16(const uint8_t *p)
{
   return (uint16_t) ((p[0] << 8) | p[1]);
}

/* Read exactly @p length bytes from an open NAND file. */
static bool
nand_read_exact(wii_nand *nand, int file, void *buffer, uint32_t length)
{
   return wii_nand_read(nand, file, buffer, length) == (int32_t) length;
}

/* The shared1 file holding the content with this hash, from content.map:
 * 28-byte entries of an 8-character name and a SHA-1. */
static int32_t
es_shared_path(wii_ios *ios, const uint8_t *sha1, char *path, size_t size)
{
   int file = -1;
   int32_t result = wii_nand_open(ios->nand, "/shared1/content.map", WII_NAND_MODE_READ, &file);
   if (result != WII_FS_OK) {
      return result;
   }
   uint8_t entry[CONTENT_MAP_ENTRY];
   result = WII_FS_ENOENT;
   while (nand_read_exact(ios->nand, file, entry, sizeof(entry))) {
      if (memcmp(entry + 8, sha1, 20) == 0) {
         snprintf(path, size, "/shared1/%.8s.app", (const char *) entry);
         result = WII_FS_OK;
         break;
      }
   }
   wii_nand_close(ios->nand, file);
   return result;
}

/* The NAND file of the running title's content @p index, from its TMD. */
static int32_t
es_content_path(wii_ios *ios, uint32_t index, char *path, size_t size)
{
   const uint32_t high = (uint32_t) (ios->title_id >> 32);
   const uint32_t low = (uint32_t) ios->title_id;
   char tmd_path[64];
   int file = -1;

   snprintf(tmd_path, sizeof(tmd_path), "/title/%08x/%08x/content/title.tmd", high, low);
   int32_t result = wii_nand_open(ios->nand, tmd_path, WII_NAND_MODE_READ, &file);
   if (result != WII_FS_OK) {
      return result;
   }

   uint8_t header[TMD_CONTENTS];
   uint8_t record[TMD_CONTENT_SIZE];
   result = ES_EINVAL;
   if (nand_read_exact(ios->nand, file, header, sizeof(header))) {
      const uint16_t count = load_be16(header + TMD_CONTENT_COUNT);
      for (uint32_t i = 0; i < count; i++) {
         if (!nand_read_exact(ios->nand, file, record, sizeof(record))) {
            break;
         }
         if (load_be16(record + 4) != index) {
            continue;
         }
         if (load_be16(record + 6) & TMD_CONTENT_SHARED) {
            result = es_shared_path(ios, record + 16, path, size);
         } else {
            snprintf(path, size, "/title/%08x/%08x/content/%08x.app", high, low,
                     load_be32(record));
            result = WII_FS_OK;
         }
         break;
      }
   }
   wii_nand_close(ios->nand, file);
   return result;
}

/* Input vector @p index as a 32-bit word. */
static bool
es_input_u32(wii_ios *ios, uint32_t vectors, uint32_t index, uint32_t *value)
{
   uint32_t guest = 0;
   uint32_t length = 0;
   return read_mapped_vector(ios->memory, vectors, index, &guest, &length) && length == 4 &&
          wii_mem_read(ios->memory, guest, 4, value);
}

static wii_ios_es_content *
es_find_content(wii_ios *ios, uint32_t owner, uint32_t cfd)
{
   if (cfd >= WII_IOS_ES_CONTENTS || ios->es_contents[cfd].file < 0 ||
       ios->es_contents[cfd].owner != owner) {
      return NULL;
   }
   return &ios->es_contents[cfd];
}

static void
es_close_owned(wii_ios *ios, uint32_t owner)
{
   for (unsigned i = 0; i < WII_IOS_ES_CONTENTS; i++) {
      wii_ios_es_content *content = &ios->es_contents[i];
      if (content->file >= 0 && content->owner == owner) {
         if (ios->nand) {
            wii_nand_close(ios->nand, content->file);
         }
         content->file = -1;
      }
   }
}

static int32_t
es_open_content(wii_ios *ios, uint32_t fd, uint32_t count_in, uint32_t count_io,
                uint32_t vectors)
{
   uint32_t index = 0;
   char path[64];
   if (count_in != 1 || count_io != 0 || !es_input_u32(ios, vectors, 0, &index)) {
      return ES_EINVAL;
   }
   if (!ios->nand) {
      return WII_FS_ENOENT;
   }
   unsigned slot = 0;
   while (slot < WII_IOS_ES_CONTENTS && ios->es_contents[slot].file >= 0) {
      slot++;
   }
   if (slot == WII_IOS_ES_CONTENTS) {
      return ES_EINVAL;
   }
   int32_t result = es_content_path(ios, index, path, sizeof(path));
   if (result != WII_FS_OK) {
      return result;
   }
   int file = -1;
   result = wii_nand_open(ios->nand, path, WII_NAND_MODE_READ, &file);
   if (result != WII_FS_OK) {
      return result;
   }
   ios->es_contents[slot].file = file;
   ios->es_contents[slot].owner = fd;
   return (int32_t) slot;
}

static int32_t
es_read_content(wii_ios *ios, uint32_t fd, uint32_t count_in, uint32_t count_io,
                uint32_t vectors)
{
   uint32_t cfd = 0;
   uint32_t guest = 0;
   uint32_t length = 0;
   uint8_t chunk[FS_TRANSFER_CHUNK];

   if (count_in != 1 || count_io != 1 || !es_input_u32(ios, vectors, 0, &cfd) ||
       !read_mapped_vector(ios->memory, vectors, 1, &guest, &length) || length > INT32_MAX) {
      return ES_EINVAL;
   }
   const wii_ios_es_content *content = es_find_content(ios, fd, cfd);
   if (!content || !ios->nand) {
      return ES_EINVAL;
   }
   uint32_t done = 0;
   while (done < length) {
      const uint32_t step = length - done < sizeof(chunk) ? length - done
                                                          : (uint32_t) sizeof(chunk);
      const int32_t moved = wii_nand_read(ios->nand, content->file, chunk, step);
      if (moved < 0) {
         return done > 0 ? (int32_t) done : moved;
      }
      if (moved > 0 && !wii_mem_write_bytes(ios->memory, guest + done, chunk, (size_t) moved)) {
         return ES_EINVAL;
      }
      done += (uint32_t) moved;
      if ((uint32_t) moved < step) {
         break;
      }
   }
   return (int32_t) done;
}

static int32_t
es_seek_content(wii_ios *ios, uint32_t fd, uint32_t count_in, uint32_t count_io,
                uint32_t vectors)
{
   uint32_t cfd = 0;
   uint32_t offset = 0;
   uint32_t whence = 0;
   if (count_in != 3 || count_io != 0 || !es_input_u32(ios, vectors, 0, &cfd) ||
       !es_input_u32(ios, vectors, 1, &offset) || !es_input_u32(ios, vectors, 2, &whence)) {
      return ES_EINVAL;
   }
   const wii_ios_es_content *content = es_find_content(ios, fd, cfd);
   if (!content || !ios->nand) {
      return ES_EINVAL;
   }
   return wii_nand_seek(ios->nand, content->file, (int32_t) offset, whence);
}

static int32_t
es_close_content(wii_ios *ios, uint32_t fd, uint32_t count_in, uint32_t count_io,
                 uint32_t vectors)
{
   uint32_t cfd = 0;
   if (count_in != 1 || count_io != 0 || !es_input_u32(ios, vectors, 0, &cfd)) {
      return ES_EINVAL;
   }
   wii_ios_es_content *content = es_find_content(ios, fd, cfd);
   if (!content) {
      return ES_EINVAL;
   }
   if (ios->nand) {
      wii_nand_close(ios->nand, content->file);
   }
   content->file = -1;
   return 0;
}

static int32_t
es_get_data_dir(wii_ios *ios, uint32_t count_in, uint32_t count_io, uint32_t vectors)
{
   uint32_t in = 0;
   uint32_t in_length = 0;
   uint32_t out = 0;
   uint32_t out_length = 0;
   uint32_t high = 0;
   uint32_t low = 0;
   char path[30] = { 0 };

   if (count_in != 1 || count_io != 1 ||
       !read_mapped_vector(ios->memory, vectors, 0, &in, &in_length) || in_length != 8 ||
       !read_mapped_vector(ios->memory, vectors, 1, &out, &out_length) ||
       out_length < sizeof(path) || !wii_mem_read(ios->memory, in, 4, &high) ||
       !wii_mem_read(ios->memory, in + 4u, 4, &low)) {
      return ES_EINVAL;
   }
   snprintf(path, sizeof(path), "/title/%08x/%08x/data", high, low);
   return wii_mem_write_bytes(ios->memory, out, path, sizeof(path)) ? 0 : ES_EINVAL;
}

/* ---- Ticket views ------------------------------------------------------- *
 * What a program may know of a ticket: its version, as 32 bits, and the part
 * from the ticket ID on (WiiBrew "Ticket"). */

#define TICKET_VERSION 0x1BCu
#define TICKET_ID      0x1D0u
#define VIEW_SIZE      0xD8u
#define VIEW_TITLE     0x10u
/* More tickets than a title has. */
#define MAX_VIEWS      16u

static void
make_ticket_view(const uint8_t *ticket, uint8_t *view)
{
   memset(view, 0, 4);
   view[0] = ticket[TICKET_VERSION];
   memcpy(view + 4, ticket + TICKET_ID, VIEW_SIZE - 4u);
}

/* The views of the tickets for @p title; @p views may be NULL to count. */
static uint32_t
es_ticket_views(wii_ios *ios, uint64_t title, uint8_t (*views)[VIEW_SIZE], uint32_t room)
{
   if (ios->have_disc_ticket && title == ios->title_id) {
      if (views && room > 0) {
         make_ticket_view(ios->disc_ticket, views[0]);
      }
      return 1;
   }
   char path[WII_NAND_PATH_MAX];
   uint8_t ticket[WII_DISC_TICKET_SIZE];
   uint32_t count = 0;
   int file = -1;
   snprintf(path, sizeof(path), "/ticket/%08x/%08x.tik", (unsigned) (title >> 32),
            (unsigned) (uint32_t) title);
   if (ios->nand && wii_nand_open(ios->nand, path, WII_NAND_MODE_READ, &file) == WII_FS_OK) {
      while (count < MAX_VIEWS && nand_read_exact(ios->nand, file, ticket, sizeof(ticket))) {
         if (views && count < room) {
            make_ticket_view(ticket, views[count]);
         }
         count++;
      }
      wii_nand_close(ios->nand, file);
   }
   /* Every IOS counts as installed (default_ios_revision()). */
   if (count == 0 && title >> 32 == 1u && (uint32_t) title > 2u && (uint32_t) title < 256u) {
      if (views && room > 0) {
         memset(views[0], 0, VIEW_SIZE);
         views[0][VIEW_TITLE + 3u] = 1u;
         views[0][VIEW_TITLE + 7u] = (uint8_t) title;
      }
      count = 1;
   }
   return count;
}

static bool
es_input_title(wii_ios *ios, uint32_t vectors, uint64_t *title)
{
   uint32_t in = 0;
   uint32_t length = 0;
   uint32_t high = 0;
   uint32_t low = 0;
   if (!read_mapped_vector(ios->memory, vectors, 0, &in, &length) || length != 8 ||
       !wii_mem_read(ios->memory, in, 4, &high) || !wii_mem_read(ios->memory, in + 4u, 4, &low)) {
      return false;
   }
   *title = (uint64_t) high << 32 | low;
   return true;
}

static int32_t
es_get_view_count(wii_ios *ios, uint32_t count_in, uint32_t count_io, uint32_t vectors)
{
   uint64_t title = 0;
   uint32_t out = 0;
   uint32_t length = 0;
   if (count_in != 1 || count_io != 1 || !es_input_title(ios, vectors, &title) ||
       !read_mapped_vector(ios->memory, vectors, 1, &out, &length) || length != 4) {
      return ES_EINVAL;
   }
   return wii_mem_write(ios->memory, out, 4, es_ticket_views(ios, title, NULL, 0)) ? 0
                                                                                  : ES_EINVAL;
}

static int32_t
es_get_views(wii_ios *ios, uint32_t count_in, uint32_t count_io, uint32_t vectors)
{
   uint8_t views[MAX_VIEWS][VIEW_SIZE];
   uint64_t title = 0;
   uint32_t wanted = 0;
   uint32_t out = 0;
   uint32_t length = 0;
   if (count_in != 2 || count_io != 1 || !es_input_title(ios, vectors, &title) ||
       !es_input_u32(ios, vectors, 1, &wanted) || wanted == 0 || wanted > MAX_VIEWS ||
       !read_mapped_vector(ios->memory, vectors, 2, &out, &length) ||
       length != wanted * VIEW_SIZE || es_ticket_views(ios, title, views, wanted) < wanted) {
      return ES_EINVAL;
   }
   return wii_mem_write_bytes(ios->memory, out, views, length) ? 0 : ES_EINVAL;
}

/* The view of a ticket that is given, or else of the running title's. */
static int32_t
es_di_get_view(wii_ios *ios, uint32_t count_in, uint32_t count_io, uint32_t vectors)
{
   uint8_t view[1][VIEW_SIZE];
   uint8_t ticket[WII_DISC_TICKET_SIZE];
   uint32_t in = 0;
   uint32_t in_length = 0;
   uint32_t out = 0;
   uint32_t length = 0;
   if (count_in != 1 || count_io != 1 || !read_vector(ios->memory, vectors, &in, &in_length) ||
       !read_mapped_vector(ios->memory, vectors, 1, &out, &length) || length != VIEW_SIZE) {
      return ES_EINVAL;
   }
   if (in_length == 0) {
      if (es_ticket_views(ios, ios->title_id, view, 1) == 0) {
         return ES_EINVAL;
      }
   } else {
      const uint32_t guest = physical_to_guest(in);
      if (in_length != sizeof(ticket) || !guest ||
          !wii_mem_read_bytes(ios->memory, guest, ticket, sizeof(ticket))) {
         return ES_EINVAL;
      }
      make_ticket_view(ticket, view[0]);
   }
   return wii_mem_write_bytes(ios->memory, out, view, VIEW_SIZE) ? 0 : ES_EINVAL;
}

/* What was used of a ticket with a time limit: none has one here. */
static int32_t
es_get_consumption(wii_ios *ios, uint32_t count_in, uint32_t count_io, uint32_t vectors)
{
   uint32_t out = 0;
   uint32_t length = 0;
   if (count_in != 1 || count_io != 2 ||
       !read_mapped_vector(ios->memory, vectors, 2, &out, &length) || length != 4) {
      return ES_EINVAL;
   }
   return wii_mem_write(ios->memory, out, 4, 0u) ? 0 : ES_EINVAL;
}

/* The running title's TMD, which its folder has. free() it. */
static uint8_t *
es_running_tmd(wii_ios *ios, size_t *size)
{
   char path[WII_NAND_PATH_MAX];
   snprintf(path, sizeof(path), "/title/%08x/%08x/content/title.tmd",
            (unsigned) (ios->title_id >> 32), (unsigned) (uint32_t) ios->title_id);
   return ios->nand ? wii_nand_load(ios->nand, path, size) : NULL;
}

static int32_t
es_di_get_tmd_size(wii_ios *ios, uint32_t count_in, uint32_t count_io, uint32_t vectors)
{
   uint32_t out = 0;
   uint32_t length = 0;
   size_t size = 0;
   if (count_in != 0 || count_io != 1 ||
       !read_mapped_vector(ios->memory, vectors, 0, &out, &length) || length != 4) {
      return ES_EINVAL;
   }
   uint8_t *tmd = es_running_tmd(ios, &size);
   const bool ok = tmd && wii_mem_write(ios->memory, out, 4, (uint32_t) size);
   free(tmd);
   return ok ? 0 : ES_EINVAL;
}

static int32_t
es_di_get_tmd(wii_ios *ios, uint32_t count_in, uint32_t count_io, uint32_t vectors)
{
   uint32_t wanted = 0;
   uint32_t out = 0;
   uint32_t length = 0;
   size_t size = 0;
   if (count_in != 1 || count_io != 1 || !es_input_u32(ios, vectors, 0, &wanted) ||
       !read_mapped_vector(ios->memory, vectors, 1, &out, &length) || length != wanted) {
      return ES_EINVAL;
   }
   uint8_t *tmd = es_running_tmd(ios, &size);
   const bool ok = tmd && size == wanted && wii_mem_write_bytes(ios->memory, out, tmd, size);
   free(tmd);
   return ok ? 0 : ES_EINVAL;
}

/* The ES ioctlvs above, or false for one they do not cover. */
static bool
es_ioctlv(wii_ios *ios, uint32_t fd, uint32_t ioctl, uint32_t count_in, uint32_t count_io,
          uint32_t vectors, int32_t *result)
{
   switch (ioctl) {
   case ES_IOCTLV_OPENCONTENT:
      *result = es_open_content(ios, fd, count_in, count_io, vectors);
      return true;
   case ES_IOCTLV_READCONTENT:
      *result = es_read_content(ios, fd, count_in, count_io, vectors);
      return true;
   case ES_IOCTLV_SEEKCONTENT:
      *result = es_seek_content(ios, fd, count_in, count_io, vectors);
      return true;
   case ES_IOCTLV_CLOSECONTENT:
      *result = es_close_content(ios, fd, count_in, count_io, vectors);
      return true;
   case ES_IOCTLV_GETVIEWCOUNT:
      *result = es_get_view_count(ios, count_in, count_io, vectors);
      return true;
   case ES_IOCTLV_GETVIEWS:
      *result = es_get_views(ios, count_in, count_io, vectors);
      return true;
   case ES_IOCTLV_GETCONSUMPTION:
      *result = es_get_consumption(ios, count_in, count_io, vectors);
      return true;
   case ES_IOCTLV_DIGETTMDSIZE:
      *result = es_di_get_tmd_size(ios, count_in, count_io, vectors);
      return true;
   case ES_IOCTLV_DIGETTMD:
      *result = es_di_get_tmd(ios, count_in, count_io, vectors);
      return true;
   case ES_IOCTLV_DIGETVIEW:
      *result = es_di_get_view(ios, count_in, count_io, vectors);
      return true;
   case ES_IOCTLV_GETDATADIR:
      *result = es_get_data_dir(ios, count_in, count_io, vectors);
      return true;
   default:
      return false;
   }
}

static bool
handle_ioctlv(wii_ios *ios, uint32_t request)
{
   uint32_t fd = 0;
   uint32_t ioctl = 0;
   uint32_t count_in = 0;
   uint32_t count_io = 0;
   uint32_t vector_physical = 0;

   if (!wii_mem_read(ios->memory, request + 8u, 4, &fd) ||
       !wii_mem_read(ios->memory, request + 12u, 4, &ioctl) ||
       !wii_mem_read(ios->memory, request + 16u, 4, &count_in) ||
       !wii_mem_read(ios->memory, request + 20u, 4, &count_io) ||
       !wii_mem_read(ios->memory, request + 24u, 4, &vector_physical)) {
      write_request_result(ios, request, IPC_RESULT_INVALID);
      return true;
   }

   const uint32_t vectors = physical_to_guest(vector_physical);
   if (!vectors) {
      write_request_result(ios, request, IPC_RESULT_INVALID);
      return true;
   }

   if (ios->bt && ios->bt_fd >= 0 && fd == (uint32_t) ios->bt_fd) {
      return handle_bt_ioctlv(ios, request, ioctl, count_in, count_io, vectors);
   }

   const wii_ios_fs_handle *fs = find_fs_handle(ios, fd);
   if (fs) {
      const int32_t result = fs->kind == WII_IOS_FS_DEVICE
                                ? fs_device_ioctlv(ios, ioctl, count_in, count_io, vectors)
                                : WII_FS_EINVAL;
      write_request_result(ios, request, (uint32_t) result);
      return true;
   }

   if (ios->di_fd >= 0 && fd == (uint32_t) ios->di_fd) {
      write_request_result(ios, request,
                           ios->di ? di_ioctlv(ios, ioctl, count_in, count_io, vectors)
                                   : IPC_RESULT_INVALID);
      return true;
   }

   if (ios->net_fd >= 0 && fd == (uint32_t) ios->net_fd) {
      return net_request(ios, request);
   }
   if (ios->sdio_fd >= 0 && fd == (uint32_t) ios->sdio_fd) {
      write_request_result(ios, request,
                           (uint32_t) sdio_ioctlv(ios, ioctl, count_in, count_io, vectors));
      return true;
   }
   if (ios->net_manage_fd >= 0 && fd == (uint32_t) ios->net_manage_fd) {
      write_request_result(ios, request,
                           (uint32_t) net_manage_ioctlv(ios, ioctl, count_in, count_io,
                                                        vectors));
      return true;
   }

   int32_t es_result = 0;
   if (es_ioctlv(ios, fd, ioctl, count_in, count_io, vectors, &es_result)) {
      write_request_result(ios, request, (uint32_t) es_result);
      return true;
   }

   const uint64_t output_address = (uint64_t) vectors + (uint64_t) count_in * 8u;
   if (output_address > UINT32_MAX) {
      write_request_result(ios, request, IPC_RESULT_ES_INVALID);
      return true;
   }
   const uint32_t output_vectors = (uint32_t) output_address;

   /* ES_GetTitleId: one output vector of 8 bytes. */
   if (ioctl == 0x20u && count_io >= 1) {
      uint32_t data = 0;
      uint32_t length = 0;
      if (!read_vector(ios->memory, output_vectors, &data, &length) ||
          length < 8) {
         write_request_result(ios, request, IPC_RESULT_ES_INVALID);
         return true;
      }
      const uint32_t guest = physical_to_guest(data);
      if (!guest || !wii_mem_is_mapped(ios->memory, guest, 8) ||
          !wii_mem_write(ios->memory, guest, 4, (uint32_t) (ios->title_id >> 32)) ||
          !wii_mem_write(ios->memory, guest + 4u, 4, (uint32_t) ios->title_id)) {
         write_request_result(ios, request, IPC_RESULT_ES_INVALID);
         return true;
      }
      write_request_result(ios, request, 0);
      return true;
   }

   /* ES_GetDeviceId: one output vector of 4 bytes. */
   if (ioctl == 0x07u && count_io >= 1) {
      uint32_t data = 0;
      uint32_t length = 0;
      if (!read_vector(ios->memory, output_vectors, &data, &length) ||
          length < 4) {
         write_request_result(ios, request, IPC_RESULT_ES_INVALID);
         return true;
      }
      const uint32_t guest = physical_to_guest(data);
      if (!guest || !wii_mem_is_mapped(ios->memory, guest, 4) ||
          !wii_mem_write(ios->memory, guest, 4, 0u)) {
         write_request_result(ios, request, IPC_RESULT_ES_INVALID);
         return true;
      }
      write_request_result(ios, request, 0);
      return true;
   }

   write_request_result(ios, request, IPC_RESULT_ES_INVALID);
   return true;
}

static void
handle_request(wii_ios *ios)
{
   const uint32_t request = physical_to_guest(ios->ppcmsg);
   uint32_t command = 0;
   uint32_t argument = 0;

   if (!request ||
       !wii_mem_read(ios->memory, request, 4, &command) ||
       !wii_mem_read(ios->memory, request + 12u, 4, &argument)) {
      return;
   }

   ios->request_count++;
   bool complete = true;
   ios->request_ticks = 0;

   switch (command) {
   case IPC_CMD_OPEN: {
      char path[64];
      const uint32_t path_address = physical_to_guest(argument);
      uint32_t mode = 0;

      if (!wii_mem_read(ios->memory, request + 16u, 4, &mode)) {
         write_request_result(ios, request, IPC_RESULT_INVALID);
         break;
      }

      if (!path_address || !read_string(ios->memory, path_address, path, sizeof(path))) {
         write_request_result(ios, request, IPC_RESULT_INVALID);
         break;
      }
      snprintf(ios->last_path, sizeof(ios->last_path), "%s", path);

      const bool is_bt = strcmp(path, WII_IOS_BT_PATH) == 0 && ios->bt != NULL;
      const bool is_di = strcmp(path, "/dev/di") == 0;
      const bool is_stm_immediate = strcmp(path, "/dev/stm/immediate") == 0;
      const bool is_stm_eventhook = strcmp(path, "/dev/stm/eventhook") == 0;
      const bool is_net_top = strcmp(path, "/dev/net/ip/top") == 0;
      const bool is_net_manage = strcmp(path, "/dev/net/ncd/manage") == 0;
      const bool is_net_kd = strcmp(path, "/dev/net/kd/request") == 0;
      const bool have_net = ios->net != NULL && ios->net->available;
      /* The slot opens without a card too: libogc asks it for the status. */
      const bool is_sdio = strcmp(path, "/dev/sdio/slot0") == 0;
      const bool is_device = strncmp(path, "/dev/", 5) == 0;
      if (ios->nand && (strcmp(path, "/dev/fs") == 0 || (!is_device && path[0] == '/'))) {
         /* /dev/fs and every path outside /dev/ belong to the FS module. */
         write_request_result(ios, request, (uint32_t) fs_open(ios, path, mode));
      } else if (is_bt && ios->bt_fd >= 0) {
         /* One host stack owns the dongle at a time, as on hardware. */
         write_request_result(ios, request, IPC_RESULT_INVALID);
      } else if (is_di && ios->di && ios->di_fd >= 0) {
         /* One disc descriptor; a second opener would alias the same drive. */
         write_request_result(ios, request, IPC_RESULT_INVALID);
      } else if (is_sdio && ios->sdio_fd >= 0) {
         write_request_result(ios, request, IPC_RESULT_INVALID);
      } else if (have_net &&
                 ((is_net_top && ios->net_fd >= 0) ||
                  (is_net_manage && ios->net_manage_fd >= 0) ||
                  (is_net_kd && ios->net_kd_fd >= 0))) {
         /* IOS network modules are single-client, like the dongle. */
         write_request_result(ios, request, IPC_RESULT_INVALID);
      } else if (strcmp(path, "/dev/es") == 0 ||
          strcmp(path, "/dev/fs") == 0 ||
          is_di || is_stm_immediate || is_stm_eventhook ||
          (strcmp(path, "/dev/wpad") == 0 && ios->wpad != NULL) ||
          (have_net && (is_net_top || is_net_manage || is_net_kd)) ||
          is_sdio || is_bt) {
         const uint32_t fd = (uint32_t) ios->next_fd++;
         if (strcmp(path, "/dev/wpad") == 0) {
            ios->wpad_fd = (int) fd;
         }
         if (is_net_top) {
            ios->net_fd = (int) fd;
         }
         if (is_net_manage) {
            ios->net_manage_fd = (int) fd;
         }
         if (is_net_kd) {
            ios->net_kd_fd = (int) fd;
         }
         if (is_sdio) {
            ios->sdio_fd = (int) fd;
            ios->sdio_app_cmd = false;
         }
         if (is_bt) {
            ios->bt_fd = (int) fd;
         }
         if (is_di) {
            ios->di_fd = (int) fd;
         }
         if (is_stm_immediate) {
            ios->stm_immediate_fd = (int) fd;
         }
         if (is_stm_eventhook) {
            ios->stm_eventhook_fd = (int) fd;
         }
         /* An OPEN reply returns the descriptor as the request result; libogc
          * ignores the union/fd word when returning from IOS_Open. */
         write_request_result(ios, request, fd);
      } else {
         write_request_result(ios, request, IPC_RESULT_NOENT);
      }
      break;
   }
   case IPC_CMD_CLOSE: {
      uint32_t fd = 0;
      if (wii_mem_read(ios->memory, request + 8u, 4, &fd) &&
          ios->wpad_fd >= 0 && fd == (uint32_t) ios->wpad_fd) {
         ios->wpad_fd = -1;
      }
      if (ios->net_fd >= 0 && fd == (uint32_t) ios->net_fd) {
         /* Closing the module tears down every socket it owned. */
         if (ios->net) {
            for (unsigned i = 0; i < WII_NET_MAX_SOCKETS; i++) {
               if (ios->net->sockets[i].open) {
                  (void) wii_net_close(ios->net, (int) i);
               }
            }
         }
         ios->net_fd = -1;
      }
      if (ios->net_manage_fd >= 0 && fd == (uint32_t) ios->net_manage_fd) {
         ios->net_manage_fd = -1;
      }
      if (ios->net_kd_fd >= 0 && fd == (uint32_t) ios->net_kd_fd) {
         ios->net_kd_fd = -1;
      }
      if (ios->sdio_fd >= 0 && fd == (uint32_t) ios->sdio_fd) {
         ios->sdio_fd = -1;
      }
      wii_ios_fs_handle *fs = find_fs_handle(ios, fd);
      const int32_t closed = fs ? fs_close(ios, fs) : WII_FS_OK;
      es_close_owned(ios, fd);
      if (ios->di_fd >= 0 && fd == (uint32_t) ios->di_fd) {
         ios->di_fd = -1;
      }
      if (ios->stm_immediate_fd >= 0 && fd == (uint32_t) ios->stm_immediate_fd) {
         ios->stm_immediate_fd = -1;
      }
      const bool stm_hook_closed =
         ios->stm_eventhook_fd >= 0 && fd == (uint32_t) ios->stm_eventhook_fd;
      if (stm_hook_closed) {
         ios->stm_eventhook_fd = -1;
      }
      write_request_result(ios, request, closed);
      if (stm_hook_closed && ios->stm_hook_request) {
         /* A hook still waiting fails; its reply follows the close reply. */
         queue_reply(ios, ios->ppcmsg);
         complete = false;
         (void) stm_complete_hook(ios, IPC_RESULT_INVALID, 0);
      }
      if (ios->bt_fd >= 0 && fd == (uint32_t) ios->bt_fd) {
         /* Reads still waiting on the closed device fail; their replies
          * follow the close reply. */
         queue_reply(ios, ios->ppcmsg);
         complete = false;
         cancel_endpoint(ios, &ios->bt_event_reads);
         cancel_endpoint(ios, &ios->bt_acl_reads);
         ios->bt_fd = -1;
      }
      break;
   }
   case IPC_CMD_READ:
   case IPC_CMD_WRITE:
   case IPC_CMD_SEEK:
      handle_file_command(ios, request, command);
      break;
   case IPC_CMD_IOCTL:
      complete = handle_ioctl(ios, request);
      break;
   case IPC_CMD_IOCTLV:
      complete = handle_ioctlv(ios, request);
      break;
   default:
      write_request_result(ios, request, IPC_RESULT_INVALID);
      break;
   }

   if (complete) {
      queue_reply_after(ios, ios->ppcmsg, ios->request_ticks);
   } else {
      /* IOS acknowledges every request on receipt (Y2). For an immediate
       * reply that acknowledgement follows the reply handshake; a deferred
       * request has no reply yet, so acknowledge it now or libogc never
       * sends its next queued request. */
      ios->ack_pending++;
   }
   /* A command may have produced data for reads that were waiting. */
   service_bt(ios);
   /* Acknowledge now; replies are published at later safe points. A reply
    * already waiting (Y1) stays. */
   ios->ppcctrl |= 0x02u;
}

bool
wii_ios_init(wii_ios *ios, wii_memory *memory)
{
   if (!ios || !memory) {
      return false;
   }

   memset(ios, 0, sizeof(*ios));
   ios->memory = memory;
   ios->next_fd = 1;
   ios->wpad_fd = -1;
   ios->bt_fd = -1;
   ios->di_fd = -1;
   ios->stm_immediate_fd = -1;
   ios->stm_eventhook_fd = -1;
   ios->net_fd = -1;
   ios->net_manage_fd = -1;
   ios->net_kd_fd = -1;
   ios->sdio_fd = -1;
   ios->title_id = WII_IOS_DEFAULT_TITLE;
   for (unsigned i = 0; i < WII_IOS_ES_CONTENTS; i++) {
      ios->es_contents[i].file = -1;
   }
   memory->mmio = wii_ios_mmio;
   memory->mmio_ctx = ios;
   return true;
}

void
wii_ios_attach_irq(wii_ios *ios, wii_irq *irq)
{
   if (ios) {
      ios->irq = irq;
   }
}

void
wii_ios_attach_ai(wii_ios *ios, wii_ai *ai)
{
   if (ios) {
      ios->ai = ai;
   }
}

void
wii_ios_attach_si(wii_ios *ios, wii_si *si)
{
   if (ios) {
      ios->si = si;
   }
}

void
wii_ios_attach_dsp(wii_ios *ios, wii_dsp *dsp)
{
   if (ios) {
      ios->dsp = dsp;
   }
}

void
wii_ios_attach_timebase(wii_ios *ios, const uint64_t *tb)
{
   if (ios) {
      ios->tb = tb;
   }
}

uint64_t
wii_ios_next_event(void *ctx)
{
   const wii_ios *ios = ctx;
   if (!ios) {
      return UINT64_MAX;
   }
   uint64_t next = wii_vi_next_event(ios->vi);
   if (ios->reply_count > 0 && ios->reply_due[ios->reply_head] < next) {
      next = ios->reply_due[ios->reply_head];
   }
   const uint64_t dsp = wii_dsp_next_event(ios->dsp);
   if (dsp < next) {
      next = dsp;
   }
   return next;
}

void
wii_ios_attach_vi(wii_ios *ios, wii_vi *vi)
{
   if (ios) {
      ios->vi = vi;
   }
}

static bool
is_vi_address(uint32_t address)
{
   return (address >= WII_VI_BASE && address < WII_VI_BASE + WII_VI_SIZE) ||
          (address >= WII_MMIO_GPIO &&
           address < WII_MMIO_GPIO + WII_MMIO_GPIO_SIZE);
}

void
wii_ios_attach_wpad(wii_ios *ios, wii_wpad *wpad)
{
   if (ios) {
      ios->wpad = wpad;
   }
}

void
wii_ios_attach_net(wii_ios *ios, wii_net *net)
{
   if (ios) {
      ios->net = net;
   }
}

void
wii_ios_attach_sd(wii_ios *ios, wii_sd *sd)
{
   if (ios) {
      ios->sd = sd;
   }
}

void
wii_ios_attach_bt(wii_ios *ios, wii_bt *bt)
{
   if (ios) {
      ios->bt = bt;
   }
}

void
wii_ios_attach_di(wii_ios *ios, wii_di *di)
{
   if (ios) {
      ios->di = di;
      ios->di_fd = -1;
   }
}

void
wii_ios_attach_nand(wii_ios *ios, wii_nand *nand)
{
   if (!ios) {
      return;
   }
   /* Descriptors from a previous NAND mean nothing to the new one. */
   memset(ios->fs_handles, 0, sizeof(ios->fs_handles));
   for (unsigned i = 0; i < WII_IOS_ES_CONTENTS; i++) {
      ios->es_contents[i].file = -1;
   }
   ios->nand = nand;
}

/* Read @p size bytes at the start of a title's TMD. */
static bool
read_tmd_header(wii_ios *ios, uint64_t title_id, uint8_t *header, size_t size)
{
   char path[64];
   int file = -1;

   snprintf(path, sizeof(path), "/title/%08x/%08x/content/title.tmd",
            (unsigned) (title_id >> 32), (unsigned) title_id);
   if (!ios->nand ||
       wii_nand_open(ios->nand, path, WII_NAND_MODE_READ, &file) != WII_FS_OK) {
      return false;
   }
   const bool ok = nand_read_exact(ios->nand, file, header, size);
   wii_nand_close(ios->nand, file);
   return ok;
}

/* The revision a console reports for an IOS it has installed but the NAND
 * here lacks: the last non-stub revision WiiBrew's IOS history lists for each
 * active IOS. IOS55 uses its vWii revision (WiiBrew "IOS55"); the last one
 * listed there is the Wii mini's. */
static uint16_t
default_ios_revision(uint32_t number)
{
   static const struct
   {
      uint8_t number;
      uint16_t revision;
   } k_revisions[] = {
      { 9, 26890 },  { 12, 26382 }, { 13, 26888 }, { 14, 26888 }, { 15, 26888 },
      { 17, 26888 }, { 21, 26895 }, { 22, 27150 }, { 28, 27663 }, { 31, 29464 },
      { 33, 29464 }, { 34, 29464 }, { 35, 29464 }, { 36, 29464 }, { 37, 31519 },
      { 38, 29980 }, { 41, 29463 }, { 43, 29463 }, { 45, 29463 }, { 46, 29463 },
      { 48, 29980 }, { 53, 31519 }, { 55, 5919 },  { 56, 31518 }, { 57, 31775 },
      { 58, 32032 }, { 59, 32801 }, { 61, 31518 }, { 62, 31263 }, { 80, 32800 },
   };

   for (size_t i = 0; i < sizeof(k_revisions) / sizeof(k_revisions[0]); i++) {
      if (k_revisions[i].number == number) {
         return k_revisions[i].revision;
      }
   }
   return 0;
}

bool
wii_ios_title_ios(wii_ios *ios, uint32_t *number, uint16_t *revision)
{
   uint8_t header[TMD_CONTENTS];

   if (!ios || !number || !revision ||
       !read_tmd_header(ios, ios->title_id, header, sizeof(header)) ||
       load_be32(header + TMD_SYSTEM_VERSION) != 1u) {
      return false;
   }
   *number = load_be32(header + TMD_SYSTEM_VERSION + 4);
   *revision = read_tmd_header(ios, 0x0000000100000000ull | *number, header, sizeof(header))
      ? load_be16(header + TMD_TITLE_VERSION)
      : default_ios_revision(*number);
   return true;
}

void
wii_ios_set_request_fn(wii_ios *ios, wii_ios_request_fn fn, void *ctx)
{
   if (ios) {
      ios->request_fn = fn;
      ios->request_ctx = ctx;
   }
}

void
wii_ios_set_title(wii_ios *ios, uint64_t title_id)
{
   if (ios) {
      ios->title_id = title_id;
      ios->have_disc_ticket = false;
   }
}

/* The folders of @p path, all of it a folder. */
static bool
make_nand_folders(wii_nand *nand, const char *path)
{
   char part[WII_NAND_PATH_MAX];
   for (size_t i = 1;; i++) {
      if (path[i] != '/' && path[i] != '\0') {
         continue;
      }
      snprintf(part, sizeof(part), "%.*s", (int) i, path);
      const int32_t result = wii_nand_create_dir(nand, part, NULL);
      if (result != WII_FS_OK && result != WII_FS_EEXIST) {
         return false;
      }
      if (path[i] == '\0') {
         return true;
      }
   }
}

bool
wii_ios_set_disc_title(wii_ios *ios)
{
   if (!ios || !ios->di || !ios->di->open) {
      return false;
   }
   const wii_disc_partition *partition = &ios->di->partition;
   ios->title_id = partition->title;
   memcpy(ios->disc_ticket, partition->ticket, sizeof(ios->disc_ticket));
   ios->have_disc_ticket = true;
   if (!ios->nand) {
      return true;
   }
   char path[WII_NAND_PATH_MAX];
   const unsigned high = (unsigned) (partition->title >> 32);
   const unsigned low = (unsigned) (uint32_t) partition->title;
   snprintf(path, sizeof(path), "/title/%08x/%08x/data", high, low);
   bool ok = make_nand_folders(ios->nand, path);
   snprintf(path, sizeof(path), "/title/%08x/%08x/content", high, low);
   ok = ok && make_nand_folders(ios->nand, path);
   snprintf(path, sizeof(path), "/title/%08x/%08x/content/title.tmd", high, low);
   const int32_t created = ok ? wii_nand_create_file(ios->nand, path, NULL) : WII_FS_EUNKNOWN;
   if (created != WII_FS_OK) {
      return created == WII_FS_EEXIST;
   }
   int file = -1;
   ok = wii_nand_open(ios->nand, path, WII_NAND_MODE_WRITE, &file) == WII_FS_OK;
   ok = ok && wii_nand_write(ios->nand, file, partition->tmd, partition->tmd_size) ==
                 (int32_t) partition->tmd_size;
   return file >= 0 && wii_nand_close(ios->nand, file) == WII_FS_OK && ok;
}

bool
wii_ios_disc_ios(wii_ios *ios, uint32_t *number, uint16_t *revision)
{
   uint8_t header[TMD_CONTENTS];

   if (!ios || !number || !revision || !ios->di || !ios->di->open) {
      return false;
   }
   *number = ios->di->partition.ios;
   *revision = read_tmd_header(ios, 0x0000000100000000ull | *number, header, sizeof(header))
      ? load_be16(header + TMD_TITLE_VERSION)
      : default_ios_revision(*number);
   return true;
}

void
wii_ios_attach_broadway(wii_ios *ios, wii_mmio_fn hook, void *ctx)
{
   if (ios) {
      ios->broadway = hook;
      ios->broadway_ctx = ctx;
   }
}

void
wii_ios_set_irq_active(wii_ios *ios, bool active)
{
   if (ios) {
      ios->irq_active = active;
   }
}

void
wii_ios_tick(wii_ios *ios)
{
   if (!ios) {
      return;
   }
   /* Display interrupts follow the beam even inside a handler. */
   wii_vi_tick(ios->vi);
   /* So does mail the DSP has scheduled. */
   wii_dsp_tick(ios->dsp);
   /* Socket calls held for a blocking socket complete when it is ready. */
   net_retry_waits(ios);
   if (ios->irq_active) {
      return;
   }

   if (ios->ack_pending > 0) {
      ios->ack_pending--;
      ios->ppcctrl |= 0x22u;
      ios->ack_unread = true;
      if (ios->irq) {
         wii_irq_raise(ios->irq, WII_IRQ_PI_ACR);
      }
      return;
   }

   service_bt(ios);

   /* One reply at a time: the next is published only after the guest has
    * acknowledged the previous one (Y1) in its reply handler. */
   if (ios->reply_count == 0 || ios->reply_unread) {
      return;
   }
   if (ios->tb && *ios->tb < ios->reply_due[ios->reply_head]) {
      return;
   }

   ios->armmsg = ios->replies[ios->reply_head];
   ios->reply_head = (ios->reply_head + 1) % WII_IOS_REPLY_QUEUE;
   ios->reply_count--;
   ios->reply_unread = true;
   ios->ppcctrl = (ios->ppcctrl & 0x30u) | 0x02u | 0x04u;
   if (ios->irq) {
      ios->completion_latched = true;
      wii_irq_raise(ios->irq, WII_IRQ_PI_ACR);
   }
}

uint64_t
wii_ios_tick_deadline(const wii_ios *ios)
{
   if (!ios || !ios->tb) {
      return 0;
   }
   uint64_t next = wii_vi_next_event(ios->vi);
   const uint64_t dsp = wii_dsp_next_event(ios->dsp);
   if (dsp < next) {
      next = dsp;
   }
   if (ios->net && ios->net_retry_due < next) {
      next = ios->net_retry_due;
   }
   /* The rest of wii_ios_tick waits for the guest to leave its handler. */
   if (ios->irq_active) {
      return next;
   }
   if (ios->ack_pending > 0) {
      return 0;
   }
   if (ios->bt && ios->bt_fd >= 0) {
      if ((ios->bt_event_reads.count > 0 && ios->bt->events.count > 0) ||
          (ios->bt_acl_reads.count > 0 && ios->bt->acl_in.count > 0)) {
         return 0;
      }
      if (ios->wpad) {
         const uint64_t remote =
            wii_bt_remote_next_update(ios->bt, ios->bt->remote, ios->wpad);
         if (remote < next) {
            next = remote;
         }
      }
   }
   if (ios->reply_count > 0 && !ios->reply_unread &&
       ios->reply_due[ios->reply_head] < next) {
      next = ios->reply_due[ios->reply_head];
   }
   return next;
}

void
wii_ios_tick_scheduled(wii_ios *ios, bool irq_active)
{
   wii_ios_set_irq_active(ios, irq_active);
   ios->tick_touched = false;
   wii_ios_tick(ios);
   ios->tick_runs++;

   const uint64_t deadline = wii_ios_tick_deadline(ios);
   const uint64_t now = ios->tb ? *ios->tb : 0u;
   uint64_t span = 0;
   if (deadline > now) {
      span = deadline - now;
      if (span > WII_IOS_TICK_MAX_SPAN) {
         span = WII_IOS_TICK_MAX_SPAN;
      }
   }
   ios->tick_last = now;
   ios->tick_span = span;
}

bool
wii_ios_mmio(void *ctx, uint32_t address, unsigned size, bool write, uint32_t *value)
{
   wii_ios *ios = ctx;
   unsigned reg;

   /* Any register access can give the device tick work, except a write to
    * the GX gather pipe, which only the GPU consumes and which would
    * otherwise run the tick all through a frame's drawing. */
   if (ios && !(write && address >= GATHER_PIPE_BASE &&
                address < GATHER_PIPE_BASE + GATHER_PIPE_SIZE)) {
      wii_ios_tick_touch(ios);
   }

   if (ios && ios->broadway && value && address >= 0xCC000000u &&
       address < 0xCD000000u &&
       !(ios->irq && (address == WII_IRQ_FLAG || address == WII_IRQ_MASK)) &&
       !(ios->dsp && address >= WII_DSP_BASE && address < WII_DSP_BASE + WII_DSP_SIZE) &&
       !(ios->vi && is_vi_address(address))) {
      /* GX and other unmodelled Broadway devices get first refusal. */
      if (ios->broadway(ios->broadway_ctx, address, size, write, value)) {
         return true;
      }
   }

   if (ios && ios->irq &&
       (address == WII_IRQ_FLAG || address == WII_IRQ_MASK)) {
      return wii_irq_mmio(ios->irq, address, size, write, value);
   }

   if (ios && ios->dsp &&
       address >= WII_DSP_BASE && address < WII_DSP_BASE + WII_DSP_SIZE) {
      return wii_dsp_mmio(ios->dsp, address, size, write, value);
   }

   if (ios && ios->vi && is_vi_address(address)) {
      return wii_vi_mmio(ios->vi, address, size, write, value);
   }

   if (ios && ios->si && address >= WII_SI_BASE && address < WII_SI_BASE + WII_SI_SIZE) {
      return wii_si_mmio(ios->si, address, size, write, value);
   }

   if (ios && ios->ai && address >= WII_AI_BASE && address < WII_AI_BASE + WII_AI_SIZE) {
      return wii_ai_mmio(ios->ai, address, size, write, value);
   }

   if (ios && value && size == 4 && address == 0xCD000030u) {
      if (write && *value == 0x40000000u &&
          ((ios->ppcctrl | ios->ppcctrl_written) & 0x04u)) {
         /* libogc writes ACR after the reply phase. Hardware schedules a
          * second mailbox interrupt; the guest's ack handler then releases
          * the request slot and sends the next queued request. */
         ios->ack_pending++;
      }
      return true;
   }

   if (!ios || !value || size != 4 || !is_ipc_address(address, &reg)) {
      return false;
   }

   if (write) {
      switch (reg) {
      case IPC_REG_PPCMSG:
         ios->ppcmsg = *value;
         break;
      case IPC_REG_PPCCTRL: {
         /* Y1 (0x04) and Y2 (0x02) clear only when written with 1; the
          * interrupt enables (0x30) take the written value; X1 and X2 act and
          * read back as 0. The SDK's reply handler writes X2 (0x38) without
          * Y2, and clears Y2 with (ctrl & 0x30) | 2: a reply or an
          * acknowledgement posted before such a write stays posted, with its
          * interrupt. */
         ios->ppcctrl_written = *value;
         const bool keep_ack = ios->ack_unread && !(*value & 0x02u);
         const uint32_t flags = ios->ppcctrl & 0x06u & ~(*value & 0x06u);
         ios->ack_unread = keep_ack;
         ios->ppcctrl = (*value & 0x30u) | flags | (keep_ack ? 0x02u : 0u);
         if (*value & 0x01u) {
            handle_request(ios);
         }
         if (*value & 0x04u) {
            /* The guest accepted the completion; a later reply can latch a
             * new completion interrupt, and the next queued reply may be
             * published. */
            ios->completion_latched = false;
            ios->reply_unread = false;
         }
         if ((*value & 0x0Eu) != 0 && ios->irq) {
            /* The guest acknowledged the IPC reply; the PI cause clears,
             * unless its final control write belongs to a handler that has
             * already queued the next completion. */
            if ((*value & 0x08u) && ios->completion_latched) {
               break;
            }
            if (keep_ack || (ios->ppcctrl & 0x04u)) {
               break;
            }
            wii_irq_clear(ios->irq, WII_IRQ_PI_ACR);
         }
         break;
      }
      case IPC_REG_ARMMSG:
         ios->armmsg = *value;
         break;
      case IPC_REG_ARMCTRL:
         ios->armctrl = *value;
         break;
      default:
         break;
      }
      return true;
   }

   switch (reg) {
   case IPC_REG_PPCMSG:
      *value = ios->ppcmsg;
      break;
   case IPC_REG_PPCCTRL:
      *value = ios->ppcctrl;
      break;
   case IPC_REG_ARMMSG:
      *value = ios->armmsg;
      break;
   case IPC_REG_ARMCTRL:
      *value = ios->armctrl;
      break;
   default:
      return false;
   }
   return true;
}
