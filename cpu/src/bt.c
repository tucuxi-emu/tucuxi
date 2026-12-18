/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file bt.c
 * @brief Emulated Bluetooth HCI controller.
 *
 * Answers the HCI commands that libogc's libbte (and the Nintendo SDK) send
 * while bringing the Wii's Broadcom dongle up. Responses follow the Bluetooth
 * 2.0 core specification; the advertised version, features and buffer sizes
 * describe a BCM2045-class controller like the one in the Wii.
 */

#include "wii/bt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wii/bt_remote.h"

/* WII_BT_TRACE prints the HCI command and ACL flow, like the CPU's WII_TRACE. */
static bool
bt_trace(void)
{
   static int enabled = -1;
   if (enabled < 0) {
      enabled = getenv("WII_BT_TRACE") != NULL;
   }
   return enabled != 0;
}

/* Controller address: Nintendo's OUI with a fixed, recognisable device part.
 * Stored in wire order, so the printed address is 00:1F:32:57:49:49. */
static const uint8_t s_default_bdaddr[6] = {0x49, 0x49, 0x57, 0x32, 0x1F, 0x00};

/* LMP features of a Bluetooth 2.0 + EDR controller: 3/5-slot packets,
 * encryption, role switch, hold/sniff/park, power control, EDR ACL. */
static const uint8_t s_local_features[8] = {
   0xFF, 0xFF, 0x8D, 0xFE, 0x9B, 0xF9, 0x00, 0x80,
};

static uint16_t
get_le16(const uint8_t *bytes)
{
   return (uint16_t) (bytes[0] | (bytes[1] << 8));
}

static void
put_le16(uint8_t *bytes, uint16_t value)
{
   bytes[0] = (uint8_t) (value & 0xFFu);
   bytes[1] = (uint8_t) (value >> 8);
}

static bool
queue_push(wii_bt_queue *queue, const uint8_t *data, size_t length)
{
   if (length > WII_BT_ACL_MAX) {
      queue->dropped++;
      return false;
   }
   if (queue->count == WII_BT_QUEUE_DEPTH) {
      queue->dropped++;
      return false;
   }
   wii_bt_packet *packet =
      &queue->packets[(queue->head + queue->count) % WII_BT_QUEUE_DEPTH];
   memcpy(packet->data, data, length);
   packet->length = (uint16_t) length;
   queue->count++;
   return true;
}

bool
wii_bt_pop(wii_bt_queue *queue, uint8_t *out, size_t capacity, size_t *length)
{
   if (!queue || !out || !length || queue->count == 0) {
      return false;
   }
   const wii_bt_packet *packet = &queue->packets[queue->head];
   const size_t copied = packet->length < capacity ? packet->length : capacity;
   memcpy(out, packet->data, copied);
   *length = copied;
   queue->head = (queue->head + 1) % WII_BT_QUEUE_DEPTH;
   queue->count--;
   return true;
}

/* Queue an HCI event: code, parameter length, parameters. */
static void
queue_event(wii_bt *bt, uint8_t code, const uint8_t *params, size_t length)
{
   uint8_t event[WII_BT_EVENT_MAX];
   if (length > 255u) {
      bt->events.dropped++;
      return;
   }
   event[0] = code;
   event[1] = (uint8_t) length;
   memcpy(event + 2, params, length);
   queue_push(&bt->events, event, length + 2u);
}

/* Queue Command Complete: one command credit, the opcode, then the return
 * parameters, which always start with a status byte. */
static void
command_complete(wii_bt *bt, uint16_t opcode, const uint8_t *ret, size_t ret_length)
{
   uint8_t params[255];
   if (ret_length > sizeof(params) - 3u) {
      bt->events.dropped++;
      return;
   }
   params[0] = 1;
   put_le16(params + 1, opcode);
   memcpy(params + 3, ret, ret_length);
   queue_event(bt, WII_BT_EVT_COMMAND_COMPLETE, params, ret_length + 3u);
}

