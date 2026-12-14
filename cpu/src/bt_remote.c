/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/bt_remote.h"

#include <string.h>

/* Nintendo's Bluetooth OUI, wire order (the printed prefix is 00:1F:32). */
static const uint8_t s_nintendo_oui[3] = {0x32, 0x1F, 0x00};

/* Peripheral, gamepad. Dolphin and real remotes report 00:04:48. */
static const uint8_t s_remote_class[3] = {0x00, 0x04, 0x48};

static const char s_remote_name[] = "Nintendo RVL-CNT-01";

static void
put_le16(uint8_t *bytes, uint16_t value)
{
   bytes[0] = (uint8_t) (value & 0xFFu);
   bytes[1] = (uint8_t) (value >> 8);
}

void
wii_bt_remote_init(wii_bt_remote *remote, unsigned slot)
{
   if (!remote) {
      return;
   }
   memset(remote, 0, sizeof(*remote));
   memcpy(remote->bdaddr, s_nintendo_oui, sizeof(remote->bdaddr));
   /* Device part: slot + 1 so the printed address ends in 01..04. */
   remote->bdaddr[3] = (uint8_t) (slot & 0x03u);
   remote->bdaddr[4] = 0x5Au;
   remote->bdaddr[5] = 0x27u;
   memcpy(remote->class_of_device, s_remote_class, sizeof(remote->class_of_device));
   memcpy(remote->name, s_remote_name, sizeof(s_remote_name));
   /* Real remotes store a per-device link key; use a recognisable one. */
   memset(remote->link_key, 0xA0u + (uint8_t) (slot & 0x0Fu), sizeof(remote->link_key));
   remote->enabled = false;
   remote->connected = false;
   remote->handle = 0;
}

bool
wii_bt_remote_set_enabled(wii_bt_remote *remote, bool enabled)
{
   if (!remote) {
      return false;
   }
   remote->enabled = enabled;
   return true;
}

bool
wii_bt_remote_matches(const wii_bt_remote *remote, const uint8_t bdaddr[6])
{
   return remote != NULL && bdaddr != NULL &&
          memcmp(remote->bdaddr, bdaddr, sizeof(remote->bdaddr)) == 0;
}

bool
wii_bt_remote_inquiry(wii_bt *bt, const wii_bt_remote *remote)
{
   if (!bt) {
      return false;
   }

   bool answered = false;
   if (remote && remote->enabled) {
      /* Inquiry Result: one response of 14 bytes: address, page scan
       * repetition mode, page scan period mode, class and clock offset. */
      uint8_t event[2 + 1 + 14];
      event[0] = WII_BT_EVT_INQUIRY_RESULT;
      event[1] = 1u + 14u;
      event[2] = 1u;
      uint8_t *response = event + 3;
      memcpy(response, remote->bdaddr, 6);
      response[6] = 0x01;   /* R1: page scan repetition mode */
      response[7] = 0x00;   /* page scan period mode */
      memcpy(response + 8, remote->class_of_device, 3);
      put_le16(response + 11, 0x3818); /* clock offset */
      if (wii_bt_post_event(bt, event[0], event + 2, event[1])) {
         answered = true;
      }
   }

   /* Every inquiry ends with Inquiry Complete. Dolphin's controller, which
    * libbte is known to drive, reports the response count after the status. */
   const uint8_t complete[2] = {WII_BT_STATUS_SUCCESS, answered ? 1u : 0u};
   wii_bt_post_event(bt, WII_BT_EVT_INQUIRY_COMPLETE, complete, sizeof(complete));
   return answered;
}

bool
wii_bt_remote_name_request(wii_bt *bt, const wii_bt_remote *remote, const uint8_t bdaddr[6])
{
   if (!bt) {
      return false;
   }

   uint8_t params[1 + 6 + WII_BT_REMOTE_NAME_MAX];
   memset(params, 0, sizeof(params));
   const bool matches = remote && remote->enabled &&
                        wii_bt_remote_matches(remote, bdaddr);
   params[0] = matches ? WII_BT_STATUS_SUCCESS : 0x01u; /* unknown address */
   memcpy(params + 1, bdaddr, 6);
   if (matches) {
      const size_t copy = strlen(remote->name) < WII_BT_REMOTE_NAME_MAX - 1u
                             ? strlen(remote->name)
                             : WII_BT_REMOTE_NAME_MAX - 1u;
      memcpy(params + 7, remote->name, copy);
   }
   wii_bt_post_event(bt, WII_BT_EVT_REMOTE_NAME_COMPLETE, params, sizeof(params));
   return matches;
}

