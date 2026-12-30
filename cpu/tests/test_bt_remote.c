/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <string.h>

#include "wii/bt.h"
#include "wii/bt_remote.h"
#include "wii/types.h"
#include "wii/wpad.h"

/* Send one HCI command: opcode, parameter length, parameters. */
static bool
send_command(wii_bt *bt, uint16_t opcode, const uint8_t *params, uint8_t length)
{
   uint8_t packet[3 + 255];
   packet[0] = (uint8_t) (opcode & 0xFFu);
   packet[1] = (uint8_t) (opcode >> 8);
   packet[2] = length;
   if (length) {
      memcpy(packet + 3, params, length);
   }
   return wii_bt_hci_command(bt, packet, 3u + length);
}

static size_t
pop_event(wii_bt *bt, uint8_t *event)
{
   size_t length = 0;
   WII_CHECK(wii_bt_pop(&bt->events, event, WII_BT_EVENT_MAX, &length));
   return length;
}

static void
expect_command_status(wii_bt *bt, uint16_t opcode)
{
   uint8_t event[WII_BT_EVENT_MAX];
   const size_t length = pop_event(bt, event);
   WII_CHECK_U32(length, 6u);
   WII_CHECK_U32(event[0], WII_BT_EVT_COMMAND_STATUS);
   WII_CHECK_U32(event[1], 4u);
   WII_CHECK_U32(event[2], WII_BT_STATUS_SUCCESS);
   WII_CHECK_U32(event[3], 1u);
   WII_CHECK_U32(event[4] | (event[5] << 8), opcode);
}

WII_TEST(bt_remote_defaults)
{
   wii_bt_remote remote;
   wii_bt_remote_init(&remote, 1);

   WII_CHECK_U32(remote.bdaddr[0], 0x32u); /* Nintendo OUI, wire order */
   WII_CHECK_U32(remote.bdaddr[1], 0x1Fu);
   WII_CHECK_U32(remote.bdaddr[2], 0x00u);
   WII_CHECK_U32(remote.class_of_device[0], 0x00u);
   WII_CHECK_U32(remote.class_of_device[1], 0x04u);
   WII_CHECK_U32(remote.class_of_device[2], 0x48u);
   WII_CHECK(strcmp(remote.name, "Nintendo RVL-CNT-01") == 0);
   WII_CHECK(!remote.enabled);
   WII_CHECK(!remote.connected);

   WII_CHECK(wii_bt_remote_set_enabled(&remote, true));
   WII_CHECK(remote.enabled);
   WII_CHECK(wii_bt_remote_matches(&remote, remote.bdaddr));
   const uint8_t other[6] = {0, 0, 0, 0, 0, 0};
   WII_CHECK(!wii_bt_remote_matches(&remote, other));
   WII_CHECK(!wii_bt_remote_set_enabled(NULL, true));
}

WII_TEST(bt_remote_answers_inquiry)
{
   wii_bt bt;
   wii_bt_remote remote;
   uint8_t event[WII_BT_EVENT_MAX];

   wii_bt_init(&bt);
   wii_bt_remote_init(&remote, 0);
   wii_bt_attach_remote(&bt, &remote);
   WII_CHECK(wii_bt_remote_set_enabled(&remote, true));

   /* Inquiry: general LAP, 8 x 1.28 s, unlimited responses. */
   const uint8_t inquiry[5] = {0x33, 0x8B, 0x9E, 0x08, 0x00};
   WII_CHECK(send_command(&bt, WII_BT_OP_INQUIRY, inquiry, sizeof(inquiry)));
   expect_command_status(&bt, WII_BT_OP_INQUIRY);

   size_t length = pop_event(&bt, event);
   WII_CHECK_U32(length, 17u);
   WII_CHECK_U32(event[0], WII_BT_EVT_INQUIRY_RESULT);
   WII_CHECK_U32(event[1], 15u);
   WII_CHECK_U32(event[2], 1u);
   WII_CHECK(memcmp(event + 3, remote.bdaddr, 6) == 0);
   WII_CHECK_U32(event[9], 0x01u); /* page scan repetition mode */
   WII_CHECK(memcmp(event + 11, remote.class_of_device, 3) == 0);

   length = pop_event(&bt, event);
   WII_CHECK_U32(length, 4u);
   WII_CHECK_U32(event[0], WII_BT_EVT_INQUIRY_COMPLETE);
   WII_CHECK_U32(event[1], 2u);
   WII_CHECK_U32(event[2], WII_BT_STATUS_SUCCESS);
   WII_CHECK_U32(event[3], 1u);

   WII_CHECK_U32(bt.events.count, 0u);
}

WII_TEST(bt_remote_disabled_is_invisible)
{
   wii_bt bt;
   wii_bt_remote remote;
   uint8_t event[WII_BT_EVENT_MAX];

   wii_bt_init(&bt);
   wii_bt_remote_init(&remote, 2);
   wii_bt_attach_remote(&bt, &remote);

   const uint8_t inquiry[5] = {0x33, 0x8B, 0x9E, 0x08, 0x00};
   WII_CHECK(send_command(&bt, WII_BT_OP_INQUIRY, inquiry, sizeof(inquiry)));
   expect_command_status(&bt, WII_BT_OP_INQUIRY);

   /* No Inquiry Result: straight to Inquiry Complete with no responses. */
   const size_t length = pop_event(&bt, event);
   WII_CHECK_U32(length, 4u);
   WII_CHECK_U32(event[0], WII_BT_EVT_INQUIRY_COMPLETE);
   WII_CHECK_U32(event[1], 2u);
   WII_CHECK_U32(event[2], WII_BT_STATUS_SUCCESS);
   WII_CHECK_U32(event[3], 0u);
   WII_CHECK_U32(bt.events.count, 0u);
}

WII_TEST(bt_remote_name_request)
{
   wii_bt bt;
   wii_bt_remote remote;
   uint8_t event[WII_BT_EVENT_MAX];

   wii_bt_init(&bt);
   wii_bt_remote_init(&remote, 3);
   wii_bt_attach_remote(&bt, &remote);
   WII_CHECK(wii_bt_remote_set_enabled(&remote, true));

   uint8_t request[10];
   memcpy(request, remote.bdaddr, 6);
   memset(request + 6, 0, 4);
   WII_CHECK(send_command(&bt, WII_BT_OP_REMOTE_NAME_REQUEST, request, sizeof(request)));
   expect_command_status(&bt, WII_BT_OP_REMOTE_NAME_REQUEST);

   const size_t length = pop_event(&bt, event);
   WII_CHECK_U32(length, WII_BT_EVENT_MAX);
   WII_CHECK_U32(event[0], WII_BT_EVT_REMOTE_NAME_COMPLETE);
   WII_CHECK_U32(event[1], 255u);
   WII_CHECK_U32(event[2], WII_BT_STATUS_SUCCESS);
   WII_CHECK(memcmp(event + 3, remote.bdaddr, 6) == 0);
   WII_CHECK(strcmp((const char *) event + 9, "Nintendo RVL-CNT-01") == 0);
   /* The name field is the full 248-byte HCI field. */
   WII_CHECK_U32(event[9 + strlen("Nintendo RVL-CNT-01")], 0u);
}

WII_TEST(bt_remote_rejects_other_address)
{
   wii_bt bt;
   wii_bt_remote remote;
   uint8_t event[WII_BT_EVENT_MAX];

   wii_bt_init(&bt);
   wii_bt_remote_init(&remote, 0);
   wii_bt_attach_remote(&bt, &remote);
   WII_CHECK(wii_bt_remote_set_enabled(&remote, true));

   const uint8_t other[10] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0, 0, 0, 0};
   WII_CHECK(send_command(&bt, WII_BT_OP_REMOTE_NAME_REQUEST, other, sizeof(other)));
   expect_command_status(&bt, WII_BT_OP_REMOTE_NAME_REQUEST);

   const size_t length = pop_event(&bt, event);
   WII_CHECK_U32(length, WII_BT_EVENT_MAX);
   WII_CHECK_U32(event[2], 0x01u); /* unknown address */
   WII_CHECK(memcmp(event + 3, other, 6) == 0);
}

WII_TEST(bt_remote_inquiry_cancel_completes)
{
   wii_bt bt;
   wii_bt_init(&bt);

   WII_CHECK(send_command(&bt, WII_BT_OP_INQUIRY_CANCEL, NULL, 0));
   uint8_t event[WII_BT_EVENT_MAX];
   const size_t length = pop_event(&bt, event);
   WII_CHECK_U32(length, 6u);
   WII_CHECK_U32(event[0], WII_BT_EVT_COMMAND_COMPLETE);
   WII_CHECK_U32(event[5], WII_BT_STATUS_SUCCESS);
}

/* Create Connection parameters: address, packet type, page scan modes,
 * clock offset, allow role switch. */
static void
create_connection_params(uint8_t params[13], const uint8_t bdaddr[6])
{
   memcpy(params, bdaddr, 6);
   params[6] = 0x18;
   params[7] = 0xCC;
   params[8] = 0x01;
   params[9] = 0x00;
   params[10] = 0x00;
   params[11] = 0x00;
   params[12] = 0x01;
}

