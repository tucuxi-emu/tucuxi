/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/bt_remote.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool
bt_trace(void)
{
   static int enabled = -1;
   if (enabled < 0) {
      enabled = getenv("WII_BT_TRACE") != NULL;
   }
   return enabled != 0;
}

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
#define L2CAP_RESULT_PENDING 0x0001u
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

static void
reset_hid(wii_bt_remote *remote)
{
   remote->report_mode = 0;
   remote->leds = 0;
   remote->ir_enable = 0;
   remote->continuous = false;
   /* A sentinel, so the first update after a mode is set sends a report. */
   remote->last_sequence = 0xFFFFFFFFu;
   remote->reports_sent = 0;
   remote->status_sent = false;
}

void
wii_bt_remote_init(wii_bt_remote *remote, unsigned slot)
{
   if (!remote) {
      return;
   }
   memset(remote, 0, sizeof(*remote));
   memcpy(remote->bdaddr, s_nintendo_oui, sizeof(s_nintendo_oui));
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
   remote->slot = slot & 0x03u;
   remote->report_mode = 0;
   remote->leds = 0;
   remote->ir_enable = 0;
   remote->continuous = false;
   remote->last_buttons = 0;
   memset(remote->last_accel, 0, sizeof(remote->last_accel));
   remote->last_ir_valid = false;
   remote->last_ir[0] = 0;
   remote->last_ir[1] = 0;
   remote->last_sequence = 0;
   remote->reports_sent = 0;
   reset_channels(remote);
}

