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