WII_TEST(bt_remote_connects_and_authenticates)
{
   wii_bt bt;
   wii_bt_remote remote;
   uint8_t event[WII_BT_EVENT_MAX];
   uint8_t params[13];

   wii_bt_init(&bt);
   wii_bt_remote_init(&remote, 0);
   wii_bt_attach_remote(&bt, &remote);
   WII_CHECK(wii_bt_remote_set_enabled(&remote, true));

   create_connection_params(params, remote.bdaddr);
   WII_CHECK(send_command(&bt, WII_BT_OP_CREATE_CONNECTION, params, sizeof(params)));
   expect_command_status(&bt, WII_BT_OP_CREATE_CONNECTION);

   size_t length = pop_event(&bt, event);
   WII_CHECK_U32(length, 13u);
   WII_CHECK_U32(event[0], WII_BT_EVT_CONNECTION_COMPLETE);
   WII_CHECK_U32(event[1], 11u);
   WII_CHECK_U32(event[2], WII_BT_STATUS_SUCCESS);
   WII_CHECK_U32(event[3] | (event[4] << 8), 1u); /* connection handle */
   WII_CHECK(memcmp(event + 5, remote.bdaddr, 6) == 0);
   WII_CHECK_U32(event[11], WII_BT_LINK_ACL);
   WII_CHECK_U32(event[12], 0u);
   WII_CHECK(remote.connected);
   WII_CHECK_U32(remote.handle, 1u);

   const uint8_t handle[2] = {0x01, 0x00};
   WII_CHECK(send_command(&bt, WII_BT_OP_AUTHENTICATION_REQUESTED, handle, sizeof(handle)));
   expect_command_status(&bt, WII_BT_OP_AUTHENTICATION_REQUESTED);
   length = pop_event(&bt, event);
   WII_CHECK_U32(length, 5u);
   WII_CHECK_U32(event[0], WII_BT_EVT_AUTHENTICATION_COMPLETE);
   WII_CHECK_U32(event[2], WII_BT_STATUS_SUCCESS);
   WII_CHECK_U32(event[3] | (event[4] << 8), 1u);

   const uint8_t encrypt[3] = {0x01, 0x00, 0x01};
   WII_CHECK(send_command(&bt, WII_BT_OP_SET_CONNECTION_ENCRYPTION, encrypt, sizeof(encrypt)));
   expect_command_status(&bt, WII_BT_OP_SET_CONNECTION_ENCRYPTION);
   length = pop_event(&bt, event);
   WII_CHECK_U32(length, 6u);
   WII_CHECK_U32(event[0], WII_BT_EVT_ENCRYPTION_CHANGE);
   WII_CHECK_U32(event[5], 1u);

   const uint8_t disconnect[3] = {0x01, 0x00, 0x13};
   WII_CHECK(send_command(&bt, WII_BT_OP_DISCONNECT, disconnect, sizeof(disconnect)));
   expect_command_status(&bt, WII_BT_OP_DISCONNECT);
   length = pop_event(&bt, event);
   WII_CHECK_U32(length, 6u);
   WII_CHECK_U32(event[0], WII_BT_EVT_DISCONNECT_COMPLETE);
   WII_CHECK_U32(event[2], WII_BT_STATUS_SUCCESS);
   WII_CHECK_U32(event[5], 0x13u);
   WII_CHECK(!remote.connected);
   WII_CHECK_U32(remote.handle, 0u);
}

WII_TEST(bt_remote_page_times_out_for_strangers)
{
   wii_bt bt;
   wii_bt_remote remote;
   uint8_t event[WII_BT_EVENT_MAX];
   uint8_t params[13];

   wii_bt_init(&bt);
   wii_bt_remote_init(&remote, 0);
   wii_bt_attach_remote(&bt, &remote);
   WII_CHECK(wii_bt_remote_set_enabled(&remote, true));

   const uint8_t stranger[6] = {0x06, 0x05, 0x04, 0x03, 0x02, 0x01};
   create_connection_params(params, stranger);
   WII_CHECK(send_command(&bt, WII_BT_OP_CREATE_CONNECTION, params, sizeof(params)));
   expect_command_status(&bt, WII_BT_OP_CREATE_CONNECTION);

   const size_t length = pop_event(&bt, event);
   WII_CHECK_U32(length, 13u);
   WII_CHECK_U32(event[0], WII_BT_EVT_CONNECTION_COMPLETE);
   WII_CHECK_U32(event[2], WII_BT_STATUS_CONNECTION_TIMEOUT);
   WII_CHECK(memcmp(event + 5, stranger, 6) == 0);
   WII_CHECK(!remote.connected);
}

WII_TEST(bt_remote_accepts_remote_initiated_connection)
{
   wii_bt bt;
   wii_bt_remote remote;
   uint8_t event[WII_BT_EVENT_MAX];

   wii_bt_init(&bt);
   wii_bt_remote_init(&remote, 0);
   wii_bt_attach_remote(&bt, &remote);
   WII_CHECK(wii_bt_remote_set_enabled(&remote, true));

   uint8_t accept[7];
   memcpy(accept, remote.bdaddr, 6);
   accept[6] = 0x00; /* host wants to be slave */
   WII_CHECK(send_command(&bt, WII_BT_OP_ACCEPT_CONNECTION, accept, sizeof(accept)));
   expect_command_status(&bt, WII_BT_OP_ACCEPT_CONNECTION);

   size_t length = pop_event(&bt, event);
   WII_CHECK_U32(length, 10u);
   WII_CHECK_U32(event[0], WII_BT_EVT_ROLE_CHANGE);
   WII_CHECK_U32(event[1], 8u);
   WII_CHECK_U32(event[9], 0x01u); /* new role: slave */

   length = pop_event(&bt, event);
   WII_CHECK_U32(length, 13u);
   WII_CHECK_U32(event[0], WII_BT_EVT_CONNECTION_COMPLETE);
   WII_CHECK_U32(event[2], WII_BT_STATUS_SUCCESS);
   WII_CHECK(remote.connected);
}

/* Send one ACL packet from the host: handle, L2CAP length, channel, payload. */
static bool
send_acl(wii_bt *bt, uint16_t handle, uint16_t cid, const uint8_t *payload, size_t length)
{
   uint8_t packet[8 + WII_BT_ACL_MAX];
   packet[0] = (uint8_t) (handle & 0xFFu);
   packet[1] = (uint8_t) ((handle >> 8) | 0x20u); /* packet boundary: start */
   packet[2] = (uint8_t) ((length + 4u) & 0xFFu);
   packet[3] = (uint8_t) ((length + 4u) >> 8);
   packet[4] = (uint8_t) (length & 0xFFu);
   packet[5] = (uint8_t) (length >> 8);
   packet[6] = (uint8_t) (cid & 0xFFu);
   packet[7] = (uint8_t) (cid >> 8);
   memcpy(packet + 8, payload, length);
   return wii_bt_acl_out(bt, packet, length + 8u);
}

/* Pop the next ACL packet and check its L2CAP and signalling headers.
 * Returns a pointer to the command parameters. */
static const uint8_t *
pop_signal(wii_bt *bt, uint8_t expected_code, uint8_t expected_ident,
           size_t *command_length, uint8_t *packet)
{
   size_t length = 0;
   WII_CHECK(wii_bt_pop(&bt->acl_in, packet, WII_BT_ACL_MAX, &length));
   WII_CHECK(length >= 12u);
   WII_CHECK_U32(packet[1], 0x20u); /* packet boundary: start */
   WII_CHECK_U32(packet[6] | (packet[7] << 8), 0x0001u); /* signalling CID */
   WII_CHECK_U32(packet[8], expected_code);
   if (expected_ident) {
      WII_CHECK_U32(packet[9], expected_ident);
   }
   *command_length = (size_t) (packet[10] | (packet[11] << 8));
   return packet + 12;
}

static void
connect_test_remote(wii_bt *bt, wii_bt_remote *remote)
{
   wii_bt_init(bt);
   wii_bt_remote_init(remote, 0);
   wii_bt_attach_remote(bt, remote);
   WII_CHECK(wii_bt_remote_set_enabled(remote, true));
   WII_CHECK(wii_bt_remote_connect(bt, remote, remote->bdaddr));
   uint8_t event[WII_BT_EVENT_MAX];
   size_t event_length = 0;
   WII_CHECK(wii_bt_pop(&bt->events, event, sizeof(event), &event_length));
}

/* Open a channel from the host and drive the full setup: Connect Request,
 * Connect Response, our Configuration Request, the host's Configuration
 * Request and Configuration Response. Returns our local channel. */
static uint16_t
open_hid_channel(wii_bt *bt, uint16_t psm, uint16_t scid)
{
   uint8_t connect[] = {0x02, (uint8_t) scid, 0x04, 0x00,
                        (uint8_t) (psm & 0xFFu), (uint8_t) (psm >> 8),
                        (uint8_t) scid, 0x00};
   WII_CHECK(send_acl(bt, 1, 0x0001, connect, sizeof(connect)));

   uint8_t packet[WII_BT_ACL_MAX];
   size_t command_length = 0;
   const uint8_t *rsp = pop_signal(bt, 0x03u, (uint8_t) scid, &command_length, packet);
   const uint16_t local = (uint16_t) (rsp[0] | (rsp[1] << 8));

   /* We configure our side of the channel right after accepting it. */
   rsp = pop_signal(bt, 0x04u, 0x00u, &command_length, packet);
   WII_CHECK_U32(command_length, 8u);
   WII_CHECK_U32(rsp[0] | (rsp[1] << 8), scid);
   WII_CHECK_U32(rsp[4], 0x01u); /* MTU option */
   WII_CHECK_U32(rsp[6] | (rsp[7] << 8), 185u);

   uint8_t config[] = {0x04, (uint8_t) scid, 0x08, 0x00,
                       (uint8_t) (local & 0xFFu), (uint8_t) (local >> 8),
                       0x00, 0x00, 0x01, 0x02, 0xB9, 0x00};
   WII_CHECK(send_acl(bt, 1, 0x0001, config, sizeof(config)));
   pop_signal(bt, 0x05u, (uint8_t) scid, &command_length, packet);
   return local;
}

