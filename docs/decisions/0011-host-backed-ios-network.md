# ADR 0011 — Host-backed sockets behind the IOS network devices

Date: 2026-12-20
Status: accepted. The Wii U backend and blocking sockets came later; see the notes
under Consequences.

## Context

Wii software does not use a host socket API. libogc opens
`/dev/net/ncd/manage`, checks the link, opens `/dev/net/kd/request` for NWC24
startup, then opens `/dev/net/ip/top` and issues FreeBSD-shaped
`IOCTL_SO_*` and `IOCTLV_SO_*` calls; retail titles use the same IOS modules.
Two ways to give a guest connectivity:

1. **LLE:** emulate the wireless driver (`/dev/net/wd`), the interface
   configuration module (`/dev/net/ncd`) and IOS's own TCP/IP stack. The guest
   would run against an emulated Wi-Fi link, including its scan and join
   protocol.
2. **HLE at the IOS ABI:** keep the IOS calls but terminate them in the host's
   socket stack. The guest still runs its own network library and protocol
   code; only the socket system calls cross into the host.

The Wi-Fi driver has no public specification, and the parts games observe
(scan results, link quality, WPA state) are large and console-specific.
Connectivity, not radio behaviour, is what makes homebrew usable first.

## Decision

Terminate `/dev/net/ip/top` in host sockets.

- `cpu/include/wii/net.h` owns the interface address, netmask, gateway,
  broadcast, MAC and a table of host sockets. `cpu/src/net.c` implements it
  with the host's BSD sockets. At first the Wii U build had no backend;
  it now compiles the same one (see Consequences).
- `cpu/src/ios.c` exposes the model as `/dev/net/ip/top`,
  `/dev/net/ncd/manage` and `/dev/net/kd/request`. The first covers TCP and UDP
  `socket`, `bind`, `connect`, `listen`, `accept`, `sendto`, `recvfrom`,
  `shutdown`, `fcntl`, `setsockopt`, address lookups and the
  `SO_GETINTERFACEOPT` interface table that libogc's `if_config()` reads.
  NCD reports the link up and the model's MAC; NWC24 startup succeeds.
- Guest descriptors are small indices into the model's table, not host
  descriptors. Closing `/dev/net/ip/top` closes every socket the module owned.
- Every host socket is nonblocking. A call that would block returns `-EAGAIN`
  (or `-EINPROGRESS` from `connect`), so a guest cannot stall the interpreter.
  IOS's asynchronous reply path, where a blocking IOS call completes later, is
  not modelled yet; guests must poll for now. *(Modelled since 2026-12-20; see
  Consequences.)*
- `/dev/net/wd` is not offered. A title that drives the radio directly still
  fails at open, which is honest about what is emulated.

## Consequences

- The libogc network startup chain and `if_config()` complete, and homebrew
  can use TCP and UDP without any per-program patch. The address is the
  host's, found by asking the routing table which local address reaches the
  Internet, with a private fallback when there is no route (`run_guest`
  prints it).
- libogc's blocking `net_init()` waits on an LWP queue whose wake is part of
  the still-open guest scheduler work (`docs/todos.md`, "Guest threading").
  The `net_probe` fixture therefore drives the same chain through
  `net_init_async()` and polls its callback; the IOS side needs no further
  change when the scheduler wakes sleeping threads.
  *Later finding (2026-12-20):* the wake worked; vIOS replied so fast that
  the whole chain, and the callback's broadcast, finished before the guest
  reached its sleep. Replies now take `WII_IOS_REPLY_LATENCY` (20 us), and
  `net_init()` returns.
- The guest shares the host's network identity: no NAT, no separate DHCP
  lease, and the host's firewall applies. This is the same trade-off Dolphin
  makes.
- DNS (`SO_GETHOSTBYNAME`), `poll`/`select` with real timeouts, IPv6 and the
  blocking reply path remain open. A guest that expects blocking `recv` sees
  `EAGAIN` and must retry.
  *Later finding (2026-12-20):* LibreShop uses blocking sockets and gave up
  on the first `EINPROGRESS`. Sockets now start blocking, as on IOS, and
  remember the mode the guest sets (`F_SETFL`, `SOCK_NONBLOCK`). On a
  blocking socket, a `connect`, `accept`, `sendto` or `recvfrom` (without
  `MSG_DONTWAIT`) that would block is held without a reply and retried every
  millisecond of guest time from `wii_ios_tick`; it is answered when it
  completes. The host sockets stay nonblocking, so the guest's other threads
  keep running. `SO_GETHOSTBYNAME` resolves through the host's
  `getaddrinfo` (IPv4) and lays out the hostent the way libogc relocates
  it. Still open: `poll`/`select`, IPv6, and lookups that block the
  emulator while the host resolver answers.
- Tests drive the real IPC mailbox and real loopback sockets. They cover the
  libogc startup sequence, TCP listen/accept/connect/send/recv, UDP source
  addressing, interface options and close cleanup. The libogc fixture drives
  `net_init_async()` plus `if_config()` and a full TCP echo.
- The Wii U build compiles the same backend: wut exposes nsysnet through the
  BSD calls (starting the socket library and `ACConnectAsync` before
  `main`, and mapping `fcntl(O_NONBLOCK)` to `SO_NONBLOCK`). Only the
  address differs: it comes from `ACGetAssignedAddress`, with a /24 netmask
  and no gateway, since nn::ac reports neither. `net_probe` passes on a
  retail Wii U (2026-12-20).