/* HCI Command Status: accepted, execution continues asynchronously. */
static void
command_status(wii_bt *bt, uint16_t opcode)
{
   uint8_t ret[4];
   ret[0] = WII_BT_STATUS_SUCCESS;
   ret[1] = 0x01; /* one command credit */
   put_le16(ret + 2, opcode);
   queue_event(bt, WII_BT_EVT_COMMAND_STATUS, ret, sizeof(ret));
}

static void
complete_status(wii_bt *bt, uint16_t opcode, uint8_t status)
{
   command_complete(bt, opcode, &status, 1);
}

static wii_bt_link_key *
find_link_key(wii_bt *bt, const uint8_t *bdaddr)
{
   for (unsigned i = 0; i < WII_BT_MAX_LINK_KEYS; i++) {
      if (bt->link_keys[i].used &&
          memcmp(bt->link_keys[i].bdaddr, bdaddr, 6) == 0) {
         return &bt->link_keys[i];
      }
   }
   return NULL;
}

/* Read Stored Link Key: Return Link Keys events, then Command Complete with
 * the key capacity and the number of keys returned. */
static void
read_stored_link_key(wii_bt *bt, const uint8_t *params)
{
   const bool read_all = params[6] != 0;
   uint16_t returned = 0;

   for (unsigned i = 0; i < WII_BT_MAX_LINK_KEYS; i++) {
      const wii_bt_link_key *entry = &bt->link_keys[i];
      if (!entry->used || (!read_all && memcmp(entry->bdaddr, params, 6) != 0)) {
         continue;
      }
      uint8_t event[1 + 22];
      event[0] = 1;
      memcpy(event + 1, entry->bdaddr, 6);
      memcpy(event + 7, entry->key, 16);
      queue_event(bt, WII_BT_EVT_RETURN_LINK_KEYS, event, sizeof(event));
      returned++;
   }

   uint8_t ret[5];
   ret[0] = WII_BT_STATUS_SUCCESS;
   put_le16(ret + 1, WII_BT_MAX_LINK_KEYS);
   put_le16(ret + 3, returned);
   command_complete(bt, WII_BT_OP_READ_STORED_LINK_KEY, ret, sizeof(ret));
}

/* Write Stored Link Key: replace or add each (address, key) pair. */
static void
write_stored_link_key(wii_bt *bt, const uint8_t *params, size_t length)
{
   const unsigned requested = params[0];
   uint8_t written = 0;

   if (length < 1u + requested * 22u) {
      complete_status(bt, WII_BT_OP_WRITE_STORED_LINK_KEY,
                      WII_BT_STATUS_INVALID_PARAMS);
      return;
   }
   for (unsigned i = 0; i < requested; i++) {
      const uint8_t *bdaddr = params + 1 + i * 22u;
      wii_bt_link_key *entry = find_link_key(bt, bdaddr);
      for (unsigned slot = 0; !entry && slot < WII_BT_MAX_LINK_KEYS; slot++) {
         if (!bt->link_keys[slot].used) {
            entry = &bt->link_keys[slot];
         }
      }
      if (!entry) {
         break;
      }
      entry->used = true;
      memcpy(entry->bdaddr, bdaddr, 6);
      memcpy(entry->key, bdaddr + 6, 16);
      written++;
   }

   const uint8_t ret[2] = {WII_BT_STATUS_SUCCESS, written};
   command_complete(bt, WII_BT_OP_WRITE_STORED_LINK_KEY, ret, sizeof(ret));
}

/* Delete Stored Link Key: one address, or all keys when delete_all is set. */
static void
delete_stored_link_key(wii_bt *bt, const uint8_t *params)
{
   const bool delete_all = params[6] != 0;
   uint16_t deleted = 0;

   for (unsigned i = 0; i < WII_BT_MAX_LINK_KEYS; i++) {
      wii_bt_link_key *entry = &bt->link_keys[i];
      if (entry->used && (delete_all || memcmp(entry->bdaddr, params, 6) == 0)) {
         memset(entry, 0, sizeof(*entry));
         deleted++;
      }
   }

   uint8_t ret[3];
   ret[0] = WII_BT_STATUS_SUCCESS;
   put_le16(ret + 1, deleted);
   command_complete(bt, WII_BT_OP_DELETE_STORED_LINK_KEY, ret, sizeof(ret));
}