WII_TEST(bt_remote_l2cap_accepts_hid_channels)
{
   wii_bt bt;
   wii_bt_remote remote;
   connect_test_remote(&bt, &remote);

   const uint16_t control = open_hid_channel(&bt, 0x0011u, 0x41u);
   WII_CHECK_U32(control, 0x0040u);
   WII_CHECK_U32(remote.channels[0].used, 1u);
   WII_CHECK_U32(remote.channels[0].psm, 0x0011u);
   WII_CHECK_U32(remote.channels[0].remote_cid, 0x0041u);
   WII_CHECK_U32(remote.channels[0].remote_mtu, 185u);
   WII_CHECK_U32(remote.channels[0].state, 2u);
   WII_CHECK_U32(bt.acl_in.count, 0u);
}

WII_TEST(bt_remote_l2cap_refuses_a_second_channel_for_a_psm)
{
   wii_bt bt;
   wii_bt_remote remote;
   connect_test_remote(&bt, &remote);
   open_hid_channel(&bt, 0x0011u, 0x41u);

   const uint8_t duplicate[] = {0x02, 0x43, 0x04, 0x00, 0x11, 0x00, 0x43, 0x00};
   WII_CHECK(send_acl(&bt, 1, 0x0001, duplicate, sizeof(duplicate)));
   uint8_t packet[WII_BT_ACL_MAX];
   size_t command_length = 0;
   const uint8_t *rsp = pop_signal(&bt, 0x03u, 0x43u, &command_length, packet);
   WII_CHECK_U32(rsp[0] | (rsp[1] << 8), 0u); /* no channel */
   WII_CHECK_U32(rsp[4] | (rsp[5] << 8), 0x0004u); /* no resources */
}

WII_TEST(bt_remote_l2cap_disconnects_a_channel)
{
   wii_bt bt;
   wii_bt_remote remote;
   connect_test_remote(&bt, &remote);
   const uint16_t intr = open_hid_channel(&bt, 0x0013u, 0x42u);

   const uint8_t disconnect[] = {0x06, 0x42, 0x04, 0x00,
                                 (uint8_t) (intr & 0xFFu), (uint8_t) (intr >> 8),
                                 0x42, 0x00};
   WII_CHECK(send_acl(&bt, 1, 0x0001, disconnect, sizeof(disconnect)));
   uint8_t packet[WII_BT_ACL_MAX];
   size_t command_length = 0;
   pop_signal(&bt, 0x07u, 0x42u, &command_length, packet);
   WII_CHECK_U32(remote.channels[0].used, 0u);
}

WII_TEST(bt_remote_ignores_acl_for_another_handle)
{
   wii_bt bt;
   wii_bt_remote remote;
   connect_test_remote(&bt, &remote);

   const uint8_t connect[] = {0x02, 0x41, 0x04, 0x00, 0x11, 0x00, 0x41, 0x00};
   WII_CHECK(send_acl(&bt, 2, 0x0001, connect, sizeof(connect)));
   WII_CHECK_U32(bt.acl_in.count, 0u);
}

/* The host's channel identifier for HID interrupt in these tests. Packets
 * the remote sends carry it: an L2CAP packet names its receiver's channel. */
#define HOST_INTR_CID 0x42u

/* Pop one ACL packet and return its HIDP payload after checking the channel.
 * The payload starts with the HIDP header byte. */
static const uint8_t *
pop_hid(wii_bt *bt, uint16_t expected_cid, uint8_t *packet, size_t *payload_length)
{
   size_t length = 0;
   WII_CHECK(wii_bt_pop(&bt->acl_in, packet, WII_BT_ACL_MAX, &length));
   WII_CHECK(length >= 9u);
   WII_CHECK_U32(packet[6] | (packet[7] << 8), expected_cid);
   *payload_length = (size_t) (packet[4] | (packet[5] << 8));
   return packet + 8;
}

/* Send an HIDP payload on a channel from the host. */
static bool
send_hid(wii_bt *bt, uint16_t cid, const uint8_t *data, size_t length)
{
   return send_acl(bt, 1, cid, data, length);
}

/* Drain the 0x22 report that acknowledges an output report. Output on the
 * interrupt channel gets no HIDP handshake: that answers transactions on the
 * control channel. */
static void
expect_ack(wii_bt *bt, uint8_t report_id)
{
   uint8_t packet[WII_BT_ACL_MAX];
   size_t payload_length = 0;
   const uint8_t *report = pop_hid(bt, HOST_INTR_CID, packet, &payload_length);
   WII_CHECK_U32(payload_length, 6u);
   WII_CHECK_U32(report[0], 0xA1u);
   WII_CHECK_U32(report[1], 0x22u);
   WII_CHECK_U32(report[4], report_id);
   WII_CHECK_U32(report[5], 0x00u);
}

WII_TEST(bt_remote_hidp_acks_report_mode)
{
   wii_bt bt;
   wii_bt_remote remote;
   connect_test_remote(&bt, &remote);
   open_hid_channel(&bt, 0x0011u, 0x41u);
   const uint16_t intr = open_hid_channel(&bt, 0x0013u, 0x42u);

   /* HIDP DATA output on the interrupt channel, as wiiuse sends it:
    * report mode 0x31, ACK and continuous. */
   const uint8_t set_mode[] = {0xA2, 0x12, 0x06, 0x31, 0x00};
   WII_CHECK(send_hid(&bt, intr, set_mode, sizeof(set_mode)));
   WII_CHECK_U32(remote.report_mode, 0x31u);
   WII_CHECK(remote.continuous);
   expect_ack(&bt, 0x12u);
   WII_CHECK_U32(bt.acl_in.count, 0u);
}

WII_TEST(bt_remote_answers_status_and_reads_calibration)
{
   wii_bt bt;
   wii_bt_remote remote;
   connect_test_remote(&bt, &remote);
   const uint16_t intr = open_hid_channel(&bt, 0x0013u, 0x42u);

   const uint8_t status[] = {0xA2, 0x15, 0x00};
   WII_CHECK(send_hid(&bt, intr, status, sizeof(status)));

   uint8_t packet[WII_BT_ACL_MAX];
   size_t payload_length = 0;
   const uint8_t *reply = pop_hid(&bt, HOST_INTR_CID, packet, &payload_length);
   WII_CHECK_U32(reply[0], 0xA1u);
   WII_CHECK_U32(reply[1], 0x20u); /* status report */
   WII_CHECK_U32(reply[7], 0xC0u); /* battery */

   const uint8_t read[] = {0xA2, 0x17, 0x00, 0x00, 0x00, 0x16, 0x00, 0x07};
   WII_CHECK(send_hid(&bt, intr, read, sizeof(read)));
   reply = pop_hid(&bt, HOST_INTR_CID, packet, &payload_length);
   WII_CHECK_U32(reply[0], 0xA1u);
   WII_CHECK_U32(reply[1], 0x21u); /* read reply */
   WII_CHECK_U32(reply[4], 0x60u); /* 7 bytes, no error */
   WII_CHECK_U32(reply[6], 0x16u); /* address low */
   WII_CHECK_U32(reply[7], 0x80u); /* calibration zero-g x */
   WII_CHECK_U32(reply[11], 0x9Au); /* calibration one-g x */
   WII_CHECK_U32(payload_length, 23u); /* HIDP header + 22-byte report */
   WII_CHECK_U32(reply[14], 0x00u); /* padding past the 7 bytes read */
   WII_CHECK_U32(bt.acl_in.count, 0u);
}

/* Every core button lands on its wire bit, and the accelerometer's low bits
 * on theirs. The layout is the Wii Remote's (WiiBrew "Wiimote", core
 * buttons), not the model's: byte 0 holds the D-pad and +, with X's two low
 * bits in bits 5-6; byte 1 holds 2, 1, B, A, - and HOME, with Y's and Z's
 * bit 1 in bits 5 and 6. */
