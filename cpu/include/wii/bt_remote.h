/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file bt_remote.h
 * @brief Virtual Wii Remote beyond the emulated Bluetooth controller.
 *
 * @defgroup wii_bt_remote Virtual Wii Remote
 * @{
 *
 * The controller in `bt.h` is the dongle. This module is the remote on the
 * other side of the radio link: it answers discovery, accepts connections and
 * (in later steps) carries L2CAP and the Wii Remote HID protocol. The
 * controller routes the HCI commands and ACL packets that concern a remote
 * here, and queues the events and ACL packets this module produces.
 *
 * A remote has the identity a real Wii Remote presents: a Bluetooth address,
 * a class of device and the name "Nintendo RVL-CNT-01". It is enabled while
 * its slot is connected in the host input model, so a guest only finds and
 * connects the remotes the user has switched on.
 *
 * Addresses and multi-byte fields are in wire order (little-endian), like the
 * rest of the Bluetooth code.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "wii/bt.h"
#include "wii/wpad.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Longest remote name, including the terminating zero (HCI limit). */
#define WII_BT_REMOTE_NAME_MAX 248u

/** @brief Timebase ticks between continuous reports: 10 ms, 100 Hz. */
#define WII_BT_REMOTE_REPORT_INTERVAL 607500u

/** @brief L2CAP channels one remote can have open (SDP and two HIDP). */
#define WII_BT_REMOTE_CHANNELS 3u

/** @brief L2CAP channel to one host protocol. */
typedef struct wii_bt_remote_channel
{
   /** True when the channel is in use. */
   bool used;
   /** Protocol/Service Multiplexor. */
   uint16_t psm;
   /** Our channel identifier. */
   uint16_t local_cid;
   /** The host's channel identifier. */
   uint16_t remote_cid;
   /** MTU the host asked for. */
   uint16_t remote_mtu;
   /** 0 fresh, 1 accepted, 2 configured. */
   uint8_t state;
} wii_bt_remote_channel;

/** @brief One virtual Wii Remote. */
typedef struct wii_bt_remote
{
   /** True while the remote is reachable: it answers inquiry and page scan. */
   bool enabled;
   /** True while an ACL link is up (set by the connection handling). */
   bool connected;
   /** Connection handle of the ACL link, or 0 when disconnected. */
   uint16_t handle;
   /** Bluetooth address, wire order. */
   uint8_t bdaddr[6];
   /** Class of device: peripheral, gamepad. */
   uint8_t class_of_device[3];
   /** Zero-terminated local name. */
   char name[WII_BT_REMOTE_NAME_MAX];
   /** Link key used when the host authenticates the link. */
   uint8_t link_key[16];
   /** Open L2CAP channels. */
   wii_bt_remote_channel channels[WII_BT_REMOTE_CHANNELS];
   /** Next local channel identifier to hand out. */
   uint16_t next_cid;
   /** Slot in the host input model this remote takes its state from. */
   unsigned slot;
   /** Report mode the host asked for (0x30, 0x31, 0x35), or 0 when off. */
   uint8_t report_mode;
   /** LEDs the host switched on, bit 0 is LED1. */
   uint8_t leds;
   /** IR camera enables: bit 0 its clock (0x13), bit 1 its logic (0x1A). */
   uint8_t ir_enable;
   /** True when the host asked for continuous reporting. */
   bool continuous;
   /** Input state the last report described, for change detection. */
   uint32_t last_buttons;
   int16_t last_accel[3];
   bool last_ir_valid;
   int16_t last_ir[2];
   uint32_t last_sequence;
   /** Data reports sent since the last link. */
   uint32_t reports_sent;
   /** True while the remote's Connection Request waits for the host. */
   bool paging;
   /** True after the host rejected a page; cleared by re-enabling. */
   bool refused;
   /** True while the remote still has to open its HID channels. */
   bool opening_channels;
   /** Identifier of the last L2CAP request the remote sent. */
   uint8_t signal_ident;
   /** True when a Nunchuk is plugged in, as far as the host was told. */
   bool nunchuk;
   /** The Nunchuk's six data bytes, as the last update left them. */
   uint8_t nunchuk_data[6];
   /** True once the host has had a status report on this link. */
   bool status_sent;
   /** Timebase at which a continuous report is next due. */
   uint64_t next_report_tb;
} wii_bt_remote;

/**
 * @brief Give a remote the identity of a Wii Remote and disable it.
 *
 * The address is derived from Nintendo's OUI and the slot number, so several
 * remotes are distinguishable on the air and in logs.
 *
 * @param remote Remote to initialise.
 * @param slot   Input slot 0-3, or 0 when @p remote is NULL.
 */
void
wii_bt_remote_init(wii_bt_remote *remote, unsigned slot);

/**
 * @brief Enable or disable the remote.
 *
 * A disabled remote is invisible to inquiry and refuses page requests.
 * Enabling it again lets it page a host that refused it before.
 *
 * @return false for NULL.
 */
bool
wii_bt_remote_set_enabled(wii_bt_remote *remote, bool enabled);

/**
 * @brief Compare a remote's address with one from an HCI command or event.
 *
 * @return true when @p remote is non-NULL and the six bytes match.
 */
bool
wii_bt_remote_matches(const wii_bt_remote *remote, const uint8_t bdaddr[6]);

/**
 * @brief Answer an HCI Inquiry with this remote.
 *
 * Queues an Inquiry Result event when the remote is enabled, then an Inquiry
 * Complete event. A disabled remote produces only the complete event, which
 * is also what a real controller sends when nothing answers.
 *
 * @return true if an Inquiry Result was queued.
 */
bool
wii_bt_remote_inquiry(wii_bt *bt, const wii_bt_remote *remote);

/**
 * @brief Answer an HCI Remote Name Request for this remote.
 *
 * Queues a Remote Name Request Complete event with the remote's name, padded
 * to the 248-byte HCI field, or status 0x01 (unknown address) when the
 * address does not match.
 *
 * @param bdaddr Address from the command, wire order.
 *
 * @return true if the event describes this remote.
 */
bool
wii_bt_remote_name_request(wii_bt *bt, const wii_bt_remote *remote, const uint8_t bdaddr[6]);

/**
 * @brief Complete an HCI Create Connection for this remote.
 *
 * Marks the link up and queues Connection Complete with status 0x00 when the
 * remote is enabled and the address matches; otherwise the event carries
 * status 0x08 (connection timeout), as when a page goes unanswered.
 *
 * @return true if the connection completed.
 */
bool
wii_bt_remote_connect(wii_bt *bt, wii_bt_remote *remote, const uint8_t bdaddr[6]);

/**
 * @brief Complete an HCI Accept Connection Request for this remote.
 *
 * Like wii_bt_remote_connect(), but for a remote that asked to connect. When
 * the host wants to be slave (@p role 0), a Role Change event precedes the
 * Connection Complete, as on hardware.
 *
 * @return true if the connection completed.
 */
bool
wii_bt_remote_accept(wii_bt *bt, wii_bt_remote *remote, const uint8_t bdaddr[6], uint8_t role);

/**
 * @brief Complete an HCI Reject Connection Request for this remote.
 *
 * Queues Connection Complete with the host's @p reason as the status. A
 * remote the host refused stops paging until it is re-enabled.
 */
void
wii_bt_remote_reject(wii_bt *bt, wii_bt_remote *remote, const uint8_t bdaddr[6],
                     uint8_t reason);

/**
 * @brief Report a completed authentication for the link.
 *
 * Queues Authentication Complete with status 0x00.
 */
void
wii_bt_remote_authenticated(wii_bt *bt, uint16_t handle);

/**
 * @brief Report an encryption change for the link.
 */
void
wii_bt_remote_encryption_changed(wii_bt *bt, uint16_t handle, bool enabled);

/**
 * @brief Answer an HCI Read Clock Offset with the remote's clock offset.
 */
void
wii_bt_remote_clock_offset(wii_bt *bt, uint16_t handle);

/**
 * @brief Answer an HCI Read Remote Version Information: LMP 1.2, Broadcom.
 */
void
wii_bt_remote_version(wii_bt *bt, uint16_t handle);

/**
 * @brief Answer an HCI Read Remote Supported Features with a Wii Remote's
 *        LMP features (sniff mode among them).
 */
void
wii_bt_remote_features(wii_bt *bt, uint16_t handle);

/**
 * @brief Put the link in sniff mode: queue a Mode Change event with the
 *        host's maximum interval.
 */
void
wii_bt_remote_sniff(wii_bt *bt, uint16_t handle, uint16_t interval);

/**
 * @brief Tear the link down and queue Disconnection Complete.
 *
 * A handle that does not belong to this remote leaves it untouched; the
 * event is still queued, as the controller would.
 *
 * @return true if this remote was connected and is now disconnected.
 */
bool
wii_bt_remote_disconnect(wii_bt *bt, wii_bt_remote *remote, uint16_t handle, uint8_t reason);

/**
 * @brief Accept one ACL packet the host sent.
 *
 * Parses the L2CAP header and dispatches to the signalling channel or to the
 * addressed channel. Packets for a closed link are ignored.
 *
 * @param packet ACL payload after the 4-byte HCI ACL header.
 *
 * @return true if a channel or the signalling layer recognised the packet.
 */
bool
wii_bt_remote_acl(wii_bt *bt, wii_bt_remote *remote, const uint8_t *packet, size_t length);

/**
 * @brief Run the remote: reconnect to the host, then report input.
 *
 * A paired remote reconnects by itself. While it is enabled and not
 * connected, and the host has page scan on, it pages the host once (an HCI
 * Connection Request). When the host accepted that page, the remote opens
 * HID control and then HID interrupt itself, after the host has read the
 * link's events.
 *
 * Then it sends an HID input report when the host's input changed, and in
 * continuous mode also every ::WII_BT_REMOTE_REPORT_INTERVAL of the
 * controller's timebase (wii_bt_set_timebase). Reports wait until the
 * interrupt channel is configured and the host asked for a report mode.
 * Reads the remote's slot from @p wpad.
 *
 * @param wpad Input model the report comes from; NULL only reconnects.
 */
void
wii_bt_remote_update(wii_bt *bt, wii_bt_remote *remote, const wii_wpad *wpad);

/**
 * @brief Timebase from which wii_bt_remote_update() would do something, in
 * the state it is in now.
 *
 * @return 0 for at once, the next continuous report's time, or UINT64_MAX
 * until the host or the input changes.
 */
uint64_t
wii_bt_remote_next_update(const wii_bt *bt, wii_bt_remote *remote, const wii_wpad *wpad);

/** @} */

#ifdef __cplusplus
}
#endif
