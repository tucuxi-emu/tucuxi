/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/bt_remote.h"

#include <string.h>

/* Nintendo's Bluetooth OUI, wire order (the printed prefix is 00:1F:32). */
static const uint8_t s_nintendo_oui[3] = {0x32, 0x1F, 0x00};

/* Peripheral, gamepad. Dolphin and real remotes report 00:04:48. */
static const uint8_t s_remote_class[3] = {0x00, 0x04, 0x48};

static const char s_remote_name[] = "Nintendo RVL-CNT-01";

/* L2CAP: signalling channel, first dynamic identifier, PSMs and commands. */
#define L2CAP_SIGNAL_CID 0x0001u
#define L2CAP_FIRST_CID 0x0040u
#define L2CAP_PSM_SDP 0x0001u
#define L2CAP_PSM_HID_CNTL 0x0011u
#define L2CAP_PSM_HID_INTR 0x0013u

#define L2CAP_CONNECT_REQ 0x02u
#define L2CAP_CONNECT_RSP 0x03u
#define L2CAP_CONFIG_REQ 0x04u
#define L2CAP_CONFIG_RSP 0x05u
#define L2CAP_DISCONNECT_REQ 0x06u
#define L2CAP_DISCONNECT_RSP 0x07u

#define L2CAP_RESULT_SUCCESS 0x0000u
#define L2CAP_RESULT_NO_RESOURCES 0x0004u
#define L2CAP_STATUS_NO_INFO 0x0000u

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

static void
reset_channels(wii_bt_remote *remote)
{
   memset(remote->channels, 0, sizeof(remote->channels));
   remote->next_cid = L2CAP_FIRST_CID;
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
   reset_channels(remote);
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
      reset_channels(remote);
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
   reset_channels(remote);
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
      reset_channels(remote);
      was_connected = true;
   }

   uint8_t params[4];
   params[0] = WII_BT_STATUS_SUCCESS;
   put_le16(params + 1, handle);
   params[3] = reason;
   wii_bt_post_event(bt, WII_BT_EVT_DISCONNECT_COMPLETE, params, sizeof(params));
   return was_connected;
}

/* Send an L2CAP frame on one channel: length, channel, payload. */
static bool
send_l2cap(wii_bt *bt, const wii_bt_remote *remote, uint16_t cid,
           const uint8_t *payload, size_t length)
{
   if (length > WII_BT_ACL_MAX - 4u) {
      return false;
   }
   uint8_t frame[WII_BT_ACL_MAX];
   put_le16(frame, (uint16_t) length);
   put_le16(frame + 2, cid);
   if (length) {
      memcpy(frame + 4, payload, length);
   }
   return wii_bt_post_acl(bt, remote->handle, frame, length + 4u);
}

/* Send one L2CAP signalling command on the signalling channel. */
static bool
send_signal(wii_bt *bt, const wii_bt_remote *remote, uint8_t code, uint8_t ident,
            const uint8_t *params, size_t length)
{
   if (length > WII_BT_ACL_MAX - 8u) {
      return false;
   }
   uint8_t frame[WII_BT_ACL_MAX];
   frame[0] = code;
   frame[1] = ident;
   put_le16(frame + 2, (uint16_t) length);
   if (length) {
      memcpy(frame + 4, params, length);
   }
   return send_l2cap(bt, remote, L2CAP_SIGNAL_CID, frame, length + 4u);
}

static wii_bt_remote_channel *
find_channel(wii_bt_remote *remote, uint16_t local_cid)
{
   for (unsigned i = 0; i < WII_BT_REMOTE_CHANNELS; i++) {
      if (remote->channels[i].used && remote->channels[i].local_cid == local_cid) {
         return &remote->channels[i];
      }
   }
   return NULL;
}

static wii_bt_remote_channel *
find_channel_psm(wii_bt_remote *remote, uint16_t psm)
{
   for (unsigned i = 0; i < WII_BT_REMOTE_CHANNELS; i++) {
      if (remote->channels[i].used && remote->channels[i].psm == psm) {
         return &remote->channels[i];
      }
   }
   return NULL;
}

static wii_bt_remote_channel *
alloc_channel(wii_bt_remote *remote, uint16_t psm, uint16_t remote_cid)
{
   for (unsigned i = 0; i < WII_BT_REMOTE_CHANNELS; i++) {
      wii_bt_remote_channel *channel = &remote->channels[i];
      if (channel->used) {
         continue;
      }
      memset(channel, 0, sizeof(*channel));
      channel->used = true;
      channel->psm = psm;
      channel->local_cid = remote->next_cid++;
      channel->remote_cid = remote_cid;
      channel->remote_mtu = 672u;
      channel->state = 1;
      return channel;
   }
   return NULL;
}