WII_TEST(bt_remote_core_buttons_use_wire_layout)
{
   static const struct
   {
      uint32_t model;
      uint8_t byte0;
      uint8_t byte1;
   } cases[] = {
      {WII_WPAD_BUTTON_LEFT, 0x01u, 0x00u},  {WII_WPAD_BUTTON_RIGHT, 0x02u, 0x00u},
      {WII_WPAD_BUTTON_DOWN, 0x04u, 0x00u},  {WII_WPAD_BUTTON_UP, 0x08u, 0x00u},
      {WII_WPAD_BUTTON_PLUS, 0x10u, 0x00u},  {WII_WPAD_BUTTON_2, 0x00u, 0x01u},
      {WII_WPAD_BUTTON_1, 0x00u, 0x02u},     {WII_WPAD_BUTTON_B, 0x00u, 0x04u},
      {WII_WPAD_BUTTON_A, 0x00u, 0x08u},     {WII_WPAD_BUTTON_MINUS, 0x00u, 0x10u},
      {WII_WPAD_BUTTON_HOME, 0x00u, 0x80u},
   };

   wii_bt bt;
   wii_bt_remote remote;
   wii_wpad wpad;
   connect_test_remote(&bt, &remote);
   open_hid_channel(&bt, 0x0011u, 0x41u);
   const uint16_t intr = open_hid_channel(&bt, 0x0013u, 0x42u);
   const uint8_t set_mode[] = {0xA2, 0x12, 0x06, 0x31, 0x00}; /* + accelerometer */
   WII_CHECK(send_hid(&bt, intr, set_mode, sizeof(set_mode)));
   expect_ack(&bt, 0x12u);
   wii_wpad_init(&wpad);
   WII_CHECK(wii_wpad_set_connected(&wpad, 0, true));

   uint8_t packet[WII_BT_ACL_MAX];
   size_t payload_length = 0;
   for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
      WII_CHECK(wii_wpad_set_buttons(&wpad, 0, cases[i].model));
      wii_bt_remote_update(&bt, &remote, &wpad);
      const uint8_t *report = pop_hid(&bt, HOST_INTR_CID, packet, &payload_length);
      WII_CHECK_U32(report[1], 0x31u);
      WII_CHECK_U32(report[2], cases[i].byte0);
      WII_CHECK_U32(report[3], cases[i].byte1);
   }

   /* Raw X = 0x203 (low bits 3), Y = Z = 0x202 (bit 1 set). */
   WII_CHECK(wii_wpad_set_buttons(&wpad, 0, 0));
   WII_CHECK(wii_wpad_set_accel(&wpad, 0, 3, 2, 2));
   wii_bt_remote_update(&bt, &remote, &wpad);
   const uint8_t *report = pop_hid(&bt, HOST_INTR_CID, packet, &payload_length);
   WII_CHECK_U32(report[2], 0x60u);
   WII_CHECK_U32(report[3], 0x60u);
   WII_CHECK_U32(report[4], 0x80u);
}

/* A remote at rest reads 1 g on Z, 0 g on X and Y, against the calibration
 * at EEPROM 0x16; values outside ten bits saturate. */
WII_TEST(bt_remote_reports_calibrated_acceleration)
{
   wii_bt bt;
   wii_bt_remote remote;
   wii_wpad wpad;
   connect_test_remote(&bt, &remote);
   const uint16_t intr = open_hid_channel(&bt, 0x0013u, 0x42u);
   const uint8_t set_mode[] = {0xA2, 0x12, 0x04, 0x31, 0x00};
   WII_CHECK(send_hid(&bt, intr, set_mode, sizeof(set_mode)));
   wii_wpad_init(&wpad);
   WII_CHECK(wii_wpad_set_connected(&wpad, 0, true));

   uint8_t packet[WII_BT_ACL_MAX];
   size_t payload_length = 0;
   wii_bt_remote_update(&bt, &remote, &wpad);
   const uint8_t *report = pop_hid(&bt, HOST_INTR_CID, packet, &payload_length);
   WII_CHECK_U32(report[4], 0x80u);
   WII_CHECK_U32(report[5], 0x80u);
   WII_CHECK_U32(report[6], 0x9Au);

   WII_CHECK(wii_wpad_set_accel(&wpad, 0, -2000, 2000, -WII_WPAD_ACCEL_1G));
   wii_bt_remote_update(&bt, &remote, &wpad);
   report = pop_hid(&bt, HOST_INTR_CID, packet, &payload_length);
   WII_CHECK_U32(report[2], 0x00u);
   WII_CHECK_U32(report[3], 0x20u);
   WII_CHECK_U32(report[4], 0x00u);
   WII_CHECK_U32(report[5], 0xFFu);
   WII_CHECK_U32(report[6], 0x66u);
}

/* WiiBrew "Wiimote", IR camera: extended format in report 0x33, basic in
 * 0x37. The camera reports nothing until 0x13 and 0x1A have enabled it. */
WII_TEST(bt_remote_reports_infrared_dots)
{
   wii_bt bt;
   wii_bt_remote remote;
   wii_wpad wpad;
   connect_test_remote(&bt, &remote);
   const uint16_t intr = open_hid_channel(&bt, 0x0013u, 0x42u);
   const uint8_t extended[] = {0xA2, 0x12, 0x04, 0x33, 0x00};
   WII_CHECK(send_hid(&bt, intr, extended, sizeof(extended)));
   wii_wpad_init(&wpad);
   WII_CHECK(wii_wpad_set_connected(&wpad, 0, true));
   const wii_wpad_ir_dot dots[WII_WPAD_IR_DOTS] = {
      {true, 0x123, 0x2A5, 4}, {true, 0x3FE, 0x001, 5}, {false, 0, 0, 0}, {false, 0, 0, 0},
   };
   WII_CHECK(wii_wpad_set_ir_dots(&wpad, 0, dots));

   uint8_t packet[WII_BT_ACL_MAX];
   size_t payload_length = 0;
   wii_bt_remote_update(&bt, &remote, &wpad);
   const uint8_t *report = pop_hid(&bt, HOST_INTR_CID, packet, &payload_length);
   for (unsigned i = 0; i < 12u; i++) {
      WII_CHECK_U32(report[7 + i], 0xFFu);
   }

   const uint8_t clock[] = {0xA2, 0x13, 0x06};
   const uint8_t logic[] = {0xA2, 0x1A, 0x06};
   WII_CHECK(send_hid(&bt, intr, clock, sizeof(clock)));
   expect_ack(&bt, 0x13u);
   WII_CHECK(send_hid(&bt, intr, logic, sizeof(logic)));
   expect_ack(&bt, 0x1Au);
   const uint8_t status[] = {0xA2, 0x15, 0x00};
   WII_CHECK(send_hid(&bt, intr, status, sizeof(status)));
   report = pop_hid(&bt, HOST_INTR_CID, packet, &payload_length);
   WII_CHECK_U32(report[4], 0x08u); /* IR camera enabled */

   static const uint8_t expected_extended[12] = {
      0x23, 0xA5, 0x94, 0xFE, 0x01, 0x35, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
   };
   wii_bt_remote_update(&bt, &remote, &wpad);
   report = pop_hid(&bt, HOST_INTR_CID, packet, &payload_length);
   WII_CHECK(memcmp(report + 7, expected_extended, sizeof(expected_extended)) == 0);

   static const uint8_t expected_basic[10] = {
      0x23, 0xA5, 0x93, 0xFE, 0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
   };
   const uint8_t basic[] = {0xA2, 0x12, 0x04, 0x37, 0x00};
   WII_CHECK(send_hid(&bt, intr, basic, sizeof(basic)));
   wii_bt_remote_update(&bt, &remote, &wpad);
   report = pop_hid(&bt, HOST_INTR_CID, packet, &payload_length);
   WII_CHECK_U32(report[1], 0x37u);
   WII_CHECK(memcmp(report + 7, expected_basic, sizeof(expected_basic)) == 0);
}

WII_TEST(bt_remote_streams_input_reports)
{
   wii_bt bt;
   wii_bt_remote remote;
   wii_wpad wpad;
   connect_test_remote(&bt, &remote);
   open_hid_channel(&bt, 0x0011u, 0x41u);
   const uint16_t intr = open_hid_channel(&bt, 0x0013u, 0x42u);

   const uint8_t set_mode[] = {0xA2, 0x12, 0x06, 0x31, 0x00}; /* + accelerometer */
   WII_CHECK(send_hid(&bt, intr, set_mode, sizeof(set_mode)));
   expect_ack(&bt, 0x12u);

   wii_wpad_init(&wpad);
   WII_CHECK(wii_wpad_set_connected(&wpad, 0, true));
   WII_CHECK(wii_wpad_set_buttons(&wpad, 0, WII_WPAD_BUTTON_A | WII_WPAD_BUTTON_1));
   WII_CHECK(wii_wpad_set_accel(&wpad, 0, 0, 0, 0));

   wii_bt_remote_update(&bt, &remote, &wpad);
   uint8_t packet[WII_BT_ACL_MAX];
   size_t payload_length = 0;
   const uint8_t *report = pop_hid(&bt, HOST_INTR_CID, packet, &payload_length);
   WII_CHECK_U32(report[0], 0xA1u);
   WII_CHECK_U32(report[1], 0x31u);
   /* Wire layout (WiiBrew, core buttons): A is byte 1 bit 3, 1 is bit 1. */
   WII_CHECK_U32(report[2], 0x00u);
   WII_CHECK_U32(report[3], 0x0Au);
   WII_CHECK_U32(report[4], 0x80u); /* accel x MSB */
   WII_CHECK_U32(report[5], 0x80u);
   WII_CHECK_U32(report[6], 0x80u);

   /* After the initial burst, an unchanged state sends nothing. */
   remote.reports_sent = 8u;
   while (bt.acl_in.count) {
      WII_CHECK(wii_bt_pop(&bt.acl_in, packet, sizeof(packet), &payload_length));
   }
   wii_bt_remote_update(&bt, &remote, &wpad);
   WII_CHECK_U32(bt.acl_in.count, 0u);
}

/* A paired remote reconnects by paging the console, which it can do once
 * the host has turned page scan on (Write Scan Enable bit 1): the controller
 * reports an HCI Connection Request (address, class of device, link type
 * ACL; Bluetooth 2.0 core, vol 2 part E, 7.7.4). It asks once. */
static void
enable_page_scan(wii_bt *bt)
{
   const uint8_t scan = 0x02;
   uint8_t event[WII_BT_EVENT_MAX];
   WII_CHECK(send_command(bt, WII_BT_OP_WRITE_SCAN_ENABLE, &scan, 1));
   pop_event(bt, event); /* Command Complete */
}