/* Commands that only store a parameter and return a status. Returns false if
 * the opcode is not one of them. */
static bool
write_parameter(wii_bt *bt, uint16_t opcode, const uint8_t *params, size_t length)
{
   size_t needed = 1;

   switch (opcode) {
   case WII_BT_OP_WRITE_PAGE_TIMEOUT:
      needed = 2;
      break;
   case WII_BT_OP_WRITE_CLASS_OF_DEVICE:
      needed = 3;
      break;
   case WII_BT_OP_WRITE_LOCAL_NAME:
   case WII_BT_OP_WRITE_PIN_TYPE:
   case WII_BT_OP_WRITE_SCAN_ENABLE:
   case WII_BT_OP_WRITE_INQUIRY_MODE:
   case WII_BT_OP_WRITE_PAGE_SCAN_TYPE:
   case WII_BT_OP_WRITE_INQUIRY_SCAN_TYPE:
      break;
   default:
      return false;
   }

   if (length < needed) {
      complete_status(bt, opcode, WII_BT_STATUS_INVALID_PARAMS);
      return true;
   }

   switch (opcode) {
   case WII_BT_OP_WRITE_PAGE_TIMEOUT:
      bt->page_timeout = get_le16(params);
      break;
   case WII_BT_OP_WRITE_CLASS_OF_DEVICE:
      memcpy(bt->class_of_device, params, 3);
      break;
   case WII_BT_OP_WRITE_LOCAL_NAME: {
      /* The name is a zero-terminated string of up to 248 bytes; hosts may
       * send a shorter parameter block. */
      const size_t copy = length < WII_BT_NAME_MAX - 1u ? length : WII_BT_NAME_MAX - 1u;
      memcpy(bt->local_name, params, copy);
      bt->local_name[copy] = '\0';
      break;
   }
   case WII_BT_OP_WRITE_PIN_TYPE:
      bt->pin_type = params[0];
      break;
   case WII_BT_OP_WRITE_SCAN_ENABLE:
      bt->scan_enable = params[0];
      break;
   case WII_BT_OP_WRITE_INQUIRY_MODE:
      bt->inquiry_mode = params[0];
      break;
   case WII_BT_OP_WRITE_PAGE_SCAN_TYPE:
      bt->page_scan_type = params[0];
      break;
   case WII_BT_OP_WRITE_INQUIRY_SCAN_TYPE:
      bt->inquiry_scan_type = params[0];
      break;
   default:
      break;
   }
   complete_status(bt, opcode, WII_BT_STATUS_SUCCESS);
   return true;
}

static void
reset_controller(wii_bt *bt)
{
   /* HCI Reset clears volatile settings. Stored link keys live in the
    * controller's non-volatile store and survive, as on hardware. */
   memset(bt->class_of_device, 0, sizeof(bt->class_of_device));
   memset(bt->local_name, 0, sizeof(bt->local_name));
   bt->scan_enable = 0;
   bt->pin_type = 0;
   bt->page_timeout = 0x2000;
   bt->inquiry_mode = 0;
   bt->page_scan_type = 0;
   bt->inquiry_scan_type = 0;
}

void
wii_bt_init(wii_bt *bt)
{
   if (!bt) {
      return;
   }
   memset(bt, 0, sizeof(*bt));
   memcpy(bt->bdaddr, s_default_bdaddr, sizeof(bt->bdaddr));
   reset_controller(bt);
}

void
wii_bt_set_timebase(wii_bt *bt, const uint64_t *tb)
{
   if (bt) {
      bt->tb = tb;
   }
}

void
wii_bt_attach_remote(wii_bt *bt, wii_bt_remote *remote)
{
   if (!bt) {
      return;
   }
   bt->remote = remote;
   if (!remote) {
      return;
   }
   wii_bt_link_key *entry = find_link_key(bt, remote->bdaddr);
   for (unsigned slot = 0; !entry && slot < WII_BT_MAX_LINK_KEYS; slot++) {
      if (!bt->link_keys[slot].used) {
         entry = &bt->link_keys[slot];
      }
   }
   if (entry) {
      entry->used = true;
      memcpy(entry->bdaddr, remote->bdaddr, 6);
      memcpy(entry->key, remote->link_key, 16);
   }
}

