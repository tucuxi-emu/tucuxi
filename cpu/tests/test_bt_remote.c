/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <string.h>

#include "wii/bt.h"
#include "wii/bt_remote.h"
#include "wii/types.h"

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

/* Drain the handshake and 0x22 report that acknowledge an output report. */
static void
expect_ack(wii_bt *bt, uint16_t control, uint16_t intr, uint8_t report_id)
{
   uint8_t packet[WII_BT_ACL_MAX];
   size_t payload_length = 0;
   const uint8_t *ack = pop_hid(bt, control, packet, &payload_length);
   WII_CHECK_U32(payload_length, 1u);
   WII_CHECK_U32(ack[0], 0x00u); /* handshake success */

   const uint8_t *report = pop_hid(bt, intr, packet, &payload_length);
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
   const uint16_t control = open_hid_channel(&bt, 0x0011u, 0x41u);
   const uint16_t intr = open_hid_channel(&bt, 0x0013u, 0x42u);

   /* HIDP DATA output on the interrupt channel, as wiiuse sends it:
    * report mode 0x31, ACK and continuous. */
   const uint8_t set_mode[] = {0xA2, 0x12, 0x06, 0x31, 0x00};
   WII_CHECK(send_hid(&bt, intr, set_mode, sizeof(set_mode)));
   WII_CHECK_U32(remote.report_mode, 0x31u);
   WII_CHECK(remote.continuous);
   expect_ack(&bt, control, intr, 0x12u);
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
   const uint8_t *reply = pop_hid(&bt, intr, packet, &payload_length);
   WII_CHECK_U32(reply[0], 0xA1u);
   WII_CHECK_U32(reply[1], 0x20u); /* status report */
   WII_CHECK_U32(reply[7], 0xC0u); /* battery */

   const uint8_t read[] = {0xA2, 0x17, 0x00, 0x00, 0x00, 0x16, 0x00, 0x07};
   WII_CHECK(send_hid(&bt, intr, read, sizeof(read)));
   reply = pop_hid(&bt, intr, packet, &payload_length);
   WII_CHECK_U32(reply[0], 0xA1u);
   WII_CHECK_U32(reply[1], 0x21u); /* read reply */
   WII_CHECK_U32(reply[4], 0x60u); /* 7 bytes, no error */
   WII_CHECK_U32(reply[6], 0x16u); /* address low */
   WII_CHECK_U32(reply[7], 0x80u); /* calibration zero-g x */
   WII_CHECK_U32(reply[11], 0x9Au); /* calibration one-g x */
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
   const uint16_t control = open_hid_channel(&bt, 0x0011u, 0x41u);
   const uint16_t intr = open_hid_channel(&bt, 0x0013u, 0x42u);
   const uint8_t set_mode[] = {0xA2, 0x12, 0x06, 0x30, 0x00};
   WII_CHECK(send_hid(&bt, intr, set_mode, sizeof(set_mode)));
   expect_ack(&bt, control, intr, 0x12u);
   wii_wpad_init(&wpad);
   WII_CHECK(wii_wpad_set_connected(&wpad, 0, true));

   uint8_t packet[WII_BT_ACL_MAX];
   size_t payload_length = 0;
   for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
      WII_CHECK(wii_wpad_set_buttons(&wpad, 0, cases[i].model));
      wii_bt_remote_update(&bt, &remote, &wpad);
      const uint8_t *report = pop_hid(&bt, intr, packet, &payload_length);
      WII_CHECK_U32(report[1], 0x30u);
      WII_CHECK_U32(report[2], cases[i].byte0);
      WII_CHECK_U32(report[3], cases[i].byte1);
   }

   /* X = 0x203 (low bits 3), Y = Z = 0x202 (bit 1 set). */
   WII_CHECK(wii_wpad_set_buttons(&wpad, 0, 0));
   WII_CHECK(wii_wpad_set_accel(&wpad, 0, 0x203, 0x202, 0x202));
   wii_bt_remote_update(&bt, &remote, &wpad);
   const uint8_t *report = pop_hid(&bt, intr, packet, &payload_length);
   WII_CHECK_U32(report[2], 0x60u);
   WII_CHECK_U32(report[3], 0x60u);
   WII_CHECK_U32(report[4], 0x80u);
}

WII_TEST(bt_remote_streams_input_reports)
{
   wii_bt bt;
   wii_bt_remote remote;
   wii_wpad wpad;
   connect_test_remote(&bt, &remote);
   const uint16_t control = open_hid_channel(&bt, 0x0011u, 0x41u);
   const uint16_t intr = open_hid_channel(&bt, 0x0013u, 0x42u);

   const uint8_t set_mode[] = {0xA2, 0x12, 0x06, 0x30, 0x00};
   WII_CHECK(send_hid(&bt, intr, set_mode, sizeof(set_mode)));
   expect_ack(&bt, control, intr, 0x12u);

   wii_wpad_init(&wpad);
   WII_CHECK(wii_wpad_set_connected(&wpad, 0, true));
   WII_CHECK(wii_wpad_set_buttons(&wpad, 0, WII_WPAD_BUTTON_A | WII_WPAD_BUTTON_1));
   WII_CHECK(wii_wpad_set_accel(&wpad, 0, 512, 512, 512));

   wii_bt_remote_update(&bt, &remote, &wpad);
   uint8_t packet[WII_BT_ACL_MAX];
   size_t payload_length = 0;
   const uint8_t *report = pop_hid(&bt, intr, packet, &payload_length);
   WII_CHECK_U32(report[0], 0xA1u);
   WII_CHECK_U32(report[1], 0x30u);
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