static void
expect_connection_request(wii_bt *bt, const wii_bt_remote *remote)
{
   uint8_t event[WII_BT_EVENT_MAX];
   const size_t length = pop_event(bt, event);
   WII_CHECK_U32(length, 12u);
   WII_CHECK_U32(event[0], WII_BT_EVT_CONNECTION_REQUEST);
   WII_CHECK_U32(event[1], 10u);
   WII_CHECK(memcmp(event + 2, remote->bdaddr, 6) == 0);
   WII_CHECK(memcmp(event + 8, remote->class_of_device, 3) == 0);
   WII_CHECK_U32(event[11], WII_BT_LINK_ACL);
}

WII_TEST(bt_remote_pages_the_host_once_page_scan_is_on)
{
   wii_bt bt;
   wii_bt_remote remote;
   wii_wpad wpad;

   wii_bt_init(&bt);
   wii_wpad_init(&wpad);
   wii_bt_remote_init(&remote, 0);
   wii_bt_attach_remote(&bt, &remote);
   WII_CHECK(wii_bt_remote_set_enabled(&remote, true));

   wii_bt_remote_update(&bt, &remote, &wpad);
   WII_CHECK_U32(bt.events.count, 0u); /* page scan off: nobody listens */

   enable_page_scan(&bt);
   wii_bt_remote_update(&bt, &remote, &wpad);
   expect_connection_request(&bt, &remote);
   wii_bt_remote_update(&bt, &remote, &wpad);
   WII_CHECK_U32(bt.events.count, 0u);

   uint8_t accept[7];
   memcpy(accept, remote.bdaddr, 6);
   accept[6] = 0x01; /* stay slave: no role switch */
   WII_CHECK(send_command(&bt, WII_BT_OP_ACCEPT_CONNECTION, accept, sizeof(accept)));
   expect_command_status(&bt, WII_BT_OP_ACCEPT_CONNECTION);
   uint8_t event[WII_BT_EVENT_MAX];
   pop_event(&bt, event);
   WII_CHECK_U32(event[0], WII_BT_EVT_CONNECTION_COMPLETE);
   WII_CHECK_U32(event[2], WII_BT_STATUS_SUCCESS);
   WII_CHECK(remote.connected);
}

/* Reject Connection Request (7.1.9): Command Status, then Connection
 * Complete carrying the host's reason. The remote stops paging until it is
 * switched off and on again. */
WII_TEST(bt_remote_stops_paging_when_refused)
{
   wii_bt bt;
   wii_bt_remote remote;
   wii_wpad wpad;
   uint8_t event[WII_BT_EVENT_MAX];

   wii_bt_init(&bt);
   wii_wpad_init(&wpad);
   wii_bt_remote_init(&remote, 0);
   wii_bt_attach_remote(&bt, &remote);
   WII_CHECK(wii_bt_remote_set_enabled(&remote, true));
   enable_page_scan(&bt);
   wii_bt_remote_update(&bt, &remote, &wpad);
   expect_connection_request(&bt, &remote);

   uint8_t reject[7];
   memcpy(reject, remote.bdaddr, 6);
   reject[6] = 0x0F; /* rejected: unacceptable address */
   WII_CHECK(send_command(&bt, WII_BT_OP_REJECT_CONNECTION, reject, sizeof(reject)));
   expect_command_status(&bt, WII_BT_OP_REJECT_CONNECTION);
   const size_t length = pop_event(&bt, event);
   WII_CHECK_U32(length, 13u);
   WII_CHECK_U32(event[0], WII_BT_EVT_CONNECTION_COMPLETE);
   WII_CHECK_U32(event[2], 0x0Fu);
   WII_CHECK(memcmp(event + 5, remote.bdaddr, 6) == 0);
   WII_CHECK(!remote.connected);

   wii_bt_remote_update(&bt, &remote, &wpad);
   WII_CHECK_U32(bt.events.count, 0u);

   WII_CHECK(wii_bt_remote_set_enabled(&remote, false));
   WII_CHECK(wii_bt_remote_set_enabled(&remote, true));
   wii_bt_remote_update(&bt, &remote, &wpad);
   expect_connection_request(&bt, &remote);
}

/* Complete one channel the remote opened: answer its Connection Request,
 * take its Configuration Request, and configure our side. */
static uint16_t
host_completes_channel(wii_bt *bt, uint16_t psm, uint16_t host_cid)
{
   uint8_t packet[WII_BT_ACL_MAX];
   size_t command_length = 0;
   const uint8_t *req = pop_signal(bt, 0x02u, 0x00u, &command_length, packet);
   const uint8_t ident = packet[9];
   WII_CHECK(ident != 0u);
   WII_CHECK_U32(command_length, 4u);
   WII_CHECK_U32(req[0] | (req[1] << 8), psm);
   const uint16_t remote_cid = (uint16_t) (req[2] | (req[3] << 8));

   /* Pending first, as BTE answers while it checks security; then success. */
   uint8_t pending[] = {0x03, ident, 0x08, 0x00,
                        (uint8_t) host_cid, (uint8_t) (host_cid >> 8),
                        (uint8_t) remote_cid, (uint8_t) (remote_cid >> 8),
                        0x01, 0x00, 0x00, 0x00};
   WII_CHECK(send_acl(bt, 1, 0x0001, pending, sizeof(pending)));
   WII_CHECK_U32(bt->acl_in.count, 0u);
   uint8_t success[] = {0x03, ident, 0x08, 0x00,
                        (uint8_t) host_cid, (uint8_t) (host_cid >> 8),
                        (uint8_t) remote_cid, (uint8_t) (remote_cid >> 8),
                        0x00, 0x00, 0x00, 0x00};
   WII_CHECK(send_acl(bt, 1, 0x0001, success, sizeof(success)));

   const uint8_t *config = pop_signal(bt, 0x04u, 0x00u, &command_length, packet);
   const uint8_t config_ident = packet[9];
   WII_CHECK(config_ident != 0u && config_ident != ident);
   WII_CHECK_U32(config[0] | (config[1] << 8), host_cid);
   uint8_t config_rsp[] = {0x05, config_ident, 0x06, 0x00,
                           (uint8_t) remote_cid, (uint8_t) (remote_cid >> 8),
                           0x00, 0x00, 0x00, 0x00};
   WII_CHECK(send_acl(bt, 1, 0x0001, config_rsp, sizeof(config_rsp)));

   uint8_t host_config[] = {0x04, 0x40, 0x08, 0x00,
                            (uint8_t) remote_cid, (uint8_t) (remote_cid >> 8),
                            0x00, 0x00, 0x01, 0x02, 0x40, 0x00};
   WII_CHECK(send_acl(bt, 1, 0x0001, host_config, sizeof(host_config)));
   pop_signal(bt, 0x05u, 0x40u, &command_length, packet);
   return remote_cid;
}

/* After paging, a remote opens HID control (PSM 0x11) and then HID
 * interrupt (PSM 0x13) itself, once the host has read the link's events. */
WII_TEST(bt_remote_opens_its_hid_channels_after_paging)
{
   wii_bt bt;
   wii_bt_remote remote;
   wii_wpad wpad;
   uint8_t event[WII_BT_EVENT_MAX];

   wii_bt_init(&bt);
   wii_wpad_init(&wpad);
   wii_bt_remote_init(&remote, 0);
   wii_bt_attach_remote(&bt, &remote);
   WII_CHECK(wii_bt_remote_set_enabled(&remote, true));
   enable_page_scan(&bt);
   wii_bt_remote_update(&bt, &remote, &wpad);
   expect_connection_request(&bt, &remote);
   uint8_t accept[7];
   memcpy(accept, remote.bdaddr, 6);
   accept[6] = 0x01;
   WII_CHECK(send_command(&bt, WII_BT_OP_ACCEPT_CONNECTION, accept, sizeof(accept)));

   /* Nothing on the link while Connection Complete is still unread. */
   wii_bt_remote_update(&bt, &remote, &wpad);
   WII_CHECK_U32(bt.acl_in.count, 0u);
   while (bt.events.count) {
      pop_event(&bt, event);
   }

   wii_bt_remote_update(&bt, &remote, &wpad);
   const uint16_t control = host_completes_channel(&bt, 0x0011u, 0x0050u);
   while (bt.events.count) { /* buffers returned for the host's packets */
      pop_event(&bt, event);
   }
   wii_bt_remote_update(&bt, &remote, &wpad);
   const uint16_t interrupt = host_completes_channel(&bt, 0x0013u, 0x0051u);
   WII_CHECK(control != interrupt);

   wii_bt_remote_update(&bt, &remote, &wpad);
   WII_CHECK_U32(bt.acl_in.count, 0u); /* both open: nothing more to do */
   WII_CHECK_U32(remote.channels[0].state, 2u);
   WII_CHECK_U32(remote.channels[1].state, 2u);
}

/* A paired remote's link key lives in the controller, which is what a host
 * reads back with Read Stored Link Key (read all). */