bool
wii_bt_post_event(wii_bt *bt, uint8_t code, const uint8_t *params, size_t length)
{
   if (!bt || length > 255u || (length && !params)) {
      return false;
   }
   const unsigned before = bt->events.dropped;
   queue_event(bt, code, params, length);
   return bt->events.dropped == before;
}

bool
wii_bt_post_acl(wii_bt *bt, uint16_t handle, const uint8_t *payload, size_t length)
{
   if (!bt || (length && !payload) || length > WII_BT_ACL_MAX - 4u) {
      return false;
   }

   uint8_t packet[WII_BT_ACL_MAX];
   /* Packet-boundary flag: first fragment of a higher-layer message (0x2). */
   put_le16(packet, (uint16_t) ((handle & 0x0FFFu) | 0x2000u));
   put_le16(packet + 2, (uint16_t) length);
   if (length) {
      memcpy(packet + 4, payload, length);
   }
   const unsigned before = bt->acl_in.dropped;
   queue_push(&bt->acl_in, packet, length + 4u);
   if (bt_trace()) {
      fprintf(stderr, "bt: acl queued handle=%u payload=%zu\n", handle, length);
      for (size_t i = 0; i < length && i < 24u; i++) {
         fprintf(stderr, " %02x", packet[4 + i]);
      }
      fprintf(stderr, "\n");
   }
   return bt->acl_in.dropped == before;
}

