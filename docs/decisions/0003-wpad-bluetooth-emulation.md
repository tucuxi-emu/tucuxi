# ADR 0003 — Wii Remote input through an emulated Bluetooth controller

Date: 2026-12-13
Status: proposed; implemented. A paired virtual remote connects and drives
programs on a Wii U (`wpad_test`, 2026-12-17)

## Context

Wii software does not read Wii Remotes through IOS calls about remotes. Its WPAD
library (Nintendo's in retail games, `wiiuse` and `libbte` in libogc) contains a
complete Bluetooth host stack. That stack talks HCI to the Broadcom dongle
through the IOS USB device `/dev/usb/oh1/57e/305`, and then L2CAP and the Wii
Remote HID protocol over ACL links. IOS only moves USB transfers.

Two ways to deliver input:

1. **HLE:** recognise the game's WPAD functions and replace them, or intercept
   above the Bluetooth stack. This needs per-SDK-version signatures and breaks
   on games that link a different stack or poke it directly.
2. **LLE:** emulate the dongle. The guest runs its own stack unmodified; the
   emulator plays the controller and the remotes beyond it. Dolphin takes this
   approach ("emulated Bluetooth") and it is known to work for retail games.

The host side already has a platform-neutral remote model (`wii_wpad`) and a
Wii U backend feeding it (`vm_test`'s `padscore` backend).

## Decision

Emulate the Bluetooth dongle (LLE).

- `cpu/src/bt.c` is an HCI controller: it takes HCI commands, queues HCI
  events and ACL packets, and keeps controller state (address, scan enable,
  stored link keys). It does not know about IOS.
- `cpu/src/ios.c` exposes it as `/dev/usb/oh1/57e/305` with the USB V0 ioctlv
  protocol: control messages carry commands; interrupt reads on `0x81` carry
  events; bulk transfers on `0x82`/`0x02` carry ACL. Reads with no data stay
  pending in IOS and complete later, like the real device.
- Next, virtual Wii Remotes sit beyond the controller, translating `wii_wpad`
  state into HID input reports over L2CAP. Pairing information comes from an
  emulated SYSCONF `BT.DINF`.

The IOS reply path follows hardware where the guest can observe it. Each
request is acked on receipt. Replies are queued and published one at a time,
each waiting for the guest's Y1. A reply writes `IPC_CMD_REPLY` at +0 and moves
the original command to +8, because libogc uses +8 to convert buffer pointers
back to virtual addresses before freeing them.

## Consequences

- Any game's WPAD stack works without per-title patches, provided the
  controller and remote behaviour is faithful enough. Faithfulness is the cost:
  HCI connection setup, L2CAP signalling and the remote's report and memory
  protocol all need modelling.
- Input latency includes the guest's own stack. That matches hardware.
- `cpu/tests/guest/bte_init` guards the controller bring-up with libogc's real
  stack, and host tests cover the controller and the IOS device separately.
- The internal `/dev/wpad` probe remains a test aid. It is not a game-facing
  path.