WII_TEST(bt_controller_holds_the_attached_remotes_link_key)
{
   wii_bt bt;
   wii_bt_remote remote;
   uint8_t event[WII_BT_EVENT_MAX];

   wii_bt_init(&bt);
   wii_bt_remote_init(&remote, 0);
   wii_bt_attach_remote(&bt, &remote);

   uint8_t read_all[7] = {0};
   read_all[6] = 1;
   WII_CHECK(send_command(&bt, WII_BT_OP_READ_STORED_LINK_KEY, read_all, sizeof(read_all)));
   const size_t length = pop_event(&bt, event);
   WII_CHECK_U32(length, 25u);
   WII_CHECK_U32(event[0], WII_BT_EVT_RETURN_LINK_KEYS);
   WII_CHECK_U32(event[2], 1u);
   WII_CHECK(memcmp(event + 3, remote.bdaddr, 6) == 0);
   WII_CHECK(memcmp(event + 9, remote.link_key, 16) == 0);
   pop_event(&bt, event);
   WII_CHECK_U32(event[0], WII_BT_EVT_COMMAND_COMPLETE);

   /* An HCI Reset keeps stored keys: they are in the module's flash. */
   WII_CHECK(send_command(&bt, WII_BT_OP_RESET, NULL, 0));
   pop_event(&bt, event);
   WII_CHECK(send_command(&bt, WII_BT_OP_READ_STORED_LINK_KEY, read_all, sizeof(read_all)));
   pop_event(&bt, event);
   WII_CHECK_U32(event[0], WII_BT_EVT_RETURN_LINK_KEYS);
}

/* Data report sizes (WiiBrew "Wiimote", data reporting): 0x30 carries only
 * the buttons, 0x33 adds the accelerometer and 12 IR bytes, 0x37 the
 * accelerometer, 10 IR and 6 extension bytes. No IR object reads 0xFF. */
WII_TEST(bt_remote_data_reports_have_their_modes_sizes)
{
   static const struct
   {
      uint8_t mode;
      size_t length; /* HIDP header + report ID + data */
      size_t first_ir; /* offset in the payload, 0 for none */
   } cases[] = {
      {0x30u, 4u, 0u}, {0x31u, 7u, 0u}, {0x33u, 19u, 7u},
      {0x35u, 23u, 0u}, {0x36u, 23u, 4u}, {0x37u, 23u, 7u},
   };

   for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
      wii_bt bt;
      wii_bt_remote remote;
      wii_wpad wpad;
      connect_test_remote(&bt, &remote);
      open_hid_channel(&bt, 0x0011u, 0x41u);
      const uint16_t intr = open_hid_channel(&bt, 0x0013u, 0x42u);
      const uint8_t set_mode[] = {0xA2, 0x12, 0x00, cases[i].mode};
      WII_CHECK(send_hid(&bt, intr, set_mode, sizeof(set_mode)));
      WII_CHECK_U32(bt.acl_in.count, 0u); /* no acknowledge bit, no 0x22 */
      wii_wpad_init(&wpad);
      WII_CHECK(wii_wpad_set_connected(&wpad, 0, true));
      wii_bt_remote_update(&bt, &remote, &wpad);

      uint8_t packet[WII_BT_ACL_MAX];
      size_t payload_length = 0;
      const uint8_t *report = pop_hid(&bt, HOST_INTR_CID, packet, &payload_length);
      WII_CHECK_U32(report[1], cases[i].mode);
      WII_CHECK_U32(payload_length, cases[i].length);
      if (cases[i].first_ir) {
         WII_CHECK_U32(report[cases[i].first_ir], 0xFFu);
      }
   }
}

/* A memory write (0x16) is always acknowledged; other reports, such as the
 * IR camera's 0x13 and 0x1A, only when their acknowledge bit is set. */
WII_TEST(bt_remote_acknowledges_writes_and_requested_reports)
{
   wii_bt bt;
   wii_bt_remote remote;
   connect_test_remote(&bt, &remote);
   open_hid_channel(&bt, 0x0011u, 0x41u);
   const uint16_t intr = open_hid_channel(&bt, 0x0013u, 0x42u);

   uint8_t write[2 + 21] = {0xA2, 0x16, 0x04, 0xB0, 0x00, 0x30, 0x01, 0x08};
   WII_CHECK(send_hid(&bt, intr, write, sizeof(write)));
   expect_ack(&bt, 0x16u);

   const uint8_t ir_off_ack[] = {0xA2, 0x1A, 0x02};
   WII_CHECK(send_hid(&bt, intr, ir_off_ack, sizeof(ir_off_ack)));
   expect_ack(&bt, 0x1Au);

   const uint8_t ir_on[] = {0xA2, 0x13, 0x04};
   WII_CHECK(send_hid(&bt, intr, ir_on, sizeof(ir_on)));
   WII_CHECK_U32(bt.acl_in.count, 0u);
}

/* A read longer than 16 bytes comes back in 16-byte reports 0x21, each with
 * its own size and address. */
WII_TEST(bt_remote_splits_long_memory_reads)
{
   wii_bt bt;
   wii_bt_remote remote;
   connect_test_remote(&bt, &remote);
   const uint16_t intr = open_hid_channel(&bt, 0x0013u, 0x42u);

   const uint8_t read[] = {0xA2, 0x17, 0x00, 0x00, 0x00, 0x10, 0x00, 0x14};
   WII_CHECK(send_hid(&bt, intr, read, sizeof(read)));
   uint8_t packet[WII_BT_ACL_MAX];
   size_t payload_length = 0;
   const uint8_t *reply = pop_hid(&bt, HOST_INTR_CID, packet, &payload_length);
   WII_CHECK_U32(reply[1], 0x21u);
   WII_CHECK_U32(reply[4], 0xF0u); /* 16 bytes */
   WII_CHECK_U32(reply[6], 0x10u);
   reply = pop_hid(&bt, HOST_INTR_CID, packet, &payload_length);
   WII_CHECK_U32(reply[4], 0x30u); /* 4 bytes */
   WII_CHECK_U32(reply[6], 0x20u);
   WII_CHECK_U32(payload_length, 23u);
   WII_CHECK_U32(bt.acl_in.count, 0u);
}

/* Report mode with bit 2 set asks for continuous reporting (WiiBrew
 * "Wiimote", data reporting): the remote reports at its own pace even when
 * nothing changed, which the SDK takes as the remote still being there. The
 * model sends one every 10 ms of timebase (100 Hz). */
WII_TEST(bt_remote_reports_continuously_when_asked)
{
   wii_bt bt;
   wii_bt_remote remote;
   wii_wpad wpad;
   uint64_t tb = 0;
   uint8_t packet[WII_BT_ACL_MAX];
   size_t payload_length = 0;

   connect_test_remote(&bt, &remote);
   wii_bt_set_timebase(&bt, &tb);
   open_hid_channel(&bt, 0x0011u, 0x41u);
   const uint16_t intr = open_hid_channel(&bt, 0x0013u, 0x42u);
   const uint8_t set_mode[] = {0xA2, 0x12, 0x04, 0x30}; /* continuous, 0x30 */
   WII_CHECK(send_hid(&bt, intr, set_mode, sizeof(set_mode)));
   wii_wpad_init(&wpad);
   WII_CHECK(wii_wpad_set_connected(&wpad, 0, true));

   /* Past the initial burst, the state never changes. */
   for (unsigned i = 0; i < 8u; i++) {
      wii_bt_remote_update(&bt, &remote, &wpad);
   }
   while (bt.acl_in.count) {
      pop_hid(&bt, HOST_INTR_CID, packet, &payload_length);
   }

   tb += WII_BT_REMOTE_REPORT_INTERVAL - 1u;
   wii_bt_remote_update(&bt, &remote, &wpad);
   WII_CHECK_U32(bt.acl_in.count, 0u);
   tb += 1u;
   wii_bt_remote_update(&bt, &remote, &wpad);
   WII_CHECK_U32(bt.acl_in.count, 1u);
   const uint8_t *report = pop_hid(&bt, HOST_INTR_CID, packet, &payload_length);
   WII_CHECK_U32(report[1], 0x30u);
   wii_bt_remote_update(&bt, &remote, &wpad);
   WII_CHECK_U32(bt.acl_in.count, 0u);

   /* Without the continuous bit, an unchanged state stays quiet. */
   const uint8_t on_change[] = {0xA2, 0x12, 0x00, 0x30};
   WII_CHECK(send_hid(&bt, intr, on_change, sizeof(on_change)));
   remote.reports_sent = 8u;
   tb += 10u * WII_BT_REMOTE_REPORT_INTERVAL;
   wii_bt_remote_update(&bt, &remote, &wpad);
   WII_CHECK_U32(bt.acl_in.count, 0u);
}

/* The time wii_bt_remote_update() next has something to do, which the tick
 * gate sleeps until: it must cover every reason the update acts. */