bool
wii_bt_hci_command(wii_bt *bt, const uint8_t *data, size_t length)
{
   if (!bt || !data || length < 2) {
      return false;
   }

   const uint16_t opcode = get_le16(data);
   bt->command_count++;
   bt->last_opcode = opcode;
   if (bt_trace()) {
      fprintf(stderr, "bt: hci %04x len=%zu\n", opcode, length);
   }

   if (length < 3 || length < 3u + data[2]) {
      complete_status(bt, opcode, WII_BT_STATUS_INVALID_PARAMS);
      return false;
   }
   const uint8_t *params = data + 3;
   const size_t params_length = data[2];

   if ((opcode >> 10) == WII_BT_OGF_VENDOR) {
      /* Broadcom vendor commands (firmware patch upload, ...): accepted and
       * ignored, since there is no firmware to patch. */
      complete_status(bt, opcode, WII_BT_STATUS_SUCCESS);
      return true;
   }

   if (write_parameter(bt, opcode, params, params_length)) {
      return true;
   }

   switch (opcode) {
   case WII_BT_OP_RESET:
      reset_controller(bt);
      complete_status(bt, opcode, WII_BT_STATUS_SUCCESS);
      return true;

   case WII_BT_OP_SET_EVENT_FILTER:
   case WII_BT_OP_HOST_BUFFER_SIZE:
      complete_status(bt, opcode, WII_BT_STATUS_SUCCESS);
      return true;

   case WII_BT_OP_READ_LOCAL_VERSION: {
      /* HCI/LMP version 2.0 (0x03), Broadcom (manufacturer 15). */
      uint8_t ret[9];
      ret[0] = WII_BT_STATUS_SUCCESS;
      ret[1] = 0x03;
      put_le16(ret + 2, 0x0000);
      ret[4] = 0x03;
      put_le16(ret + 5, 0x000F);
      put_le16(ret + 7, 0x0000);
      command_complete(bt, opcode, ret, sizeof(ret));
      return true;
   }

   case WII_BT_OP_READ_LOCAL_FEATURES: {
      uint8_t ret[9];
      ret[0] = WII_BT_STATUS_SUCCESS;
      memcpy(ret + 1, s_local_features, sizeof(s_local_features));
      command_complete(bt, opcode, ret, sizeof(ret));
      return true;
   }

   case WII_BT_OP_READ_BUFFER_SIZE: {
      uint8_t ret[8];
      ret[0] = WII_BT_STATUS_SUCCESS;
      put_le16(ret + 1, WII_BT_ACL_MTU);
      ret[3] = 64;                          /* SCO packet length */
      put_le16(ret + 4, WII_BT_ACL_PACKETS);
      put_le16(ret + 6, 0);                 /* no SCO buffers */
      command_complete(bt, opcode, ret, sizeof(ret));
      return true;
   }

   case WII_BT_OP_READ_BD_ADDR: {
      uint8_t ret[7];
      ret[0] = WII_BT_STATUS_SUCCESS;
      memcpy(ret + 1, bt->bdaddr, 6);
      command_complete(bt, opcode, ret, sizeof(ret));
      return true;
   }

   case WII_BT_OP_READ_STORED_LINK_KEY:
   case WII_BT_OP_DELETE_STORED_LINK_KEY:
      if (params_length < 7) {
         complete_status(bt, opcode, WII_BT_STATUS_INVALID_PARAMS);
         return false;
      }
      if (opcode == WII_BT_OP_READ_STORED_LINK_KEY) {
         read_stored_link_key(bt, params);
      } else {
         delete_stored_link_key(bt, params);
      }
      return true;

   case WII_BT_OP_WRITE_STORED_LINK_KEY:
      if (params_length < 1) {
         complete_status(bt, opcode, WII_BT_STATUS_INVALID_PARAMS);
         return false;
      }
      write_stored_link_key(bt, params, params_length);
      return true;

   case WII_BT_OP_INQUIRY:
      if (params_length < 5) {
         complete_status(bt, opcode, WII_BT_STATUS_INVALID_PARAMS);
         return false;
      }
      command_status(bt, opcode);
      wii_bt_remote_inquiry(bt, bt->remote);
      return true;

   case WII_BT_OP_INQUIRY_CANCEL:
      complete_status(bt, opcode, WII_BT_STATUS_SUCCESS);
      return true;

   case WII_BT_OP_REMOTE_NAME_REQUEST:
      if (params_length < 10) {
         complete_status(bt, opcode, WII_BT_STATUS_INVALID_PARAMS);
         return false;
      }
      command_status(bt, opcode);
      wii_bt_remote_name_request(bt, bt->remote, params);
      return true;

   case WII_BT_OP_CREATE_CONNECTION:
      if (params_length < 13) {
         complete_status(bt, opcode, WII_BT_STATUS_INVALID_PARAMS);
         return false;
      }
      command_status(bt, opcode);
      wii_bt_remote_connect(bt, bt->remote, params);
      return true;

   case WII_BT_OP_ACCEPT_CONNECTION:
      if (params_length < 7) {
         complete_status(bt, opcode, WII_BT_STATUS_INVALID_PARAMS);
         return false;
      }
      command_status(bt, opcode);
      wii_bt_remote_accept(bt, bt->remote, params, params[6]);
      return true;

   case WII_BT_OP_REJECT_CONNECTION:
      if (params_length < 7) {
         complete_status(bt, opcode, WII_BT_STATUS_INVALID_PARAMS);
         return false;
      }
      command_status(bt, opcode);
      wii_bt_remote_reject(bt, bt->remote, params, params[6]);
      return true;

   case WII_BT_OP_AUTHENTICATION_REQUESTED:
      if (params_length < 2) {
         complete_status(bt, opcode, WII_BT_STATUS_INVALID_PARAMS);
         return false;
      }
      command_status(bt, opcode);
      wii_bt_remote_authenticated(bt, get_le16(params));
      return true;

   case WII_BT_OP_SET_CONNECTION_ENCRYPTION:
      if (params_length < 3) {
         complete_status(bt, opcode, WII_BT_STATUS_INVALID_PARAMS);
         return false;
      }
      command_status(bt, opcode);
      wii_bt_remote_encryption_changed(bt, get_le16(params), params[2] != 0);
      return true;

   case WII_BT_OP_DISCONNECT:
      if (params_length < 3) {
         complete_status(bt, opcode, WII_BT_STATUS_INVALID_PARAMS);
         return false;
      }
      command_status(bt, opcode);
      wii_bt_remote_disconnect(bt, bt->remote, get_le16(params), params[2]);
      return true;

   case WII_BT_OP_LINK_KEY_REPLY:
   case WII_BT_OP_LINK_KEY_NEGATIVE_REPLY:
      /* The emulated controller completes authentication itself, so a host
       * reply to a link key request (which is never sent) is accepted. */
      complete_status(bt, opcode, WII_BT_STATUS_SUCCESS);
      return true;

   case WII_BT_OP_WRITE_LINK_POLICY:
      if (params_length < 4) {
         complete_status(bt, opcode, WII_BT_STATUS_INVALID_PARAMS);
         return false;
      }
      /* Link policy is accepted but has no effect on the emulated link. */
      {
         uint8_t ret[3];
         ret[0] = WII_BT_STATUS_SUCCESS;
         put_le16(ret + 1, get_le16(params));
         command_complete(bt, opcode, ret, sizeof(ret));
      }
      return true;

   case WII_BT_OP_READ_CLOCK_OFFSET:
      if (params_length < 2) {
         complete_status(bt, opcode, WII_BT_STATUS_INVALID_PARAMS);
         return false;
      }
      command_status(bt, opcode);
      wii_bt_remote_clock_offset(bt, get_le16(params));
      return true;

   case WII_BT_OP_READ_REMOTE_VERSION:
   case WII_BT_OP_READ_REMOTE_FEATURES:
      if (params_length < 2) {
         complete_status(bt, opcode, WII_BT_STATUS_INVALID_PARAMS);
         return false;
      }
      command_status(bt, opcode);
      if (opcode == WII_BT_OP_READ_REMOTE_VERSION) {
         wii_bt_remote_version(bt, get_le16(params));
      } else {
         wii_bt_remote_features(bt, get_le16(params));
      }
      return true;

   case WII_BT_OP_CHANGE_PACKET_TYPE:
      if (params_length < 4) {
         complete_status(bt, opcode, WII_BT_STATUS_INVALID_PARAMS);
         return false;
      }
      command_status(bt, opcode);
      {
         /* The emulated link takes any packet types the host allows. */
         uint8_t changed[5];
         changed[0] = WII_BT_STATUS_SUCCESS;
         put_le16(changed + 1, get_le16(params));
         put_le16(changed + 3, get_le16(params + 2));
         queue_event(bt, WII_BT_EVT_PACKET_TYPE_CHANGED, changed, sizeof(changed));
      }
      return true;

   case WII_BT_OP_SNIFF_MODE:
      /* Handle, max and min interval, attempt, timeout. */
      if (params_length < 10) {
         complete_status(bt, opcode, WII_BT_STATUS_INVALID_PARAMS);
         return false;
      }
      command_status(bt, opcode);
      wii_bt_remote_sniff(bt, get_le16(params), get_le16(params + 2));
      return true;

   default:
      bt->unknown_commands++;
      bt->last_unknown_opcode = opcode;
      complete_status(bt, opcode, WII_BT_STATUS_UNKNOWN_COMMAND);
      return true;
   }
}

