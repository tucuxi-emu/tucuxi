/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <string.h>

#include "wii/bt.h"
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

/* Pop the next event and check it is Command Complete for `opcode`; returns
 * the event length and leaves the bytes in `event`. */
static size_t
expect_command_complete(wii_bt *bt, uint16_t opcode, uint8_t *event)
{
   size_t length = 0;
   WII_CHECK(wii_bt_pop(&bt->events, event, WII_BT_EVENT_MAX, &length));
   WII_CHECK(length >= 6);
   WII_CHECK_U32(event[0], WII_BT_EVT_COMMAND_COMPLETE);
   WII_CHECK_U32(event[1], length - 2u);
   WII_CHECK_U32(event[2], 1u); /* one command credit */
   WII_CHECK_U32(event[3] | (event[4] << 8), opcode);
   return length;
}

WII_TEST(bt_reset_and_controller_info)
{
   wii_bt bt;
   uint8_t event[WII_BT_EVENT_MAX];
   wii_bt_init(&bt);

   WII_CHECK(send_command(&bt, WII_BT_OP_RESET, NULL, 0));
   const uint8_t reset[] = {0x0E, 0x04, 0x01, 0x03, 0x0C, 0x00};
   WII_CHECK_U32(expect_command_complete(&bt, WII_BT_OP_RESET, event), sizeof(reset));
   WII_CHECK(memcmp(event, reset, sizeof(reset)) == 0);

   /* libbte reads acl_mtu at +1, sco_mtu at +3 and acl_max_pkt at +4. */
   WII_CHECK(send_command(&bt, WII_BT_OP_READ_BUFFER_SIZE, NULL, 0));
   WII_CHECK_U32(expect_command_complete(&bt, WII_BT_OP_READ_BUFFER_SIZE, event), 13u);
   WII_CHECK_U32(event[5], WII_BT_STATUS_SUCCESS);
   WII_CHECK_U32(event[6] | (event[7] << 8), WII_BT_ACL_MTU);
   WII_CHECK_U32(event[9] | (event[10] << 8), WII_BT_ACL_PACKETS);

   WII_CHECK(send_command(&bt, WII_BT_OP_READ_BD_ADDR, NULL, 0));
   WII_CHECK_U32(expect_command_complete(&bt, WII_BT_OP_READ_BD_ADDR, event), 12u);
   WII_CHECK(memcmp(event + 6, bt.bdaddr, 6) == 0);

   WII_CHECK(send_command(&bt, WII_BT_OP_READ_LOCAL_VERSION, NULL, 0));
   WII_CHECK_U32(expect_command_complete(&bt, WII_BT_OP_READ_LOCAL_VERSION, event), 14u);
   WII_CHECK_U32(event[10] | (event[11] << 8), 0x000Fu); /* Broadcom */

   WII_CHECK(send_command(&bt, WII_BT_OP_READ_LOCAL_FEATURES, NULL, 0));
   WII_CHECK_U32(expect_command_complete(&bt, WII_BT_OP_READ_LOCAL_FEATURES, event), 14u);

   WII_CHECK_U32(bt.events.count, 0u);
   WII_CHECK_U32(bt.command_count, 5u);
}

WII_TEST(bt_stores_written_parameters)
{
   wii_bt bt;
   uint8_t event[WII_BT_EVENT_MAX];
   wii_bt_init(&bt);

   const uint8_t scan = 0x02;
   const uint8_t cod[3] = {0x00, 0x04, 0x48};
   const uint8_t timeout[2] = {0x00, 0x80};
   const uint8_t name[4] = {'W', 'i', 'i', 0};
   WII_CHECK(send_command(&bt, WII_BT_OP_WRITE_SCAN_ENABLE, &scan, 1));
   WII_CHECK(send_command(&bt, WII_BT_OP_WRITE_CLASS_OF_DEVICE, cod, 3));
   WII_CHECK(send_command(&bt, WII_BT_OP_WRITE_PAGE_TIMEOUT, timeout, 2));
   WII_CHECK(send_command(&bt, WII_BT_OP_WRITE_LOCAL_NAME, name, 4));

   const uint16_t opcodes[] = {
      WII_BT_OP_WRITE_SCAN_ENABLE, WII_BT_OP_WRITE_CLASS_OF_DEVICE,
      WII_BT_OP_WRITE_PAGE_TIMEOUT, WII_BT_OP_WRITE_LOCAL_NAME,
   };
   for (unsigned i = 0; i < WII_ARRAY_SIZE(opcodes); i++) {
      expect_command_complete(&bt, opcodes[i], event);
      WII_CHECK_U32(event[5], WII_BT_STATUS_SUCCESS);
   }
   WII_CHECK_U32(bt.scan_enable, 0x02u);
   WII_CHECK(memcmp(bt.class_of_device, cod, 3) == 0);
   WII_CHECK_U32(bt.page_timeout, 0x8000u);
   WII_CHECK(strcmp(bt.local_name, "Wii") == 0);

   /* Reset clears volatile settings. */
   WII_CHECK(send_command(&bt, WII_BT_OP_RESET, NULL, 0));
   WII_CHECK_U32(bt.scan_enable, 0u);
   WII_CHECK(bt.local_name[0] == '\0');
}