bool
wii_bt_remote_set_enabled(wii_bt_remote *remote, bool enabled)
{
   if (!remote) {
      return false;
   }
   if (enabled && !remote->enabled) {
      remote->refused = false;
   }
   if (!enabled) {
      remote->paging = false;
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
      reset_hid(remote);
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
   reset_hid(remote);
   /* A remote that paged the host opens the HID channels itself. */
   remote->opening_channels = remote->paging;
   remote->paging = false;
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
wii_bt_remote_reject(wii_bt *bt, wii_bt_remote *remote, const uint8_t bdaddr[6],
                     uint8_t reason)
{
   if (!bt || !bdaddr) {
      return;
   }
   if (remote && wii_bt_remote_matches(remote, bdaddr) && remote->paging) {
      remote->paging = false;
      remote->refused = true;
   }
   connection_complete(bt, 0, bdaddr, reason);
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

void
wii_bt_remote_clock_offset(wii_bt *bt, uint16_t handle)
{
   if (!bt) {
      return;
   }
   uint8_t params[5];
   params[0] = WII_BT_STATUS_SUCCESS;
   put_le16(params + 1, handle);
   put_le16(params + 3, 0x3818); /* the offset Dolphin reports */
   wii_bt_post_event(bt, WII_BT_EVT_READ_CLOCK_OFFSET_COMPLETE, params, sizeof(params));
}

void
wii_bt_remote_version(wii_bt *bt, uint16_t handle)
{
   if (!bt) {
      return;
   }
   uint8_t params[8];
   params[0] = WII_BT_STATUS_SUCCESS;
   put_le16(params + 1, handle);
   params[3] = 0x02;              /* LMP version 1.2 */
   put_le16(params + 4, 0x000F);  /* manufacturer: Broadcom */
   put_le16(params + 6, 0x0229);  /* LMP subversion, as Dolphin reports */
   wii_bt_post_event(bt, WII_BT_EVT_READ_REMOTE_VERSION_COMPLETE, params, sizeof(params));
}

void
wii_bt_remote_features(wii_bt *bt, uint16_t handle)
{
   if (!bt) {
      return;
   }
   /* The LMP feature mask Dolphin reports for a Wii Remote; byte 0 bit 7 is
    * sniff mode. */
   static const uint8_t features[8] = {0xBC, 0x02, 0x04, 0x38, 0x08, 0x00, 0x00, 0x00};
   uint8_t params[11];
   params[0] = WII_BT_STATUS_SUCCESS;
   put_le16(params + 1, handle);
   memcpy(params + 3, features, sizeof(features));
   wii_bt_post_event(bt, WII_BT_EVT_READ_REMOTE_FEATURES_COMPLETE, params, sizeof(params));
}

void
wii_bt_remote_sniff(wii_bt *bt, uint16_t handle, uint16_t interval)
{
   if (!bt) {
      return;
   }
   uint8_t params[6];
   params[0] = WII_BT_STATUS_SUCCESS;
   put_le16(params + 1, handle);
   params[3] = 0x02; /* current mode: sniff */
   put_le16(params + 4, interval);
   wii_bt_post_event(bt, WII_BT_EVT_MODE_CHANGE, params, sizeof(params));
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
      remote->opening_channels = false;
      remote->handle = 0;
      reset_channels(remote);
      reset_hid(remote);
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
l2cap_send_config_request(wii_bt *bt, wii_bt_remote *remote,
                          const wii_bt_remote_channel *channel, uint8_t ident);

static bool
l2cap_connect_request(wii_bt *bt, wii_bt_remote *remote, uint8_t ident,
                      const uint8_t *params, size_t length)
{
   if (length < 4) {
      return false;
   }
   const uint16_t psm = get_le16(params);
   const uint16_t scid = get_le16(params + 2);
   if (bt_trace()) {
      fprintf(stderr, "bt: l2cap connect psm=%04x scid=%04x\n", psm, scid);
   }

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
   const bool replied = send_signal(bt, remote, L2CAP_CONNECT_RSP, ident, response,
                                    sizeof(response));
   if (result == L2CAP_RESULT_SUCCESS) {
      /* Both sides configure the channel; a real remote sends its own
       * request instead of only answering the host's. */
      wii_bt_remote_channel *channel = find_channel(remote, dcid);
      if (channel) {
         l2cap_send_config_request(bt, remote, channel, (uint8_t) (ident + 1u));
      }
   }
   return replied;
}

/* Ask the host to configure our side of a channel, with the MTU a remote uses. */
static bool
l2cap_send_config_request(wii_bt *bt, wii_bt_remote *remote,
                          const wii_bt_remote_channel *channel, uint8_t ident)
{
   uint8_t request[8];
   put_le16(request, channel->remote_cid);
   put_le16(request + 2, 0);
   request[4] = 0x01; /* MTU option */
   request[5] = 0x02;
   put_le16(request + 6, 185);
   return send_signal(bt, remote, L2CAP_CONFIG_REQ, ident, request, sizeof(request));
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
      if (bt_trace()) {
         fprintf(stderr, "bt: l2cap signal code=%02x ident=%02x len=%u\n",
                 code, ident, command_length);
      }
      switch (code) {
      case L2CAP_CONNECT_REQ:
         handled |= l2cap_connect_request(bt, remote, ident, params, command_length);
         break;
      case L2CAP_CONNECT_RSP:
         if (command_length >= 8) {
            if (bt_trace()) {
               fprintf(stderr, "bt: connect rsp dcid=%04x scid=%04x result=%04x status=%04x\n",
                       get_le16(params), get_le16(params + 2),
                       get_le16(params + 4), get_le16(params + 6));
            }
            wii_bt_remote_channel *channel = find_channel(remote, get_le16(params + 2));
            const uint16_t result = get_le16(params + 4);
            if (channel && channel->state == 0) {
               handled = true;
               if (result == L2CAP_RESULT_SUCCESS) {
                  channel->remote_cid = get_le16(params);
                  channel->state = 1;
                  /* Configure our side now that the host named its channel. */
                  l2cap_send_config_request(bt, remote, channel, ++remote->signal_ident);
               } else if (result != L2CAP_RESULT_PENDING) {
                  channel->used = false;
                  remote->opening_channels = false;
               }
            }
         }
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

/* HIDP headers: transaction type in the high nibble, parameter in the low. */
#define HIDP_TRANS_HANDSHAKE 0x00u
#define HIDP_TRANS_DATA 0xA0u
#define HIDP_PARAM_INPUT 0x01u
#define HIDP_PARAM_OUTPUT 0x02u
#define HIDP_TRANS_SET_REPORT 0x50u
#define HIDP_TRANS_GET_REPORT 0x40u
#define HIDP_TRANS_SET_PROTOCOL 0x70u
#define HIDP_TRANS_GET_PROTOCOL 0x60u
#define HIDP_HANDSHAKE_SUCCESS 0x00u

/* EEPROM: the accelerometer calibration libogc reads at 0x16, and zeros
 * elsewhere. Values are Dolphin's defaults for a Wii Remote. */
static const uint8_t s_eeprom_calibration[10] = {
   0x80, 0x80, 0x80, 0x00, 0x9A, 0x9A, 0x9A, 0x00, 0x00, 0x00,
};

static uint8_t
eeprom_byte(uint32_t address)
{
   if (address >= 0x16u && address < 0x16u + sizeof(s_eeprom_calibration)) {
      return s_eeprom_calibration[address - 0x16u];
   }
   return 0;
}

/* A Nunchuk's identifier and calibration (WiiBrew "Wiimote/Extension
 * Controllers"): 0 g and 1 g for each axis with their low bits, then the
 * stick's largest, smallest and centre value for x and for y. They are the
 * model's units, WII_WPAD_NUNCHUK_ACCEL_1G and WII_WPAD_STICK_MAX. */
static const uint8_t s_nunchuk_identifier[6] = {0x00, 0x00, 0xA4, 0x20, 0x00, 0x00};
static const uint8_t s_nunchuk_calibration[14] = {
   0x80, 0x80, 0x80, 0x00, 0xB3, 0xB3, 0xB3, 0x00, 0xE0, 0x20, 0x80, 0xE0, 0x20, 0x80,
};

/* The extension's registers, 0xA40000-0xA400FF. */
static uint8_t
nunchuk_byte(const wii_bt_remote *remote, uint8_t address)
{
   if (address < sizeof(remote->nunchuk_data)) {
      return remote->nunchuk_data[address];
   }
   if (address >= 0x20u && address < 0x40u) { /* the calibration, twice */
      const unsigned at = address & 0x0Fu;
      if (at < sizeof(s_nunchuk_calibration)) {
         return s_nunchuk_calibration[at];
      }
      uint8_t sum = at == 14u ? 0x55u : 0xAAu;
      for (unsigned i = 0; i < sizeof(s_nunchuk_calibration); i++) {
         sum = (uint8_t) (sum + s_nunchuk_calibration[i]);
      }
      return sum;
   }
   if (address >= 0xFAu) {
      return s_nunchuk_identifier[address - 0xFAu];
   }
   return 0;
}

static bool
send_hidp(wii_bt *bt, const wii_bt_remote *remote, const wii_bt_remote_channel *channel,
          uint8_t header, const uint8_t *data, size_t length)
{
   if (!channel || length > WII_BT_ACL_MAX - 5u) {
      return false;
   }
   uint8_t payload[WII_BT_ACL_MAX];
   payload[0] = header;
   if (length) {
      memcpy(payload + 1, data, length);
   }
   /* An L2CAP packet names the receiver's channel: the host's. */
   return send_l2cap(bt, remote, channel->remote_cid, payload, length + 1u);
}

/* Core buttons as reports 0x20-0x22 carry them: the wire layout, without
 * the accelerometer bits the data reports add (see build_core). */
static void
core_buttons(uint8_t core[2], uint32_t buttons)
{
   core[0] = (uint8_t) (buttons & 0x1Fu);
   core[1] = (uint8_t) ((buttons >> 8) & 0x9Fu);
}

/* Answer a HIDP transaction on the control channel (SET_REPORT and the
 * protocol requests) with a successful handshake. */
static bool
hidp_handshake(wii_bt *bt, wii_bt_remote *remote)
{
   const wii_bt_remote_channel *control = find_channel_psm(remote, L2CAP_PSM_HID_CNTL);
   return send_hidp(bt, remote, control, HIDP_TRANS_HANDSHAKE | HIDP_HANDSHAKE_SUCCESS,
                    NULL, 0);
}

/* Acknowledge an output report with input report 0x22: buttons, the
 * report's ID and an error code (WiiBrew "Wiimote", 0x22). A remote sends it
 * when the report's acknowledge bit (bit 1 of its first byte) is set, and
 * always after a memory write. */
static bool
hidp_ack(wii_bt *bt, wii_bt_remote *remote, uint8_t report_id, uint8_t error)
{
   const wii_bt_remote_channel *intr = find_channel_psm(remote, L2CAP_PSM_HID_INTR);
   uint8_t report[5];
   report[0] = 0x22;
   core_buttons(report + 1, remote->last_buttons);
   report[3] = report_id;
   report[4] = error; /* 0 for success */
   return send_hidp(bt, remote, intr, HIDP_TRANS_DATA | HIDP_PARAM_INPUT, report,
                    sizeof(report));
}

/* Whether a memory address, as reports 0x16 and 0x17 give it, is a register of
 * something that is not there: an extension (0xA4xxxx) while none is plugged
 * in, or a MotionPlus (0xA6xxxx), which this remote does not have. */
static bool
register_absent(const wii_bt_remote *remote, uint32_t address)
{
   const uint32_t device = (address >> 16) & 0xFFu;
   return (address & 0x04000000u) != 0 &&
          (device == 0xA6u || (device == 0xA4u && !remote->nunchuk));
}

/* An accelerometer value as the remote sends it: ten bits, with 0 g where
 * the calibration in s_eeprom_calibration puts it. */
static uint16_t
raw_accel(int16_t value)
{
   const int raw = 0x200 + value;
   return (uint16_t) (raw < 0 ? 0 : (raw > 0x3FF ? 0x3FF : raw));
}

/* Core buttons with the accelerometer's low bits, in the remote's wire
 * layout (WiiBrew "Wiimote", core buttons). The model keeps the Wii U/SDK
 * mask, whose low byte is wire byte 0 (D-pad, +) and whose high byte is
 * wire byte 1 (2, 1, B, A, -, HOME). Byte 0 bits 5-6 carry X's two low
 * bits; byte 1 bits 5 and 6 carry bit 1 of Y and of Z. */
static void
build_core(uint8_t core[2], const wii_wpad_slot *slot, bool accel)
{
   const uint16_t x = accel ? raw_accel(slot->accel[0]) : 0;
   const uint16_t y = accel ? raw_accel(slot->accel[1]) : 0;
   const uint16_t z = accel ? raw_accel(slot->accel[2]) : 0;
   core[0] = (uint8_t) ((slot->buttons & 0x1Fu) | ((x & 0x03u) << 5));
   core[1] = (uint8_t) (((slot->buttons >> 8) & 0x9Fu) | (((y >> 1) & 0x01u) << 5) |
                        (((z >> 1) & 0x01u) << 6));
}

/* The IR camera's dots (WiiBrew "Wiimote", IR camera): 12 bytes are the
 * extended format, three bytes a dot with its size; 10 bytes the basic one,
 * five bytes for each two dots. A dot that is not seen is all ones. */
static void
build_ir(uint8_t *data, unsigned length, const wii_wpad_slot *slot)
{
   uint16_t x[WII_WPAD_IR_DOTS];
   uint16_t y[WII_WPAD_IR_DOTS];
   uint8_t size[WII_WPAD_IR_DOTS];
   for (unsigned i = 0; i < WII_WPAD_IR_DOTS; i++) {
      const wii_wpad_ir_dot *dot = &slot->dots[i];
      x[i] = dot->visible ? dot->x : 0x3FFu;
      y[i] = dot->visible ? dot->y : 0x3FFu;
      size[i] = dot->visible ? dot->size : 0x0Fu;
   }
   if (length == 12u) {
      for (unsigned i = 0; i < WII_WPAD_IR_DOTS; i++, data += 3) {
         data[0] = (uint8_t) x[i];
         data[1] = (uint8_t) y[i];
         data[2] = (uint8_t) (((y[i] >> 8) << 6) | ((x[i] >> 8) << 4) | size[i]);
      }
      return;
   }
   for (unsigned i = 0; i < WII_WPAD_IR_DOTS; i += 2, data += 5) {
      data[0] = (uint8_t) x[i];
      data[1] = (uint8_t) y[i];
      data[2] = (uint8_t) (((y[i] >> 8) << 6) | ((x[i] >> 8) << 4) |
                           ((y[i + 1] >> 8) << 2) | (x[i + 1] >> 8));
      data[3] = (uint8_t) x[i + 1];
      data[4] = (uint8_t) y[i + 1];
   }
}

/* The Nunchuk's data: stick, the accelerometer's high eight bits, and a
 * byte with its low bits and the buttons, which read 0 while held. */
static void
build_nunchuk(uint8_t data[6], const wii_wpad_slot *slot)
{
   const uint16_t x = raw_accel(slot->extension_accel[0]);
   const uint16_t y = raw_accel(slot->extension_accel[1]);
   const uint16_t z = raw_accel(slot->extension_accel[2]);
   data[0] = (uint8_t) (0x80 + slot->stick[0]);
   data[1] = (uint8_t) (0x80 + slot->stick[1]);
   data[2] = (uint8_t) (x >> 2);
   data[3] = (uint8_t) (y >> 2);
   data[4] = (uint8_t) (z >> 2);
   data[5] = (uint8_t) ((~slot->extension_buttons &
                         (WII_WPAD_EXT_BUTTON_Z | WII_WPAD_EXT_BUTTON_C)) |
                        ((x & 0x03u) << 2) | ((y & 0x03u) << 4) | ((z & 0x03u) << 6));
}

/* Input report 0x20: buttons, LEDs and flags, battery. */
static void
hidp_send_status(wii_bt *bt, wii_bt_remote *remote)
{
   uint8_t report[7];
   report[0] = 0x20;
   core_buttons(report + 1, remote->last_buttons);
   report[3] = (uint8_t) (((remote->leds & 0x0Fu) << 4) |
                          (remote->ir_enable == 0x03u ? 0x08u : 0u) |
                          (remote->nunchuk ? 0x02u : 0u));
   report[4] = 0;
   report[5] = 0;
   report[6] = 0xC0u;
   const wii_bt_remote_channel *channel = find_channel_psm(remote, L2CAP_PSM_HID_INTR);
   send_hidp(bt, remote, channel, HIDP_TRANS_DATA | HIDP_PARAM_INPUT, report,
             sizeof(report));
   remote->status_sent = true;
}

/* Data reports 0x30-0x37 (WiiBrew "Wiimote", data reporting): core buttons,
 * then in order the accelerometer (3 bytes), IR and extension bytes each
 * mode carries. The IR bytes are all ones while the camera is off, and the
 * extension bytes zero while none is plugged in and past its data. */
static bool
report_layout(uint8_t mode, unsigned *accel, unsigned *ir, unsigned *extension)
{
   static const uint8_t layouts[8][3] = {
      {0, 0, 0},   /* 0x30 buttons */
      {3, 0, 0},   /* 0x31 + accelerometer */
      {0, 0, 8},   /* 0x32 + 8 extension */
      {3, 12, 0},  /* 0x33 + accelerometer + 12 IR */
      {0, 0, 19},  /* 0x34 + 19 extension */
      {3, 0, 16},  /* 0x35 + accelerometer + 16 extension */
      {0, 10, 9},  /* 0x36 + 10 IR + 9 extension */
      {3, 10, 6},  /* 0x37 + accelerometer + 10 IR + 6 extension */
   };
   if (mode < 0x30u || mode > 0x37u) {
      return false;
   }
   *accel = layouts[mode - 0x30u][0];
   *ir = layouts[mode - 0x30u][1];
   *extension = layouts[mode - 0x30u][2];
   return true;
}

/* One data report in the mode the host asked for. */
static void
hidp_send_data(wii_bt *bt, wii_bt_remote *remote, const wii_wpad_slot *slot)
{
   const wii_bt_remote_channel *channel = find_channel_psm(remote, L2CAP_PSM_HID_INTR);
   unsigned accel = 0;
   unsigned ir = 0;
   unsigned extension = 0;
   if (!channel || !report_layout(remote->report_mode, &accel, &ir, &extension)) {
      return;
   }

   uint8_t report[1 + 2 + 3 + 12 + 19];
   uint8_t *data = report;
   *data++ = remote->report_mode;
   build_core(data, slot, accel != 0);
   data += 2;
   if (accel) {
      *data++ = (uint8_t) (raw_accel(slot->accel[0]) >> 2);
      *data++ = (uint8_t) (raw_accel(slot->accel[1]) >> 2);
      *data++ = (uint8_t) (raw_accel(slot->accel[2]) >> 2);
   }
   memset(data, 0xFF, ir);
   if (ir && remote->ir_enable == 0x03u) {
      build_ir(data, ir, slot);
   }
   data += ir;
   memset(data, 0x00, extension);
   if (extension && remote->nunchuk) {
      memcpy(data, remote->nunchuk_data, sizeof(remote->nunchuk_data));
   }
   data += extension;
   send_hidp(bt, remote, channel, HIDP_TRANS_DATA | HIDP_PARAM_INPUT, report,
             (size_t) (data - report));
}

static uint16_t
get_be16(const uint8_t *bytes)
{
   return (uint16_t) ((bytes[0] << 8) | bytes[1]);
}

/* Handle one output report (payload after the HIDP DATA header). */
static void
hidp_output_report(wii_bt *bt, wii_bt_remote *remote, const uint8_t *data, size_t length)
{
   if (length < 1) {
      return;
   }
   const uint8_t id = data[0];
   if (bt_trace()) {
      fprintf(stderr, "bt: report");
      for (size_t i = 0; i < length; i++) {
         fprintf(stderr, " %02x", data[i]);
      }
      fprintf(stderr, "\n");
   }
   const bool ack = length >= 2 && (data[1] & 0x02u) != 0;

   switch (id) {
   case 0x11: /* LEDs */
      if (length >= 2) {
         remote->leds = (uint8_t) ((data[1] >> 4) & 0x0Fu);
      }
      if (ack) {
         hidp_ack(bt, remote, id, 0);
      }
      break;
   case 0x12: /* report mode */
      if (length >= 3) {
         remote->continuous = (data[1] & 0x04u) != 0;
         const uint8_t mode = data[2];
         unsigned accel = 0;
         unsigned ir = 0;
         unsigned extension = 0;
         if (report_layout(mode, &accel, &ir, &extension)) {
            remote->report_mode = mode;
         }
      }
      if (ack) {
         hidp_ack(bt, remote, id, 0);
      }
      break;
   case 0x13: /* IR camera clock */
   case 0x1A: /* IR camera logic */
      if (length >= 2) {
         const uint8_t bit = id == 0x13 ? 0x01u : 0x02u;
         remote->ir_enable = (data[1] & 0x04u) ? (uint8_t) (remote->ir_enable | bit)
                                               : (uint8_t) (remote->ir_enable & ~bit);
      }
      if (ack) {
         hidp_ack(bt, remote, id, 0);
      }
      break;
   case 0x15: /* status request */
      /* The input state comes from the update call; answer with what we
       * know: buttons are read at update time, so use the last report. */
      hidp_send_status(bt, remote);
      break;
   case 0x17: /* read data */
      if (length >= 7) {
         const uint32_t address = ((uint32_t) data[1] << 24) | ((uint32_t) data[2] << 16) |
                                  ((uint32_t) data[3] << 8) | data[4];
         const uint16_t size = get_be16(data + 5);
         const wii_bt_remote_channel *channel = find_channel_psm(remote, L2CAP_PSM_HID_INTR);
         /* Bit 2 of the first byte selects the register space; otherwise
          * EEPROM, of which the host sees 0x0000-0x16FF. Reads past it fail
          * with error 8, and those of an absent device with error 7. Either
          * way one report. */
         uint8_t error = 0;
         const bool extension = (data[1] & 0x04u) != 0 &&
                                ((address >> 16) & 0xFFu) == 0xA4u;
         if ((data[1] & 0x04u) == 0) {
            if ((address & 0xFFFFu) + size > 0x1700u) {
               error = 8;
            }
         } else if (register_absent(remote, address)) {
            error = 7;
         }
         if (error) {
            uint8_t report[22];
            memset(report, 0, sizeof(report));
            report[0] = 0x21;
            core_buttons(report + 1, remote->last_buttons);
            const uint32_t chunk = size == 0 ? 1u : (size < 16u ? size : 16u);
            report[3] = (uint8_t) ((((chunk - 1u) << 4) & 0xF0u) | error);
            report[4] = (uint8_t) ((address >> 8) & 0xFFu);
            report[5] = (uint8_t) (address & 0xFFu);
            send_hidp(bt, remote, channel, HIDP_TRANS_DATA | HIDP_PARAM_INPUT, report,
                      sizeof(report));
            break;
         }
         /* Report 0x21: buttons, size-1 and error, the address's low 16
          * bits, then always 16 data bytes, zero-padded; a longer read
          * comes back in several reports. */
         for (uint32_t done = 0; done < size || (size == 0 && done == 0); done += 16u) {
            const uint32_t chunk = size - done < 16u ? size - done : 16u;
            const uint32_t at = address + done;
            uint8_t report[22];
            memset(report, 0, sizeof(report));
            report[0] = 0x21;
            core_buttons(report + 1, remote->last_buttons);
            report[3] = (uint8_t) (((chunk ? chunk - 1u : 0u) << 4) & 0xF0u);
            report[4] = (uint8_t) ((at >> 8) & 0xFFu);
            report[5] = (uint8_t) (at & 0xFFu);
            for (uint32_t i = 0; i < chunk; i++) {
               report[6 + i] = extension ? nunchuk_byte(remote, (uint8_t) (at + i))
                                         : eeprom_byte(at + i);
            }
            send_hidp(bt, remote, channel, HIDP_TRANS_DATA | HIDP_PARAM_INPUT, report,
                      sizeof(report));
            if (size == 0) {
               break;
            }
         }
      }
      break;
   case 0x16: /* write memory: nothing is stored, but a write is always
               * acknowledged, with error 7 if nothing is there */
      hidp_ack(bt, remote, id,
               length >= 5 && register_absent(remote, (uint32_t) data[1] << 24 |
                                                         (uint32_t) data[2] << 16)
                  ? 7u
                  : 0u);
      break;
   default: /* rumble, speaker: acknowledged on request */
      if (ack) {
         hidp_ack(bt, remote, id, 0);
      }
      break;
   }
}
/* HIDP payloads on a data channel. */
static bool
l2cap_channel_input(wii_bt *bt, wii_bt_remote *remote, wii_bt_remote_channel *channel,
                    const uint8_t *data, size_t length)
{
   if (length < 1) {
      return false;
   }
   const uint8_t header = data[0];
   const uint8_t transaction = header & 0xF0u;

   if (channel->psm == L2CAP_PSM_HID_CNTL) {
      if (transaction == HIDP_TRANS_SET_REPORT) {
         if ((header & 0x0Fu) == HIDP_PARAM_OUTPUT && length > 1) {
            hidp_output_report(bt, remote, data + 1, length - 1);
         }
         return hidp_handshake(bt, remote);
      }
      if (transaction == HIDP_TRANS_SET_PROTOCOL ||
          transaction == HIDP_TRANS_GET_PROTOCOL) {
         return hidp_handshake(bt, remote);
      }
      return false;
   }

   if (channel->psm == L2CAP_PSM_HID_INTR) {
      if (transaction == HIDP_TRANS_DATA &&
          (header & 0x0Fu) == HIDP_PARAM_OUTPUT) {
         hidp_output_report(bt, remote, data + 1, length - 1);
         return true;
      }
   }
   return false;
}

/* Page the host: what a paired remote does when it is switched on. */
static void
page_host(wii_bt *bt, wii_bt_remote *remote)
{
   if (!remote->enabled || remote->paging || remote->refused ||
       (bt->scan_enable & 0x02u) == 0) {
      return;
   }
   uint8_t params[10];
   memcpy(params, remote->bdaddr, 6);
   memcpy(params + 6, remote->class_of_device, 3);
   params[9] = WII_BT_LINK_ACL;
   if (bt_trace()) {
      fprintf(stderr, "bt: remote pages the host\n");
   }
   remote->paging = wii_bt_post_event(bt, WII_BT_EVT_CONNECTION_REQUEST, params,
                                      sizeof(params));
}

/* Ask the host for a channel to @p psm. */
static void
open_channel(wii_bt *bt, wii_bt_remote *remote, uint16_t psm)
{
   wii_bt_remote_channel *channel = alloc_channel(remote, psm, 0);
   if (!channel) {
      remote->opening_channels = false;
      return;
   }
   channel->state = 0; /* waiting for the host's Connection Response */
   uint8_t request[4];
   put_le16(request, psm);
   put_le16(request + 2, channel->local_cid);
   remote->signal_ident++;
   if (remote->signal_ident == 0) {
      remote->signal_ident = 1;
   }
   if (bt_trace()) {
      fprintf(stderr, "bt: remote opens psm=%04x\n", psm);
   }
   send_signal(bt, remote, L2CAP_CONNECT_REQ, remote->signal_ident, request,
               sizeof(request));
}

/* HID control first, then HID interrupt once control is configured. */
static void
open_hid_channels(wii_bt *bt, wii_bt_remote *remote)
{
   if (bt->events.count != 0) {
      return; /* the host has not seen Connection Complete yet */
   }
   const wii_bt_remote_channel *control = find_channel_psm(remote, L2CAP_PSM_HID_CNTL);
   if (!control) {
      open_channel(bt, remote, L2CAP_PSM_HID_CNTL);
      return;
   }
   if (control->state != 2) {
      return;
   }
   const wii_bt_remote_channel *intr = find_channel_psm(remote, L2CAP_PSM_HID_INTR);
   if (!intr) {
      open_channel(bt, remote, L2CAP_PSM_HID_INTR);
   } else if (intr->state == 2) {
      remote->opening_channels = false;
   }
}

/* Whether the model's slot differs from what the remote last reported. */
static bool
input_changed(const wii_bt_remote *remote, const wii_wpad_slot *slot)
{
   return remote->last_sequence != slot->sequence ||
          remote->last_buttons != slot->buttons ||
          remote->last_accel[0] != slot->accel[0] ||
          remote->last_accel[1] != slot->accel[1] ||
          remote->last_accel[2] != slot->accel[2] ||
          remote->last_ir_valid != slot->ir_valid ||
          remote->last_ir[0] != slot->ir[0] ||
          remote->last_ir[1] != slot->ir[1];
}

/* Whether a Nunchuk was plugged in or pulled out since the host was told.
 * Other extensions are not emulated: the host sees none. */
static bool
nunchuk_changed(const wii_bt_remote *remote, const wii_wpad *wpad)
{
   if (remote->slot >= WII_WPAD_MAX_SLOTS) {
      return false;
   }
   const wii_wpad_slot *slot = &wpad->slots[remote->slot];
   return slot->connected &&
          remote->nunchuk != (slot->extension == WII_WPAD_EXT_NUNCHUK);
}

/* Take over the Nunchuk's state. A host that already knows about the
 * remote's extension is told of a change by a status report, after which a
 * remote sends no data until the host sets the report mode again. */
static void
update_nunchuk(wii_bt *bt, wii_bt_remote *remote, const wii_wpad *wpad)
{
   if (remote->slot >= WII_WPAD_MAX_SLOTS) {
      return;
   }
   if (nunchuk_changed(remote, wpad)) {
      remote->nunchuk = !remote->nunchuk;
      if (remote->connected && remote->status_sent) {
         remote->report_mode = 0;
         hidp_send_status(bt, remote);
      }
   }
   build_nunchuk(remote->nunchuk_data, &wpad->slots[remote->slot]);
}

uint64_t
wii_bt_remote_next_update(const wii_bt *bt, wii_bt_remote *remote, const wii_wpad *wpad)
{
   if (!bt || !remote) {
      return UINT64_MAX;
   }
   /* Each test mirrors one in page_host, open_hid_channels and
    * wii_bt_remote_update below; keep them together. */
   if (wpad && nunchuk_changed(remote, wpad)) {
      return 0;
   }
   if (!remote->connected) {
      return remote->enabled && !remote->paging && !remote->refused &&
                   (bt->scan_enable & 0x02u) != 0
                ? 0
                : UINT64_MAX;
   }
   if (remote->opening_channels && bt->events.count == 0) {
      const wii_bt_remote_channel *control = find_channel_psm(remote, L2CAP_PSM_HID_CNTL);
      if (!control) {
         return 0;
      }
      if (control->state == 2) {
         const wii_bt_remote_channel *intr = find_channel_psm(remote, L2CAP_PSM_HID_INTR);
         if (!intr || intr->state == 2) {
            return 0;
         }
      }
   }
   if (!wpad || remote->report_mode == 0 || remote->slot >= WII_WPAD_MAX_SLOTS) {
      return UINT64_MAX;
   }
   const wii_bt_remote_channel *intr = find_channel_psm(remote, L2CAP_PSM_HID_INTR);
   const wii_wpad_slot *slot = &wpad->slots[remote->slot];
   if (!intr || intr->state != 2 || !slot->connected) {
      return UINT64_MAX;
   }
   if (remote->reports_sent < 8u || input_changed(remote, slot)) {
      return 0;
   }
   return remote->continuous && bt->tb ? remote->next_report_tb : UINT64_MAX;
}

void
wii_bt_remote_update(wii_bt *bt, wii_bt_remote *remote, const wii_wpad *wpad)
{
   if (!bt || !remote) {
      return;
   }
   if (wpad) {
      update_nunchuk(bt, remote, wpad);
   }
   if (!remote->connected) {
      page_host(bt, remote);
      return;
   }
   if (remote->opening_channels) {
      open_hid_channels(bt, remote);
   }
   if (!wpad || remote->report_mode == 0) {
      return;
   }
   if (remote->slot >= WII_WPAD_MAX_SLOTS) {
      return;
   }
   const wii_bt_remote_channel *intr = find_channel_psm(remote, L2CAP_PSM_HID_INTR);
   if (!intr || intr->state != 2) {
      if (bt_trace()) {
         static unsigned shown;
         if (shown++ < 5u) {
            fprintf(stderr, "bt: update waiting intr=%p state=%u\n",
                    (const void *) intr, intr ? intr->state : 0u);
         }
      }
      return;
   }
   const wii_wpad_slot *slot = &wpad->slots[remote->slot];
   if (!slot->connected) {
      return;
   }

   const bool changed = input_changed(remote, slot);
   /* In continuous mode a remote reports at its own pace. */
   const bool due = remote->continuous && bt->tb && *bt->tb >= remote->next_report_tb;
   /* After a mode is set, send a few reports even without a change: the host
    * is still finishing its handshake and may discard the first one. */
   if (!changed && !due && remote->reports_sent >= 8u) {
      return;
   }
   if (bt->tb) {
      remote->next_report_tb = *bt->tb + WII_BT_REMOTE_REPORT_INTERVAL;
   }

   remote->last_sequence = slot->sequence;
   remote->last_buttons = slot->buttons;
   remote->last_accel[0] = slot->accel[0];
   remote->last_accel[1] = slot->accel[1];
   remote->last_accel[2] = slot->accel[2];
   remote->last_ir_valid = slot->ir_valid;
   remote->last_ir[0] = slot->ir[0];
   remote->last_ir[1] = slot->ir[1];
   hidp_send_data(bt, remote, slot);
   remote->reports_sent++;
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
   if (bt_trace()) {
      fprintf(stderr, "bt: acl in cid=%04x payload=%u\n", cid, payload_length);
   }
   if (cid == L2CAP_SIGNAL_CID) {
      return l2cap_signalling(bt, remote, payload, payload_length);
   }

   wii_bt_remote_channel *channel = find_channel(remote, cid);
   if (!channel) {
      return false;
   }
   return l2cap_channel_input(bt, remote, channel, payload, payload_length);
}
