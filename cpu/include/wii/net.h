/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file net.h
 * @brief Host-backed IPv4 sockets behind the vIOS network devices.
 *
 * @defgroup wii_net Network model
 * @{
 *
 * The guest reaches the network through IOS modules, not through a host
 * socket API: libogc opens `/dev/net/ip/top` and issues `IOCTL_SO_*` calls,
 * and before that it opens `/dev/net/ncd/manage` and `/dev/net/kd/request`
 * to check the link and start the network. ::wii_net owns what those calls
 * need in one place: the interface address and MAC, and a table of host
 * sockets that guest descriptors refer to.
 *
 * IOS socket calls are asynchronous and may block an IOS thread; this model
 * is synchronous and every host socket is nonblocking, so a call that would
 * block returns `-EAGAIN` (or `-EINPROGRESS` for a connect still in progress)
 * instead of stalling the guest thread. Each socket remembers whether the
 * guest asked for nonblocking mode; for a blocking one, vIOS holds the
 * request and retries it until it completes, as IOS would before replying.
 *
 * Addresses are four bytes in network order, the same bytes the guest's
 * `sockaddr_in` holds; ports are host-order integers.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** @brief Guest socket descriptors a ::wii_net can hand out. */
#define WII_NET_MAX_SOCKETS 16

/** @brief One guest descriptor and the host socket behind it. */
typedef struct wii_net_slot
{
   /** True while the descriptor is in use. */
   bool open;
   /** Host descriptor, or -1 when free. */
   int host;
   /** The guest made the socket nonblocking (SOCK_NONBLOCK, F_SETFL). */
   bool nonblocking;
   /** A TCP socket, as opposed to UDP. */
   bool stream;
   /** A stream with a peer (connected or accepted): wii_net_pump drains it. */
   bool connected;
   /** Bytes read from the host socket that the guest has not read yet. */
   uint8_t *rx;
   /** Offset of the first unread byte in rx. */
   size_t rx_start;
   /** Unread bytes in rx. */
   size_t rx_length;
   /** Allocated size of rx. */
   size_t rx_capacity;
   /** What follows the buffered bytes: 0 more may come, 1 the end of the
    *  stream, below 0 an IOS error (such as a reset) to report. */
   int rx_end;
} wii_net_slot;

/** @brief Interface configuration and the open socket table. */
typedef struct wii_net
{
   /** True when the host can create sockets. */
   bool available;
   /** IPv4 address, network order. */
   uint8_t ip[4];
   /** IPv4 netmask, network order. */
   uint8_t netmask[4];
   /** IPv4 broadcast address, network order. */
   uint8_t broadcast[4];
   /** IPv4 default gateway, network order (zero when unknown). */
   uint8_t gateway[4];
   /** Interface MAC address. */
   uint8_t mac[6];
   /** Guest descriptors, indexed by the number the guest holds. */
   wii_net_slot sockets[WII_NET_MAX_SOCKETS];
} wii_net;

/**
 * @brief Initialise the model and detect the host's IPv4 interface.
 *
 * Opens no long-lived socket; a temporary UDP socket asks the routing table
 * which local address reaches the Internet. Without a route the model keeps
 * a private fallback address so a guest still completes startup.
 *
 * @param net Model to initialise.
 *
 * @return true when this host can create sockets. On the Wii U build there is
 *         no host socket backend yet and this returns false; the network
 *         devices then stay closed.
 */
bool
wii_net_init(wii_net *net);

/** @brief Close every guest socket and forget the configuration. */
void
wii_net_shutdown(wii_net *net);

/**
 * @brief Override the interface address.
 *
 * Sets the broadcast address from the address and netmask. The MAC is left
 * alone.
 */
void
wii_net_set_address(wii_net *net, const uint8_t ip[4], const uint8_t netmask[4],
                    const uint8_t gateway[4]);

/** @brief The address as IOS reports it: four bytes packed into a word. */
uint32_t
wii_net_gethostid(const wii_net *net);

/** @brief Create a host socket and return the guest descriptor, or -errno. */
int
wii_net_open_socket(wii_net *net, int domain, int type, int protocol);

/** @brief Close a guest descriptor. */
int
wii_net_close(wii_net *net, int descriptor);

/** @brief Bind to an address and port. */
int
wii_net_bind(wii_net *net, int descriptor, const uint8_t address[4], uint16_t port);

/** @brief Connect, completing immediately on loopback or returning -EINPROGRESS. */
int
wii_net_connect(wii_net *net, int descriptor, const uint8_t address[4], uint16_t port);

/** @brief Listen with a backlog. */
int
wii_net_listen(wii_net *net, int descriptor, int backlog);

/**
 * @brief Accept a connection.
 *
 * @param[out] accepted Receives the new guest descriptor.
 * @param[out] address  Optional peer address.
 * @param[out] port     Optional peer port.
 *
 * @return 0, or -errno (-EAGAIN when no connection is waiting).
 */
int
wii_net_accept(wii_net *net, int descriptor, int *accepted, uint8_t address[4],
               uint16_t *port);

/** @brief The local address and port of a socket. */
int
wii_net_getsockname(wii_net *net, int descriptor, uint8_t address[4], uint16_t *port);

/** @brief The peer address and port of a socket. */
int
wii_net_getpeername(wii_net *net, int descriptor, uint8_t address[4], uint16_t *port);

/**
 * @brief Send bytes, optionally to a datagram destination.
 *
 * @param address Destination, or NULL for a connected socket.
 *
 * @return Bytes sent, or -errno.
 */
int
wii_net_send(wii_net *net, int descriptor, const void *data, size_t length,
             unsigned flags, const uint8_t address[4], uint16_t port);

/**
 * @brief Read what has arrived on every connected stream into its buffer.
 *
 * IOS reads a TCP stream into its own buffers whatever the guest does, so
 * the peer sees the data taken at network speed. A host socket read only
 * when the guest calls recv instead holds back a slow guest's peer, and
 * some servers then give up: they end the response with a reset, and the
 * host discards whatever was still unread (LibreShop's downloads lost
 * their last bytes this way). Call this often, as wii_ios_tick does. A
 * buffer stops growing at a fixed limit; past it the data waits in the
 * host socket as before.
 */
void
wii_net_pump(wii_net *net);

/**
 * @brief Receive bytes, optionally reporting the datagram source.
 *
 * A connected stream is read from its buffer (see wii_net_pump). A reset
 * or the end of the stream is reported only after the buffered data.
 *
 * @param[out] address Source address, or NULL.
 * @param[out] port    Source port, or NULL.
 * @param[out] has_address True when a source address was reported.
 *
 * @return Bytes received (0 at end of stream), or -errno.
 */
int
wii_net_recv(wii_net *net, int descriptor, void *data, size_t length, unsigned flags,
             uint8_t address[4], uint16_t *port, bool *has_address);

/** @brief Whether the guest made a socket nonblocking; false for a bad one. */
bool
wii_net_is_nonblocking(const wii_net *net, int descriptor);

/**
 * @brief Set or clear the guest's nonblocking mode on a socket.
 *
 * The host socket stays nonblocking either way; vIOS uses the mode to
 * decide whether a call that would block is answered or held.
 *
 * @return 0, or a negative IOS error for a bad descriptor.
 */
int
wii_net_set_nonblocking(wii_net *net, int descriptor, bool nonblocking);

/** @brief Most IPv4 addresses wii_net_resolve() reports for one name. */
#define WII_NET_MAX_ADDRESSES 16

/**
 * @brief Look a host name up with the host's resolver (IPv4 only).
 *
 * Blocks until the host's resolver answers, as IOS's own lookup does.
 *
 * @param net        The model.
 * @param name       Host name or dotted address, NUL-terminated.
 * @param addresses  Receives the addresses, network order, without repeats.
 * @param max        Capacity of `addresses`.
 *
 * @return The number of addresses (at least 1), or a negative IOS error
 *         when the name does not resolve.
 */
int
wii_net_resolve(wii_net *net, const char *name, uint8_t addresses[][4], unsigned max);

/** @brief Shut down one or both directions of a connection. */
int
wii_net_socket_shutdown(wii_net *net, int descriptor, int how);

/**
 * @brief Set a socket option.
 *
 * Translates the FreeBSD option numbers the guest uses to the host's.
 *
 * @return 0, or -errno.
 */
int
wii_net_setsockopt(wii_net *net, int descriptor, int level, int option,
                   const void *value, unsigned length);

#ifdef __cplusplus
}
#endif

/** @} */