WII_TEST(bt_remote_names_its_next_update)
{
   wii_bt bt;
   wii_bt_remote remote;
   wii_wpad wpad;
   uint64_t tb = 1000u;

   connect_test_remote(&bt, &remote);
   wii_bt_set_timebase(&bt, &tb);
   open_hid_channel(&bt, 0x0011u, 0x41u);
   const uint16_t intr = open_hid_channel(&bt, 0x0013u, 0x42u);
   remote.opening_channels = false;
   const uint8_t set_mode[] = {0xA2, 0x12, 0x04, 0x30}; /* continuous, 0x30 */
   WII_CHECK(send_hid(&bt, intr, set_mode, sizeof(set_mode)));
   wii_wpad_init(&wpad);
   WII_CHECK(wii_wpad_set_connected(&wpad, 0, true));

   /* The initial burst is due at once. */
   WII_CHECK(wii_bt_remote_next_update(&bt, &remote, &wpad) == 0);
   for (unsigned i = 0; i < 8u; i++) {
      wii_bt_remote_update(&bt, &remote, &wpad);
   }
   WII_CHECK(wii_bt_remote_next_update(&bt, &remote, &wpad) ==
             tb + WII_BT_REMOTE_REPORT_INTERVAL);
   WII_CHECK(wii_wpad_set_buttons(&wpad, 0, 0x0800u));
   WII_CHECK(wii_bt_remote_next_update(&bt, &remote, &wpad) == 0);
   wii_bt_remote_update(&bt, &remote, &wpad);
   remote.continuous = false;
   WII_CHECK(wii_bt_remote_next_update(&bt, &remote, &wpad) == UINT64_MAX);

   /* Disconnected, it pages only a host that scans for pages. */
   remote.connected = false;
   remote.paging = false;
   bt.scan_enable = 0;
   WII_CHECK(wii_bt_remote_next_update(&bt, &remote, &wpad) == UINT64_MAX);
   bt.scan_enable = 2u;
   WII_CHECK(wii_bt_remote_next_update(&bt, &remote, &wpad) == 0);
}

/* The host can read EEPROM at 0x0000-0x16FF; a read reaching 0x1700 or
 * above returns report 0x21 with error 8, nonexistent memory. Reading the
 * extension's registers (0xA4xxxx, register space: bit 2 of the first byte)
 * with no extension plugged in returns error 7 (WiiBrew "Wiimote", 0x21). */
WII_TEST(bt_remote_reports_memory_read_errors)
{
   wii_bt bt;
   wii_bt_remote remote;
   connect_test_remote(&bt, &remote);
   const uint16_t intr = open_hid_channel(&bt, 0x0013u, 0x42u);
   uint8_t packet[WII_BT_ACL_MAX];
   size_t payload_length = 0;

   const uint8_t past_end[] = {0xA2, 0x17, 0x00, 0x00, 0x17, 0x70, 0x00, 0x01};
   WII_CHECK(send_hid(&bt, intr, past_end, sizeof(past_end)));
   const uint8_t *reply = pop_hid(&bt, HOST_INTR_CID, packet, &payload_length);
   WII_CHECK_U32(reply[1], 0x21u);
   WII_CHECK_U32(reply[4] & 0x0Fu, 8u);
   WII_CHECK_U32(reply[5], 0x17u);
   WII_CHECK_U32(reply[6], 0x70u);
   WII_CHECK_U32(payload_length, 23u);

   const uint8_t last_byte[] = {0xA2, 0x17, 0x00, 0x00, 0x16, 0xFF, 0x00, 0x01};
   WII_CHECK(send_hid(&bt, intr, last_byte, sizeof(last_byte)));
   reply = pop_hid(&bt, HOST_INTR_CID, packet, &payload_length);
   WII_CHECK_U32(reply[4], 0x00u); /* 1 byte, no error */

   const uint8_t extension_id[] = {0xA2, 0x17, 0x04, 0xA4, 0x00, 0xFA, 0x00, 0x06};
   WII_CHECK(send_hid(&bt, intr, extension_id, sizeof(extension_id)));
   reply = pop_hid(&bt, HOST_INTR_CID, packet, &payload_length);
   WII_CHECK_U32(reply[4] & 0x0Fu, 7u);
   WII_CHECK_U32(bt.acl_in.count, 0u);

   /* Nor is there a MotionPlus, which answers at 0xA6xxxx until it is on. */
   const uint8_t motion_plus[] = {0xA2, 0x17, 0x04, 0xA6, 0x00, 0xF0, 0x00, 0x10};
   WII_CHECK(send_hid(&bt, intr, motion_plus, sizeof(motion_plus)));
   reply = pop_hid(&bt, HOST_INTR_CID, packet, &payload_length);
   WII_CHECK_U32(reply[4], 0xF7u);
   WII_CHECK_U32(reply[6], 0xF0u);
   WII_CHECK_U32(bt.acl_in.count, 0u);

   /* A write there is acknowledged with the same error. */
   for (unsigned i = 0; i < 2; i++) {
      uint8_t write[2 + 21] = {0xA2, 0x16, 0x04, i ? 0xA6 : 0xA4, 0x00, 0xF0, 0x01, 0x55};
      WII_CHECK(send_hid(&bt, intr, write, sizeof(write)));
      reply = pop_hid(&bt, HOST_INTR_CID, packet, &payload_length);
      WII_CHECK_U32(reply[1], 0x22u);
      WII_CHECK_U32(reply[4], 0x16u);
      WII_CHECK_U32(reply[5], 7u);
   }
}

/* The host asks a connected remote for its LMP version and features, and
 * puts the link in sniff mode to save the remote's battery. Each command
 * gets Command Status, then its own event (Bluetooth 2.0 core, vol 2 part E,
 * 7.1.21, 7.1.23, 7.2.2; events 7.7.11, 7.7.12, 7.7.20). The values are a
 * Wii Remote's: LMP 1.2 by Broadcom. */
WII_TEST(bt_remote_answers_version_features_and_sniff_mode)
{
   wii_bt bt;
   wii_bt_remote remote;
   uint8_t event[WII_BT_EVENT_MAX];
   connect_test_remote(&bt, &remote);
   const uint8_t handle[2] = {0x01, 0x00};

   WII_CHECK(send_command(&bt, WII_BT_OP_READ_REMOTE_VERSION, handle, sizeof(handle)));
   expect_command_status(&bt, WII_BT_OP_READ_REMOTE_VERSION);
   size_t length = pop_event(&bt, event);
   WII_CHECK_U32(length, 10u);
   WII_CHECK_U32(event[0], WII_BT_EVT_READ_REMOTE_VERSION_COMPLETE);
   WII_CHECK_U32(event[2], WII_BT_STATUS_SUCCESS);
   WII_CHECK_U32(event[3] | (event[4] << 8), 1u);
   WII_CHECK_U32(event[5], 0x02u); /* LMP 1.2 */
   WII_CHECK_U32(event[6] | (event[7] << 8), 0x000Fu); /* Broadcom */

   WII_CHECK(send_command(&bt, WII_BT_OP_READ_REMOTE_FEATURES, handle, sizeof(handle)));
   expect_command_status(&bt, WII_BT_OP_READ_REMOTE_FEATURES);
   length = pop_event(&bt, event);
   WII_CHECK_U32(length, 13u);
   WII_CHECK_U32(event[0], WII_BT_EVT_READ_REMOTE_FEATURES_COMPLETE);
   WII_CHECK_U32(event[2], WII_BT_STATUS_SUCCESS);
   WII_CHECK_U32(event[3] | (event[4] << 8), 1u);
   WII_CHECK(event[5] & 0x80u); /* sniff mode supported */

   /* Handle, max interval 0x0010, min 0x0008, attempt 1, timeout 0. */
   const uint8_t sniff[10] = {0x01, 0x00, 0x10, 0x00, 0x08, 0x00, 0x01, 0x00, 0x00, 0x00};
   WII_CHECK(send_command(&bt, WII_BT_OP_SNIFF_MODE, sniff, sizeof(sniff)));
   expect_command_status(&bt, WII_BT_OP_SNIFF_MODE);
   length = pop_event(&bt, event);
   WII_CHECK_U32(length, 8u);
   WII_CHECK_U32(event[0], WII_BT_EVT_MODE_CHANGE);
   WII_CHECK_U32(event[2], WII_BT_STATUS_SUCCESS);
   WII_CHECK_U32(event[3] | (event[4] << 8), 1u);
   WII_CHECK_U32(event[5], 0x02u); /* sniff */
   WII_CHECK_U32(event[6] | (event[7] << 8), 0x0010u);

   /* Change Connection Packet Type (7.1.14): handle, packet types; event
    * Connection Packet Type Changed (7.7.29). */
   const uint8_t packet_type[4] = {0x01, 0x00, 0x18, 0xCC};
   WII_CHECK(send_command(&bt, WII_BT_OP_CHANGE_PACKET_TYPE, packet_type, sizeof(packet_type)));
   expect_command_status(&bt, WII_BT_OP_CHANGE_PACKET_TYPE);
   length = pop_event(&bt, event);
   WII_CHECK_U32(length, 7u);
   WII_CHECK_U32(event[0], WII_BT_EVT_PACKET_TYPE_CHANGED);
   WII_CHECK_U32(event[2], WII_BT_STATUS_SUCCESS);
   WII_CHECK_U32(event[3] | (event[4] << 8), 1u);
   WII_CHECK_U32(event[5] | (event[6] << 8), 0xCC18u);
   WII_CHECK_U32(bt.events.count, 0u);
   WII_CHECK_U32(bt.unknown_commands, 0u);
}

/* The host may have only as many ACL packets in flight as Read Buffer Size
 * allows (WII_BT_ACL_PACKETS). The controller returns each buffer with a
 * Number Of Completed Packets event (Bluetooth 2.0 core, vol 2 part E,
 * 4.1.1 and 7.7.19); without it the host stops sending after that many. */
