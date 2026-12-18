/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file bt.h
 * @brief Emulated Bluetooth HCI controller behind the Wii's USB dongle.
 *
 * @defgroup wii_bt Bluetooth controller
 * @{
 *
 * On a Wii, the Bluetooth host stack (Nintendo's SDK in retail games, libbte
 * in libogc) runs on the PowerPC and drives a Broadcom USB dongle through the
 * IOS device `/dev/usb/oh1/57e/305`: HCI commands as USB control messages,
 * HCI events on interrupt endpoint 0x81, and ACL data on bulk endpoints 0x02
 * and 0x82. Emulating that controller lets unmodified software reach the Wii
 * Remotes without patching each game's WPAD library; see
 * `docs/decisions/0003-wpad-bluetooth-emulation.md`.
 *
 * This module is the controller only: it takes HCI commands and ACL data in,
 * keeps the controller state, and queues HCI events and inbound ACL packets.
 * It knows nothing about IOS; `ios.c` moves the packets to and from guest
 * memory. Virtual Wii Remotes (connection, L2CAP, HID reports) are a later
 * milestone and will produce ACL traffic through the same queues.
 *
 * Multi-byte HCI fields are little-endian on the wire. Bluetooth device
 * addresses are kept in wire order (least significant byte first).
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Largest HCI event: 2-byte header plus 255 parameter bytes. */
#define WII_BT_EVENT_MAX 257u
/** @brief Largest inbound ACL packet accepted by the queue. */
#define WII_BT_ACL_MAX 344u
/** @brief ACL data payload size advertised by Read Buffer Size. */
#define WII_BT_ACL_MTU 339u
/** @brief ACL packet credits advertised by Read Buffer Size. */
#define WII_BT_ACL_PACKETS 10u
/** @brief Packets each queue holds before new ones are dropped. */
#define WII_BT_QUEUE_DEPTH 32u
/** @brief Link keys the controller can store. */
#define WII_BT_MAX_LINK_KEYS 16u
/** @brief Longest local name, including the terminating zero. */
#define WII_BT_NAME_MAX 248u

/** @brief HCI command opcodes understood by the controller (OGF << 10 | OCF). */
#define WII_BT_OP_RESET                   0x0C03u
#define WII_BT_OP_SET_EVENT_FILTER        0x0C05u
#define WII_BT_OP_WRITE_PIN_TYPE          0x0C0Au
#define WII_BT_OP_READ_STORED_LINK_KEY    0x0C0Du
#define WII_BT_OP_WRITE_STORED_LINK_KEY   0x0C11u
#define WII_BT_OP_DELETE_STORED_LINK_KEY  0x0C12u
#define WII_BT_OP_WRITE_LOCAL_NAME        0x0C13u
#define WII_BT_OP_WRITE_PAGE_TIMEOUT      0x0C18u
#define WII_BT_OP_WRITE_SCAN_ENABLE       0x0C1Au
#define WII_BT_OP_WRITE_CLASS_OF_DEVICE   0x0C24u
#define WII_BT_OP_HOST_BUFFER_SIZE        0x0C33u
#define WII_BT_OP_WRITE_INQUIRY_SCAN_TYPE 0x0C43u
#define WII_BT_OP_WRITE_INQUIRY_MODE      0x0C45u
#define WII_BT_OP_WRITE_PAGE_SCAN_TYPE    0x0C47u
#define WII_BT_OP_READ_LOCAL_VERSION      0x1001u
#define WII_BT_OP_READ_LOCAL_FEATURES     0x1003u
#define WII_BT_OP_READ_BUFFER_SIZE        0x1005u
#define WII_BT_OP_READ_BD_ADDR            0x1009u
#define WII_BT_OP_INQUIRY                 0x0401u
#define WII_BT_OP_INQUIRY_CANCEL          0x0402u
#define WII_BT_OP_CREATE_CONNECTION       0x0405u
#define WII_BT_OP_DISCONNECT              0x0406u
#define WII_BT_OP_ACCEPT_CONNECTION       0x0409u
#define WII_BT_OP_REJECT_CONNECTION       0x040Au
#define WII_BT_OP_LINK_KEY_REPLY          0x040Bu
#define WII_BT_OP_LINK_KEY_NEGATIVE_REPLY 0x040Cu
#define WII_BT_OP_AUTHENTICATION_REQUESTED 0x0411u
#define WII_BT_OP_SET_CONNECTION_ENCRYPTION 0x0413u
#define WII_BT_OP_REMOTE_NAME_REQUEST     0x0419u
#define WII_BT_OP_READ_CLOCK_OFFSET       0x041Fu
#define WII_BT_OP_CHANGE_PACKET_TYPE      0x040Fu
#define WII_BT_OP_READ_REMOTE_FEATURES    0x041Bu
#define WII_BT_OP_READ_REMOTE_VERSION     0x041Du
#define WII_BT_OP_SNIFF_MODE              0x0803u
#define WII_BT_OP_WRITE_LINK_POLICY       0x080Du
/** @brief OGF of vendor-specific commands (Broadcom patch upload, ...). */
#define WII_BT_OGF_VENDOR                 0x3Fu

/** @brief HCI event codes produced by the controller. */
#define WII_BT_EVT_COMMAND_COMPLETE 0x0Eu
#define WII_BT_EVT_COMMAND_STATUS   0x0Fu
#define WII_BT_EVT_INQUIRY_COMPLETE 0x01u
#define WII_BT_EVT_INQUIRY_RESULT   0x02u
#define WII_BT_EVT_CONNECTION_COMPLETE 0x03u
#define WII_BT_EVT_CONNECTION_REQUEST  0x04u
#define WII_BT_EVT_DISCONNECT_COMPLETE 0x05u
#define WII_BT_EVT_AUTHENTICATION_COMPLETE 0x06u
#define WII_BT_EVT_REMOTE_NAME_COMPLETE 0x07u
#define WII_BT_EVT_ENCRYPTION_CHANGE 0x08u
#define WII_BT_EVT_READ_REMOTE_FEATURES_COMPLETE 0x0Bu
#define WII_BT_EVT_READ_REMOTE_VERSION_COMPLETE 0x0Cu
#define WII_BT_EVT_ROLE_CHANGE      0x12u
#define WII_BT_EVT_MODE_CHANGE      0x14u
#define WII_BT_EVT_READ_CLOCK_OFFSET_COMPLETE 0x1Cu
#define WII_BT_EVT_PACKET_TYPE_CHANGED 0x1Du

/** @brief Link type ACL in Connection Complete. */
#define WII_BT_LINK_ACL 0x01u
/** @brief Status "connection timeout" for a page that nobody answered. */
#define WII_BT_STATUS_CONNECTION_TIMEOUT 0x08u
#define WII_BT_EVT_NUMBER_OF_COMPLETED_PACKETS 0x13u
#define WII_BT_EVT_RETURN_LINK_KEYS 0x15u

/** @brief HCI status codes used by the controller. */
#define WII_BT_STATUS_SUCCESS         0x00u
#define WII_BT_STATUS_UNKNOWN_COMMAND 0x01u
#define WII_BT_STATUS_INVALID_PARAMS  0x12u

/** @brief One queued packet (an HCI event or an inbound ACL packet). */
typedef struct wii_bt_packet
{
   /** Valid bytes in @ref data. */
   uint16_t length;
   /** Packet bytes exactly as they appear on the USB endpoint. */
   uint8_t data[WII_BT_ACL_MAX];
} wii_bt_packet;

/** @brief First-in, first-out packet queue. */
typedef struct wii_bt_queue
{
   /** Ring storage. */
   wii_bt_packet packets[WII_BT_QUEUE_DEPTH];
   /** Index of the oldest packet. */
   unsigned head;
   /** Number of queued packets. */
   unsigned count;
   /** Packets dropped because the queue was full; non-zero means a stall. */
   uint32_t dropped;
} wii_bt_queue;

/** @brief A stored link key (pairing secret for one remote device). */
typedef struct wii_bt_link_key
{
   /** True when this entry holds a key. */
   bool used;
   /** Remote device address, wire order. */
   uint8_t bdaddr[6];
   /** 128-bit link key. */
   uint8_t key[16];
} wii_bt_link_key;

/** @brief Emulated controller state. */
typedef struct wii_bt
{
   /** Controller address, wire order (least significant byte first). */
   uint8_t bdaddr[6];
   /** Class of device written by the host. */
   uint8_t class_of_device[3];
   /** Local name written by the host, zero-terminated. */
   char local_name[WII_BT_NAME_MAX];
   /** Scan enable bits: 0x01 inquiry scan, 0x02 page scan. */
   uint8_t scan_enable;
   /** PIN type written by the host (0 variable, 1 fixed). */
   uint8_t pin_type;
   /** Page timeout in 0.625 ms slots. */
   uint16_t page_timeout;
   /** Inquiry mode, page scan type and inquiry scan type, as written. */
   uint8_t inquiry_mode;
   uint8_t page_scan_type;
   uint8_t inquiry_scan_type;
   /** Stored link keys. */
   wii_bt_link_key link_keys[WII_BT_MAX_LINK_KEYS];
   /** HCI events waiting for an interrupt-endpoint read. */
   wii_bt_queue events;
   /** ACL packets waiting for a bulk-in read. */
   wii_bt_queue acl_in;
   /** HCI commands processed, for diagnostics. */
   uint32_t command_count;
   /** Opcode of the most recent command. */
   uint16_t last_opcode;
   /** Commands answered with "unknown HCI command". */
   uint32_t unknown_commands;
   /** Opcode of the most recent unknown command. */
   uint16_t last_unknown_opcode;
   /** ACL packets the host sent; nothing consumes them until remotes exist. */
   uint32_t acl_out_count;
   /** Virtual remote beyond the controller, or NULL when there is none. */
   struct wii_bt_remote *remote;
   /** The CPU's timebase, for remotes that report at their own pace; not
    *  owned, may be NULL. */
   const uint64_t *tb;
} wii_bt;

/**
 * @brief Initialise a powered-on controller with no stored keys.
 *
 * @param bt Controller to initialise.
 */
void
wii_bt_init(wii_bt *bt);

/**
 * @brief Give the controller the CPU's timebase (60.75 MHz), which paces
 *        continuous input reports. The pointer is not owned.
 */
void
wii_bt_set_timebase(wii_bt *bt, const uint64_t *tb);

/**
 * @brief Attach the virtual remote the controller serves.
 *
 * One remote for now; the pointer is not owned and must outlive the
 * controller, or be cleared with NULL. The remote counts as paired: its
 * link key is stored in the controller, as a module keeps the keys of the
 * remotes synced with the console.
 */
void
wii_bt_attach_remote(wii_bt *bt, struct wii_bt_remote *remote);

/**
 * @brief Queue an HCI event for the host to read.
 *
 * @param code   Event code.
 * @param params Event parameters, copied.
 * @param length Parameter bytes, at most 255.
 *
 * @return false if the queue is full.
 */
bool
wii_bt_post_event(wii_bt *bt, uint8_t code, const uint8_t *params, size_t length);

/**
 * @brief Queue an inbound ACL packet for the host to read.
 *
 * Adds the HCI ACL header (connection handle with packet-boundary flags and
 * the payload length) around @p payload.
 *
 * @return false if the queue is full or the payload does not fit.
 */
bool
wii_bt_post_acl(wii_bt *bt, uint16_t handle, const uint8_t *payload, size_t length);

/**
 * @brief Execute one HCI command and queue its events.
 *
 * Every command, including unknown ones, is answered with a Command Complete
 * event so the host's command flow control never stalls.
 *
 * @param bt     Controller.
 * @param data   Command packet: opcode (LE16), parameter length, parameters.
 * @param length Bytes in @p data.
 *
 * @return false if the packet is malformed (shorter than its header or its
 *         declared parameters); an invalid-parameters event is still queued
 *         when the opcode is readable.
 */
bool
wii_bt_hci_command(wii_bt *bt, const uint8_t *data, size_t length);

/**
 * @brief Accept one ACL packet from the host (bulk endpoint 0x02).
 *
 * @param bt     Controller.
 * @param data   ACL packet: handle/flags (LE16), length (LE16), payload.
 * @param length Bytes in @p data.
 *
 * @return false if the packet is shorter than its header.
 */
bool
wii_bt_acl_out(wii_bt *bt, const uint8_t *data, size_t length);

/**
 * @brief Remove the oldest queued packet.
 *
 * @param queue    Queue to read (::wii_bt.events or ::wii_bt.acl_in).
 * @param[out] out Receives up to @p capacity bytes of the packet.
 * @param capacity Size of @p out.
 * @param[out] length Receives the number of bytes copied; a packet larger
 *                 than @p capacity is truncated, as a short USB read would be.
 *
 * @return false if the queue is empty.
 */
bool
wii_bt_pop(wii_bt_queue *queue, uint8_t *out, size_t capacity, size_t *length);

/** @} */

#ifdef __cplusplus
}
#endif