/* Queue Connection Complete: status, handle, address, link type, encryption. */
static void
connection_complete(wii_bt *bt, uint16_t handle, const uint8_t bdaddr[6], uint8_t status)
{
   uint8_t params[11];
   params[0] = status;
   put_le16(params + 1, handle);
   memcpy(params + 3, bdaddr, 6);
   params[9] = WII_BT_LINK_ACL;
   params[10] = 0x00; /* encryption disabled */
   wii_bt_post_event(bt, WII_BT_EVT_CONNECTION_COMPLETE, params, sizeof(params));
}

bool
wii_bt_remote_connect(wii_bt *bt, wii_bt_remote *remote, const uint8_t bdaddr[6])
{
   if (!bt || !bdaddr) {
      return false;
   }

   const bool matches = remote && remote->enabled && !remote->connected &&
                        wii_bt_remote_matches(remote, bdaddr);
   if (matches) {
      remote->connected = true;
      remote->handle = 1;
   }
   connection_complete(bt, matches ? remote->handle : 0, bdaddr,
                       matches ? WII_BT_STATUS_SUCCESS : WII_BT_STATUS_CONNECTION_TIMEOUT);
   return matches;
}

bool
wii_bt_remote_accept(wii_bt *bt, wii_bt_remote *remote, const uint8_t bdaddr[6], uint8_t role)
{
   if (!bt || !bdaddr) {
      return false;
   }

   const bool matches = remote && remote->enabled && !remote->connected &&
                        wii_bt_remote_matches(remote, bdaddr);
   if (!matches) {
      connection_complete(bt, 0, bdaddr, WII_BT_STATUS_CONNECTION_TIMEOUT);
      return false;
   }

   remote->connected = true;
   remote->handle = 1;
   if (role == 0x00) {
      /* The host asked to be slave: the controller switches roles first. */
      uint8_t change[8];
      change[0] = WII_BT_STATUS_SUCCESS;
      memcpy(change + 1, bdaddr, 6);
      change[7] = 0x01; /* new role: slave */
      wii_bt_post_event(bt, WII_BT_EVT_ROLE_CHANGE, change, sizeof(change));
   }
   connection_complete(bt, remote->handle, bdaddr, WII_BT_STATUS_SUCCESS);
   return true;
}

void
wii_bt_remote_authenticated(wii_bt *bt, uint16_t handle)
{
   if (!bt) {
      return;
   }
   uint8_t params[3];
   params[0] = WII_BT_STATUS_SUCCESS;
   put_le16(params + 1, handle);
   wii_bt_post_event(bt, WII_BT_EVT_AUTHENTICATION_COMPLETE, params, sizeof(params));
}

void
wii_bt_remote_encryption_changed(wii_bt *bt, uint16_t handle, bool enabled)
{
   if (!bt) {
      return;
   }
   uint8_t params[4];
   params[0] = WII_BT_STATUS_SUCCESS;
   put_le16(params + 1, handle);
   params[3] = enabled ? 0x01u : 0x00u;
   wii_bt_post_event(bt, WII_BT_EVT_ENCRYPTION_CHANGE, params, sizeof(params));
}

bool
wii_bt_remote_disconnect(wii_bt *bt, wii_bt_remote *remote, uint16_t handle, uint8_t reason)
{
   if (!bt) {
      return false;
   }

   bool was_connected = false;
   if (remote && remote->connected && remote->handle == handle) {
      remote->connected = false;
      remote->handle = 0;
      was_connected = true;
   }

   uint8_t params[4];
   params[0] = WII_BT_STATUS_SUCCESS;
   put_le16(params + 1, handle);
   params[3] = reason;
   wii_bt_post_event(bt, WII_BT_EVT_DISCONNECT_COMPLETE, params, sizeof(params));
   return was_connected;
}