bool
wii_bt_acl_out(wii_bt *bt, const uint8_t *data, size_t length)
{
   if (!bt || !data || length < 4) {
      return false;
   }
   bt->acl_out_count++;
   const uint16_t handle = get_le16(data) & 0x0FFFu;
   const uint16_t payload_length = get_le16(data + 2);
   if (bt_trace()) {
      fprintf(stderr, "bt: acl out handle=%u payload=%u\n", handle, payload_length);
      for (size_t i = 0; i < payload_length && i < 24u; i++) {
         fprintf(stderr, " %02x", data[4 + i]);
      }
      fprintf(stderr, "\n");
   }
   if (payload_length > length - 4u) {
      return false;
   }
   if (bt->remote && bt->remote->connected && bt->remote->handle == handle) {
      /* The packet has left the controller's buffer: give the buffer back,
       * or the host stops sending once its WII_BT_ACL_PACKETS are used. */
      uint8_t completed[5];
      completed[0] = 1; /* one handle */
      put_le16(completed + 1, handle);
      put_le16(completed + 3, 1);
      queue_event(bt, WII_BT_EVT_NUMBER_OF_COMPLETED_PACKETS, completed, sizeof(completed));
      return wii_bt_remote_acl(bt, bt->remote, data + 4, payload_length);
   }
   return true;
}