WII_TEST(bt_controller_returns_acl_buffers)
{
   wii_bt bt;
   wii_bt_remote remote;
   uint8_t event[WII_BT_EVENT_MAX];
   uint8_t packet[WII_BT_ACL_MAX];
   size_t length = 0;
   connect_test_remote(&bt, &remote);
   const uint16_t intr = open_hid_channel(&bt, 0x0013u, 0x42u);
   while (bt.events.count) {
      pop_event(&bt, event);
   }

   for (unsigned i = 0; i < WII_BT_ACL_PACKETS + 2u; i++) {
      const uint8_t led[] = {0xA2, 0x11, 0x10};
      WII_CHECK(send_hid(&bt, intr, led, sizeof(led)));
      length = pop_event(&bt, event);
      WII_CHECK_U32(length, 7u);
      WII_CHECK_U32(event[0], WII_BT_EVT_NUMBER_OF_COMPLETED_PACKETS);
      WII_CHECK_U32(event[1], 5u);
      WII_CHECK_U32(event[2], 1u); /* one handle */
      WII_CHECK_U32(event[3] | (event[4] << 8), remote.handle);
      WII_CHECK_U32(event[5] | (event[6] << 8), 1u);
   }
   WII_CHECK_U32(bt.events.count, 0u);
   while (bt.acl_in.count) {
      WII_CHECK(wii_bt_pop(&bt.acl_in, packet, sizeof(packet), &length));
   }
}

static void
read_memory(wii_bt *bt, uint16_t intr, uint32_t address, uint8_t size, uint8_t *out)
{
   const uint8_t read[] = {0xA2, 0x17, (uint8_t) (address >> 24), (uint8_t) (address >> 16),
                           (uint8_t) (address >> 8), (uint8_t) address, 0x00, size};
   WII_CHECK(send_hid(bt, intr, read, sizeof(read)));
   for (unsigned done = 0; done < size; done += 16u) {
      uint8_t packet[WII_BT_ACL_MAX];
      size_t payload_length = 0;
      const unsigned chunk = size - done < 16u ? size - done : 16u;
      const uint8_t *reply = pop_hid(bt, HOST_INTR_CID, packet, &payload_length);
      WII_CHECK_U32(reply[1], 0x21u);
      WII_CHECK_U32(reply[4], (chunk - 1u) << 4); /* size - 1, no error */
      memcpy(out + done, reply + 7, chunk);
   }
}

/* A plugged-in Nunchuk (WiiBrew "Wiimote/Extension Controllers"): bit 1 of
 * the status report's flags, the identifier 00 00 A4 20 00 00 at 0xA400FA,
 * and its calibration at 0xA40020 with a copy at 0xA40030. libogc reads all
 * of 0xA40020-0xA400FF at once. */
WII_TEST(bt_remote_identifies_a_nunchuk)
{
   wii_bt bt;
   wii_bt_remote remote;
   wii_wpad wpad;
   wii_wpad_init(&wpad);
   WII_CHECK(wii_wpad_set_connected(&wpad, 0, true));
   WII_CHECK(wii_wpad_set_extension(&wpad, 0, WII_WPAD_EXT_NUNCHUK, 0));
   connect_test_remote(&bt, &remote);
   const uint16_t intr = open_hid_channel(&bt, 0x0013u, 0x42u);
   WII_CHECK(wii_bt_remote_next_update(&bt, &remote, &wpad) == 0);
   wii_bt_remote_update(&bt, &remote, &wpad);
   /* Plugged in before the host asked: nothing to announce. */
   WII_CHECK_U32(bt.acl_in.count, 0u);

   uint8_t packet[WII_BT_ACL_MAX];
   size_t payload_length = 0;
   const uint8_t status[] = {0xA2, 0x15, 0x00};
   WII_CHECK(send_hid(&bt, intr, status, sizeof(status)));
   const uint8_t *reply = pop_hid(&bt, HOST_INTR_CID, packet, &payload_length);
   WII_CHECK_U32(reply[1], 0x20u);
   WII_CHECK_U32(reply[4] & 0x02u, 0x02u);

   uint8_t registers[224];
   read_memory(&bt, intr, 0x04A40020u, sizeof(registers), registers);
   static const uint8_t calibration[14] = {
      0x80, 0x80, 0x80, 0x00,             /* 0 g */
      0xB3, 0xB3, 0xB3, 0x00,             /* 1 g: 204 of ten bits more */
      0xE0, 0x20, 0x80, 0xE0, 0x20, 0x80, /* stick: max, min, centre */
   };
   WII_CHECK(memcmp(registers, calibration, sizeof(calibration)) == 0);
   uint8_t sum = 0;
   for (unsigned i = 0; i < sizeof(calibration); i++) {
      sum = (uint8_t) (sum + calibration[i]);
   }
   WII_CHECK_U32(registers[14], (uint8_t) (sum + 0x55u));
   WII_CHECK_U32(registers[15], (uint8_t) (sum + 0xAAu));
   WII_CHECK(memcmp(registers, registers + 16, 16) == 0);
   static const uint8_t identifier[6] = {0x00, 0x00, 0xA4, 0x20, 0x00, 0x00};
   WII_CHECK(memcmp(registers + 0xDA, identifier, sizeof(identifier)) == 0);
}

/* The Nunchuk's six bytes: stick x and y, the accelerometer's high eight
 * bits, then its low bits with the C and Z buttons, which read 0 while
 * held. They end the data report, whatever comes before them. */
WII_TEST(bt_remote_reports_a_nunchuk)
{
   static const struct
   {
      uint8_t mode;
      size_t at; /* offset in the payload */
   } cases[] = {{0x32u, 4u}, {0x34u, 4u}, {0x35u, 7u}, {0x36u, 14u}, {0x37u, 17u}};
   for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
      wii_bt bt;
      wii_bt_remote remote;
      wii_wpad wpad;
      wii_wpad_init(&wpad);
      WII_CHECK(wii_wpad_set_connected(&wpad, 0, true));
      connect_test_remote(&bt, &remote);
      const uint16_t intr = open_hid_channel(&bt, 0x0013u, 0x42u);
      const wii_wpad_nunchuk held = {WII_WPAD_EXT_BUTTON_Z, {96, -96}, {1, -2, 204}};
      WII_CHECK(wii_wpad_set_nunchuk(&wpad, 0, &held));
      const uint8_t set_mode[] = {0xA2, 0x12, 0x00, cases[i].mode};
      WII_CHECK(send_hid(&bt, intr, set_mode, sizeof(set_mode)));
      wii_bt_remote_update(&bt, &remote, &wpad);

      uint8_t packet[WII_BT_ACL_MAX];
      size_t payload_length = 0;
      const uint8_t *report = pop_hid(&bt, HOST_INTR_CID, packet, &payload_length);
      WII_CHECK_U32(report[1], cases[i].mode);
      /* Ten bits: x 0x201, y 0x1FE, z 0x2CC. C is up (1), Z held (0). */
      static const uint8_t expected[6] = {0xE0, 0x20, 0x80, 0x7F, 0xB3,
                                          0x02u | (1u << 2) | (2u << 4) | (0u << 6)};
      WII_CHECK(memcmp(report + cases[i].at, expected, sizeof(expected)) == 0);

      uint8_t live[6];
      read_memory(&bt, intr, 0x04A40000u, sizeof(live), live);
      WII_CHECK(memcmp(live, expected, sizeof(expected)) == 0);
   }
}

/* Plugging or unplugging sends a status report nobody asked for, and the
 * remote then sends no data until the host sets the report mode again
 * (WiiBrew "Wiimote", 0x20). */
WII_TEST(bt_remote_announces_a_nunchuk_coming_and_going)
{
   wii_bt bt;
   wii_bt_remote remote;
   wii_wpad wpad;
   wii_wpad_init(&wpad);
   WII_CHECK(wii_wpad_set_connected(&wpad, 0, true));
   connect_test_remote(&bt, &remote);
   const uint16_t intr = open_hid_channel(&bt, 0x0013u, 0x42u);
   uint8_t packet[WII_BT_ACL_MAX];
   size_t payload_length = 0;
   const uint8_t status[] = {0xA2, 0x15, 0x00};
   WII_CHECK(send_hid(&bt, intr, status, sizeof(status)));
   const uint8_t *report = pop_hid(&bt, HOST_INTR_CID, packet, &payload_length);
   WII_CHECK_U32(report[4] & 0x02u, 0u);

   for (int plugged = 1; plugged >= 0; plugged--) {
      const uint8_t set_mode[] = {0xA2, 0x12, 0x00, 0x32};
      WII_CHECK(send_hid(&bt, intr, set_mode, sizeof(set_mode)));
      WII_CHECK(wii_wpad_set_extension(
         &wpad, 0, plugged ? WII_WPAD_EXT_NUNCHUK : WII_WPAD_EXT_NONE, 0));
      WII_CHECK(wii_bt_remote_next_update(&bt, &remote, &wpad) == 0);
      wii_bt_remote_update(&bt, &remote, &wpad);
      report = pop_hid(&bt, HOST_INTR_CID, packet, &payload_length);
      WII_CHECK_U32(report[1], 0x20u);
      WII_CHECK_U32(report[4] & 0x02u, plugged ? 0x02u : 0u);
      WII_CHECK_U32(bt.acl_in.count, 0u);

      WII_CHECK(wii_wpad_set_buttons(&wpad, 0, plugged ? WII_WPAD_BUTTON_A : 0));
      wii_bt_remote_update(&bt, &remote, &wpad);
      WII_CHECK_U32(bt.acl_in.count, 0u);
      WII_CHECK(send_hid(&bt, intr, set_mode, sizeof(set_mode)));
      wii_bt_remote_update(&bt, &remote, &wpad);
      report = pop_hid(&bt, HOST_INTR_CID, packet, &payload_length);
      WII_CHECK_U32(report[1], 0x32u);
   }
}