static bool
l2cap_connect_request(wii_bt *bt, wii_bt_remote *remote, uint8_t ident,
                      const uint8_t *params, size_t length)
{
   if (length < 4) {
      return false;
   }
   const uint16_t psm = get_le16(params);
   const uint16_t scid = get_le16(params + 2);

   uint16_t dcid = 0;
   uint16_t result = L2CAP_RESULT_NO_RESOURCES;
   if (psm == L2CAP_PSM_SDP || psm == L2CAP_PSM_HID_CNTL || psm == L2CAP_PSM_HID_INTR) {
      if (!find_channel_psm(remote, psm)) {
         wii_bt_remote_channel *channel = alloc_channel(remote, psm, scid);
         if (channel) {
            dcid = channel->local_cid;
            result = L2CAP_RESULT_SUCCESS;
         }
      }
   } else {
      result = 0x0002u; /* PSM not supported */
   }

   uint8_t response[8];
   put_le16(response, dcid);
   put_le16(response + 2, scid);
   put_le16(response + 4, result);
   put_le16(response + 6, L2CAP_STATUS_NO_INFO);
   return send_signal(bt, remote, L2CAP_CONNECT_RSP, ident, response, sizeof(response));
}

static bool
l2cap_config_request(wii_bt *bt, wii_bt_remote *remote, uint8_t ident,
                     const uint8_t *params, size_t length)
{
   if (length < 4) {
      return false;
   }
   const uint16_t dcid = get_le16(params);
   wii_bt_remote_channel *channel = find_channel(remote, dcid);
   if (!channel) {
      return false;
   }

   /* Accept the host's options unchanged and remember its MTU. */
   uint8_t response[6 + 64];
   size_t options = length - 4u;
   if (options > sizeof(response) - 6u) {
      options = sizeof(response) - 6u;
   }
   put_le16(response, channel->remote_cid);
   put_le16(response + 2, 0);
   put_le16(response + 4, 0); /* result: success */
   memcpy(response + 6, params + 4, options);

   size_t offset = 0;
   while (offset + 2u <= options) {
      const uint8_t type = response[6 + offset];
      const uint8_t option_length = response[6 + offset + 1u];
      if (offset + 2u + option_length > options) {
         break;
      }
      if (type == 0x01u && option_length >= 2u) {
         channel->remote_mtu = get_le16(response + 6 + offset + 2u);
      }
      offset += 2u + option_length;
   }

   channel->state = 2;
   return send_signal(bt, remote, L2CAP_CONFIG_RSP, ident, response, 6u + options);
}

static bool
l2cap_disconnect_request(wii_bt *bt, wii_bt_remote *remote, uint8_t ident,
                         const uint8_t *params, size_t length)
{
   if (length < 4) {
      return false;
   }
   wii_bt_remote_channel *channel = find_channel(remote, get_le16(params));
   if (channel) {
      channel->used = false;
   }
   return send_signal(bt, remote, L2CAP_DISCONNECT_RSP, ident, params, 4);
}

static bool
l2cap_signalling(wii_bt *bt, wii_bt_remote *remote, const uint8_t *data, size_t length)
{
   bool handled = false;
   while (length >= 4) {
      const uint8_t code = data[0];
      const uint8_t ident = data[1];
      const uint16_t command_length = get_le16(data + 2);
      if (length < 4u + command_length) {
         break;
      }
      const uint8_t *params = data + 4;
      switch (code) {
      case L2CAP_CONNECT_REQ:
         handled |= l2cap_connect_request(bt, remote, ident, params, command_length);
         break;
      case L2CAP_CONFIG_REQ:
         handled |= l2cap_config_request(bt, remote, ident, params, command_length);
         break;
      case L2CAP_CONFIG_RSP:
         if (command_length >= 6) {
            wii_bt_remote_channel *channel = find_channel(remote, get_le16(params));
            if (channel) {
               channel->state = 2;
               handled = true;
            }
         }
         break;
      case L2CAP_DISCONNECT_REQ:
         handled |= l2cap_disconnect_request(bt, remote, ident, params, command_length);
         break;
      default:
         break;
      }
      data += 4u + command_length;
      length -= 4u + command_length;
   }
   return handled;
}

/* HIDP payloads on a data channel; implemented with the HID layer below. */
static bool
l2cap_channel_input(wii_bt *bt, wii_bt_remote *remote, wii_bt_remote_channel *channel,
                    const uint8_t *data, size_t length)
{
   (void) bt;
   (void) remote;
   (void) channel;
   (void) data;
   (void) length;
   return false;
}

bool
wii_bt_remote_acl(wii_bt *bt, wii_bt_remote *remote, const uint8_t *packet, size_t length)
{
   if (!bt || !remote || !packet || !remote->connected || length < 4) {
      return false;
   }

   const uint16_t payload_length = get_le16(packet);
   const uint16_t cid = get_le16(packet + 2);
   if (payload_length > length - 4u) {
      return false;
   }
   const uint8_t *payload = packet + 4;
   if (cid == L2CAP_SIGNAL_CID) {
      return l2cap_signalling(bt, remote, payload, payload_length);
   }

   wii_bt_remote_channel *channel = find_channel(remote, cid);
   if (!channel) {
      return false;
   }
   return l2cap_channel_input(bt, remote, channel, payload, payload_length);
}