WII_TEST(bt_link_keys_survive_reset_and_can_be_deleted)
{
   wii_bt bt;
   uint8_t event[WII_BT_EVENT_MAX];
   size_t length = 0;
   wii_bt_init(&bt);

   uint8_t write[1 + 22];
   write[0] = 1;
   for (unsigned i = 0; i < 22; i++) {
      write[1 + i] = (uint8_t) (0x10 + i);
   }
   WII_CHECK(send_command(&bt, WII_BT_OP_WRITE_STORED_LINK_KEY, write, sizeof(write)));
   expect_command_complete(&bt, WII_BT_OP_WRITE_STORED_LINK_KEY, event);
   WII_CHECK_U32(event[5], WII_BT_STATUS_SUCCESS);
   WII_CHECK_U32(event[6], 1u);

   WII_CHECK(send_command(&bt, WII_BT_OP_RESET, NULL, 0));
   expect_command_complete(&bt, WII_BT_OP_RESET, event);

   /* Read all: one Return Link Keys event, then Command Complete. */
   uint8_t read_all[7] = {0, 0, 0, 0, 0, 0, 1};
   WII_CHECK(send_command(&bt, WII_BT_OP_READ_STORED_LINK_KEY, read_all, 7));
   WII_CHECK(wii_bt_pop(&bt.events, event, sizeof(event), &length));
   WII_CHECK_U32(length, 25u);
   WII_CHECK_U32(event[0], WII_BT_EVT_RETURN_LINK_KEYS);
   WII_CHECK_U32(event[2], 1u);
   WII_CHECK(memcmp(event + 3, write + 1, 22) == 0);
   expect_command_complete(&bt, WII_BT_OP_READ_STORED_LINK_KEY, event);
   WII_CHECK_U32(event[6] | (event[7] << 8), WII_BT_MAX_LINK_KEYS);
   WII_CHECK_U32(event[8] | (event[9] << 8), 1u);

   uint8_t delete_all[7] = {0, 0, 0, 0, 0, 0, 1};
   WII_CHECK(send_command(&bt, WII_BT_OP_DELETE_STORED_LINK_KEY, delete_all, 7));
   expect_command_complete(&bt, WII_BT_OP_DELETE_STORED_LINK_KEY, event);
   WII_CHECK_U32(event[6] | (event[7] << 8), 1u);

   WII_CHECK(send_command(&bt, WII_BT_OP_READ_STORED_LINK_KEY, read_all, 7));
   expect_command_complete(&bt, WII_BT_OP_READ_STORED_LINK_KEY, event);
   WII_CHECK_U32(event[8] | (event[9] << 8), 0u);
}

WII_TEST(bt_answers_unknown_vendor_and_malformed_commands)
{
   wii_bt bt;
   uint8_t event[WII_BT_EVENT_MAX];
   wii_bt_init(&bt);

   /* Every command gets Command Complete so host flow control never stalls. */
   WII_CHECK(send_command(&bt, 0x0401u, NULL, 0)); /* Inquiry: not yet modelled */
   expect_command_complete(&bt, 0x0401u, event);
   WII_CHECK_U32(event[5], WII_BT_STATUS_UNKNOWN_COMMAND);
   WII_CHECK_U32(bt.unknown_commands, 1u);
   WII_CHECK_U32(bt.last_unknown_opcode, 0x0401u);

   const uint8_t patch[4] = {1, 2, 3, 4};
   WII_CHECK(send_command(&bt, 0xFC4Cu, patch, 4)); /* Broadcom patch upload */
   expect_command_complete(&bt, 0xFC4Cu, event);
   WII_CHECK_U32(event[5], WII_BT_STATUS_SUCCESS);

   /* Declared parameter length longer than the packet. */
   const uint8_t truncated[4] = {0x1A, 0x0C, 0x05, 0x02};
   WII_CHECK(!wii_bt_hci_command(&bt, truncated, sizeof(truncated)));
   expect_command_complete(&bt, WII_BT_OP_WRITE_SCAN_ENABLE, event);
   WII_CHECK_U32(event[5], WII_BT_STATUS_INVALID_PARAMS);
   WII_CHECK_U32(bt.scan_enable, 0u);

   WII_CHECK(!wii_bt_hci_command(&bt, truncated, 1));
   WII_CHECK_U32(bt.events.count, 0u);
}

WII_TEST(bt_event_queue_drops_when_full)
{
   wii_bt bt;
   wii_bt_init(&bt);

   for (unsigned i = 0; i < WII_BT_QUEUE_DEPTH + 3u; i++) {
      WII_CHECK(send_command(&bt, WII_BT_OP_RESET, NULL, 0));
   }
   WII_CHECK_U32(bt.events.count, WII_BT_QUEUE_DEPTH);
   WII_CHECK_U32(bt.events.dropped, 3u);

   /* A short read truncates, as a short USB transfer would. */
   uint8_t two[2];
   size_t length = 0;
   WII_CHECK(wii_bt_pop(&bt.events, two, sizeof(two), &length));
   WII_CHECK_U32(length, 2u);
   WII_CHECK_U32(two[0], WII_BT_EVT_COMMAND_COMPLETE);
   WII_CHECK_U32(bt.events.count, WII_BT_QUEUE_DEPTH - 1u);
}
