/* SPDX-License-Identifier: GPL-2.0-or-later */
/* getifaddrs() and IFF_* are not visible under strict C99 on glibc. */
#if !defined(__WIIU__) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE
#endif

#include "wii/net.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

/* IOS reports sockets errors as ordinals from its own table (the one libogc's
 * soc_common.c maps back), not as host errno values. */
#define NET_IOS_EACCES 2
#define NET_IOS_EADDRINUSE 3
#define NET_IOS_EADDRNOTAVAIL 4
#define NET_IOS_EAFNOSUPPORT 5
#define NET_IOS_EAGAIN 6
#define NET_IOS_EALREADY 7
#define NET_IOS_EBADF 8
#define NET_IOS_ECONNABORTED 13
#define NET_IOS_ECONNREFUSED 14
#define NET_IOS_ECONNRESET 15
#define NET_IOS_EDESTADDRREQ 17
#define NET_IOS_EHOSTUNREACH 23
#define NET_IOS_EINPROGRESS 26
#define NET_IOS_EINTR 27
#define NET_IOS_EINVAL 28
#define NET_IOS_EIO 29
#define NET_IOS_EISCONN 30
#define NET_IOS_ELOOP 32
#define NET_IOS_EMFILE 33
#define NET_IOS_EMSGSIZE 35
#define NET_IOS_ENAMETOOLONG 37
#define NET_IOS_ENETDOWN 38
#define NET_IOS_ENETRESET 39
#define NET_IOS_ENETUNREACH 40
#define NET_IOS_ENFILE 41
#define NET_IOS_ENOBUFS 42
#define NET_IOS_ENODEV 44
#define NET_IOS_ENOENT 45
#define NET_IOS_ENOMEM 49
#define NET_IOS_ENOPROTOOPT 51
#define NET_IOS_ENOSPC 52
#define NET_IOS_ENOTCONN 56
#define NET_IOS_ENOTDIR 57
#define NET_IOS_ENOTSOCK 59
#define NET_IOS_ENOTSUP 60
#define NET_IOS_EOPNOTSUPP 63
#define NET_IOS_EOVERFLOW 64
#define NET_IOS_EPERM 65
#define NET_IOS_EPIPE 66
#define NET_IOS_EPROTONOSUPPORT 68
#define NET_IOS_EPROTOTYPE 69
#define NET_IOS_ETIMEDOUT 76

#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

/* On the Wii U, wut puts nsysnet behind the same BSD calls: it starts the
 * socket library and the network connection (ACConnectAsync) before main,
 * maps fcntl(O_NONBLOCK) to SO_NONBLOCK and reports errors in errno. Only
 * the interface address needs the console's own API. */
#if defined(__WIIU__)
#include <nn/ac.h>
#endif

#if defined(__APPLE__) || defined(__FreeBSD__)
#include <ifaddrs.h>
#include <net/if.h>
#endif

#if defined(__linux__)
#include <ifaddrs.h>
#include <net/if.h>
#endif

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

/* Guest socket constants (FreeBSD, which IOS follows). */
#define NET_AF_INET 2
#define NET_SOCK_STREAM 1
#define NET_SOCK_DGRAM 2
#define NET_SOCK_NONBLOCK 0x20000000
#define NET_SOCK_CLOEXEC 0x10000000
#define NET_SOL_SOCKET 0xFFFF
#define NET_SO_REUSEADDR 0x0004
#define NET_SO_KEEPALIVE 0x0008
#define NET_SO_BROADCAST 0x0020
#define NET_SO_LINGER 0x0080
#define NET_SO_OOBINLINE 0x0100
#define NET_SO_REUSEPORT 0x0200
#define NET_SO_SNDBUF 0x1001
#define NET_SO_RCVBUF 0x1002
#define NET_SO_SNDLOWAT 0x1003
#define NET_SO_RCVLOWAT 0x1004
#define NET_SO_SNDTIMEO 0x1005
#define NET_SO_RCVTIMEO 0x1006
#define NET_SO_ERROR 0x1007
#define NET_SO_TYPE 0x1008


/* Translate a host error to the ordinal IOS would have returned. Unknown
 * errors become EINVAL rather than a number the guest would misread. */
static int
net_ios_error(int error)
{
   if (error == EAGAIN || error == EWOULDBLOCK) {
      return NET_IOS_EAGAIN;
   }
   if (error == EINPROGRESS) {
      return NET_IOS_EINPROGRESS;
   }
   if (error == EALREADY) {
      return NET_IOS_EALREADY;
   }
   if (error == EISCONN) {
      return NET_IOS_EISCONN;
   }
   if (error == EACCES) {
      return NET_IOS_EACCES;
   }
   if (error == EADDRINUSE) {
      return NET_IOS_EADDRINUSE;
   }
   if (error == EADDRNOTAVAIL) {
      return NET_IOS_EADDRNOTAVAIL;
   }
   if (error == EAFNOSUPPORT) {
      return NET_IOS_EAFNOSUPPORT;
   }
   if (error == EBADF) {
      return NET_IOS_EBADF;
   }
   if (error == ECONNABORTED) {
      return NET_IOS_ECONNABORTED;
   }
   if (error == ECONNREFUSED) {
      return NET_IOS_ECONNREFUSED;
   }
   if (error == ECONNRESET) {
      return NET_IOS_ECONNRESET;
   }
   if (error == EDESTADDRREQ) {
      return NET_IOS_EDESTADDRREQ;
   }
   if (error == EHOSTUNREACH) {
      return NET_IOS_EHOSTUNREACH;
   }
   if (error == EINTR) {
      return NET_IOS_EINTR;
   }
   if (error == EINVAL) {
      return NET_IOS_EINVAL;
   }
   if (error == EIO) {
      return NET_IOS_EIO;
   }
   if (error == ELOOP) {
      return NET_IOS_ELOOP;
   }
   if (error == EMFILE) {
      return NET_IOS_EMFILE;
   }
   if (error == EMSGSIZE) {
      return NET_IOS_EMSGSIZE;
   }
   if (error == ENAMETOOLONG) {
      return NET_IOS_ENAMETOOLONG;
   }
   if (error == ENETDOWN) {
      return NET_IOS_ENETDOWN;
   }
   if (error == ENETRESET) {
      return NET_IOS_ENETRESET;
   }
   if (error == ENETUNREACH) {
      return NET_IOS_ENETUNREACH;
   }
   if (error == ENFILE) {
      return NET_IOS_ENFILE;
   }
   if (error == ENOBUFS) {
      return NET_IOS_ENOBUFS;
   }
   if (error == ENODEV) {
      return NET_IOS_ENODEV;
   }
   if (error == ENOENT) {
      return NET_IOS_ENOENT;
   }
   if (error == ENOMEM) {
      return NET_IOS_ENOMEM;
   }
   if (error == ENOPROTOOPT) {
      return NET_IOS_ENOPROTOOPT;
   }
   if (error == ENOSPC) {
      return NET_IOS_ENOSPC;
   }
   if (error == ENOTCONN) {
      return NET_IOS_ENOTCONN;
   }
   if (error == ENOTDIR) {
      return NET_IOS_ENOTDIR;
   }
   if (error == ENOTSOCK) {
      return NET_IOS_ENOTSOCK;
   }
   if (error == ENOTSUP || error == EOPNOTSUPP) {
      return NET_IOS_EOPNOTSUPP;
   }
   if (error == EOVERFLOW) {
      return NET_IOS_EOVERFLOW;
   }
   if (error == EPERM) {
      return NET_IOS_EPERM;
   }
   if (error == EPIPE) {
      return NET_IOS_EPIPE;
   }
   if (error == EPROTONOSUPPORT) {
      return NET_IOS_EPROTONOSUPPORT;
   }
   if (error == EPROTOTYPE) {
      return NET_IOS_EPROTOTYPE;
   }
   if (error == ETIMEDOUT) {
      return NET_IOS_ETIMEDOUT;
   }
   return NET_IOS_EINVAL;
}

static int
net_error(void)
{
   return -net_ios_error(errno ? errno : EIO);
}

static wii_net_slot *
net_slot(wii_net *net, int descriptor)
{
   if (!net || descriptor < 0 || descriptor >= WII_NET_MAX_SOCKETS ||
       !net->sockets[descriptor].open) {
      errno = EBADF;
      return NULL;
   }
   return &net->sockets[descriptor];
}

static int
net_alloc_slot(wii_net *net, int host, bool stream)
{
   for (unsigned i = 0; i < WII_NET_MAX_SOCKETS; i++) {
      wii_net_slot *slot = &net->sockets[i];
      if (!slot->open) {
         memset(slot, 0, sizeof(*slot));
         slot->open = true;
         slot->host = host;
         slot->stream = stream;
         return (int) i;
      }
   }
   return -NET_IOS_EMFILE;
}

/* Close a slot's host socket and drop what it buffered. */
static int
net_free_slot(wii_net_slot *slot)
{
   const int host = slot->host;
   free(slot->rx);
   memset(slot, 0, sizeof(*slot));
   slot->host = -1;
   return close(host);
}

/* Receive buffer every host socket asks for. IOS reads the stream into
 * its own buffers however slowly the guest calls recv; a host socket with a
 * small window instead makes some servers end a response with a reset
 * rather than a clean close (seen with LibreShop's downloads). */
#if defined(__WIIU__)
/* Not on the Wii U: its socket library has a small shared buffer pool, and
 * 4 MiB sockets starved it (LibreShop hung at boot). */
#define NET_HOST_RCVBUF 0
#else
#define NET_HOST_RCVBUF (4 * 1024 * 1024)
#endif

/* Most a stream buffers for the guest before the data is left in the host
 * socket. The Wii U shares its memory with the guest's. */
#if defined(__WIIU__)
#define NET_RX_MAX (8u * 1024u * 1024u)
#else
#define NET_RX_MAX (32u * 1024u * 1024u)
#endif
#define NET_RX_FIRST (64u * 1024u)

/* Make room at the end of a slot's buffer; false at the limit. */
static bool
net_rx_reserve(wii_net_slot *slot)
{
   if (slot->rx_start > 0) {
      memmove(slot->rx, slot->rx + slot->rx_start, slot->rx_length);
      slot->rx_start = 0;
   }
   if (slot->rx_length < slot->rx_capacity) {
      return true;
   }
   if (slot->rx_capacity >= NET_RX_MAX) {
      return false;
   }
   size_t capacity = slot->rx_capacity ? slot->rx_capacity * 2u : NET_RX_FIRST;
   if (capacity > NET_RX_MAX) {
      capacity = NET_RX_MAX;
   }
   uint8_t *grown = realloc(slot->rx, capacity);
   if (!grown) {
      return false;
   }
   slot->rx = grown;
   slot->rx_capacity = capacity;
   return true;
}

/* Read what the host socket holds into the slot's buffer. */
static void
net_drain(wii_net_slot *slot)
{
   if (!slot->open || !slot->connected || slot->rx_end != 0) {
      return;
   }
   while (net_rx_reserve(slot)) {
      const ssize_t got = recv(slot->host, slot->rx + slot->rx_length,
                               slot->rx_capacity - slot->rx_length, 0);
      if (got > 0) {
         slot->rx_length += (size_t) got;
         continue;
      }
      if (got == 0) {
         slot->rx_end = 1;
         return;
      }
      if (errno == EINTR) {
         continue;
      }
      if (errno != EAGAIN && errno != EWOULDBLOCK) {
         slot->rx_end = -net_ios_error(errno);
      }
      return;
   }
}

void
wii_net_pump(wii_net *net)
{
   if (!net) {
      return;
   }
   for (unsigned i = 0; i < WII_NET_MAX_SOCKETS; i++) {
      net_drain(&net->sockets[i]);
   }
}

static void
net_set_receive_buffer(int host)
{
   const int size = NET_HOST_RCVBUF;
   if (size > 0) {
      (void) setsockopt(host, SOL_SOCKET, SO_RCVBUF, &size, sizeof(size));
   }
}

static bool
net_set_nonblocking(int host)
{
   const int flags = fcntl(host, F_GETFL, 0);
   if (flags < 0) {
      return false;
   }
   return fcntl(host, F_SETFL, flags | O_NONBLOCK) >= 0;
}

static void
net_from_host(struct sockaddr_in *destination, const uint8_t address[4], uint16_t port)
{
   memset(destination, 0, sizeof(*destination));
   destination->sin_family = AF_INET;
   destination->sin_port = htons(port);
   memcpy(&destination->sin_addr, address, 4);
}

static void
net_to_host(const struct sockaddr_in *source, uint8_t address[4], uint16_t *port)
{
   if (address) {
      memcpy(address, &source->sin_addr, 4);
   }
   if (port) {
      *port = ntohs(source->sin_port);
   }
}

static void
net_compute_broadcast(wii_net *net)
{
   for (unsigned i = 0; i < 4; i++) {
      net->broadcast[i] = (uint8_t) (net->ip[i] | (uint8_t) ~net->netmask[i]);
   }
}

#if defined(__WIIU__)

/* The console's address once its network connection is up. nn::ac does not
 * report the netmask or gateway, so the guest sees a /24 and no gateway
 * (libogc only prints them). */
static void
net_detect_address(wii_net *net)
{
   static const uint8_t fallback_ip[4] = { 10, 0, 1, 30 };
   static const uint8_t mask[4] = { 255, 255, 255, 0 };
   static const uint8_t gateway[4] = { 0, 0, 0, 0 };
   uint32_t ip = 0;

   /* Returns at once when wut's ACConnectAsync has already connected. */
   (void) ACConnect();
   if (NNResult_IsFailure(ACGetAssignedAddress(&ip)) || ip == 0) {
      memcpy(net->ip, fallback_ip, 4);
   } else {
      net->ip[0] = (uint8_t) (ip >> 24);
      net->ip[1] = (uint8_t) (ip >> 16);
      net->ip[2] = (uint8_t) (ip >> 8);
      net->ip[3] = (uint8_t) ip;
   }
   memcpy(net->netmask, mask, 4);
   memcpy(net->gateway, gateway, 4);
   net_compute_broadcast(net);
}

#else

/* Use the address the routing table would use for an outside host, and the
 * netmask and broadcast of the interface that owns it. */
static void
net_detect_address(wii_net *net)
{
   static const uint8_t fallback_ip[4] = { 10, 0, 1, 30 };
   static const uint8_t fallback_mask[4] = { 255, 255, 255, 0 };
   static const uint8_t fallback_gateway[4] = { 0, 0, 0, 0 };
   const int probe = socket(AF_INET, SOCK_DGRAM, 0);
   struct sockaddr_in remote;
   struct sockaddr_in local;
   socklen_t length = sizeof(local);
   uint8_t address[4] = { 0, 0, 0, 0 };

   if (probe >= 0) {
      net_from_host(&remote, (const uint8_t[]) { 8, 8, 8, 8 }, 53);
      if (connect(probe, (struct sockaddr *) &remote, sizeof(remote)) == 0 &&
          getsockname(probe, (struct sockaddr *) &local, &length) == 0) {
         memcpy(address, &local.sin_addr, 4);
      }
      close(probe);
   }

   memcpy(net->ip, address, 4);
   memcpy(net->netmask, fallback_mask, 4);
   memcpy(net->gateway, fallback_gateway, 4);

   bool found = false;
   struct ifaddrs *interfaces = NULL;
   if (getifaddrs(&interfaces) == 0) {
      for (const struct ifaddrs *entry = interfaces; entry; entry = entry->ifa_next) {
         if (!entry->ifa_addr || entry->ifa_addr->sa_family != AF_INET ||
             !entry->ifa_netmask) {
            continue;
         }
         const struct sockaddr_in *entry_address =
            (const struct sockaddr_in *) entry->ifa_addr;
         const bool matches = address[0] || address[1] || address[2] || address[3]
                                 ? memcmp(&entry_address->sin_addr, address, 4) == 0
                                 : (entry->ifa_flags & IFF_LOOPBACK) == 0;
         if (matches) {
            if (!address[0] && !address[1] && !address[2] && !address[3]) {
               memcpy(net->ip, &entry_address->sin_addr, 4);
            }
            memcpy(net->netmask, &((const struct sockaddr_in *) entry->ifa_netmask)
                                     ->sin_addr,
                   4);
            found = true;
            break;
         }
      }
      freeifaddrs(interfaces);
   }

   if (!found) {
      memcpy(net->ip, fallback_ip, 4);
      memcpy(net->netmask, fallback_mask, 4);
      memcpy(net->gateway, fallback_gateway, 4);
   }
   net_compute_broadcast(net);
}

#endif /* __WIIU__ */

static int
net_option_to_host(int level, int option)
{
   if (level == NET_SOL_SOCKET) {
      switch (option) {
      case NET_SO_REUSEADDR:
         return SO_REUSEADDR;
      case NET_SO_KEEPALIVE:
         return SO_KEEPALIVE;
      case NET_SO_BROADCAST:
         return SO_BROADCAST;
      case NET_SO_LINGER:
         return SO_LINGER;
      case NET_SO_OOBINLINE:
         return SO_OOBINLINE;
#ifdef SO_REUSEPORT
      case NET_SO_REUSEPORT:
         return SO_REUSEPORT;
#endif
      case NET_SO_SNDBUF:
         return SO_SNDBUF;
      case NET_SO_RCVBUF:
         return SO_RCVBUF;
#ifdef SO_SNDLOWAT
      case NET_SO_SNDLOWAT:
         return SO_SNDLOWAT;
#endif
#ifdef SO_RCVLOWAT
      case NET_SO_RCVLOWAT:
         return SO_RCVLOWAT;
#endif
#ifdef SO_SNDTIMEO
      case NET_SO_SNDTIMEO:
         return SO_SNDTIMEO;
#endif
#ifdef SO_RCVTIMEO
      case NET_SO_RCVTIMEO:
         return SO_RCVTIMEO;
#endif
      case NET_SO_ERROR:
         return SO_ERROR;
      case NET_SO_TYPE:
         return SO_TYPE;
      default:
         return -1;
      }
   }
   if (level == 0 || level == 6) {
      return option;
   }
   return -1;
}

bool
wii_net_init(wii_net *net)
{
   if (!net) {
      return false;
   }
   memset(net, 0, sizeof(*net));
   for (unsigned i = 0; i < WII_NET_MAX_SOCKETS; i++) {
      net->sockets[i].host = -1;
   }
   /* A fixed Nintendo OUI keeps guest-visible identity stable between runs. */
   static const uint8_t mac[6] = { 0x00, 0x17, 0xAB, 0x12, 0x34, 0x56 };
   memcpy(net->mac, mac, sizeof(net->mac));

   const int probe = socket(AF_INET, SOCK_STREAM, 0);
   if (probe < 0) {
      return false;
   }
   close(probe);
   net->available = true;
   net_detect_address(net);
   return true;
}

void
wii_net_shutdown(wii_net *net)
{
   if (!net) {
      return;
   }
   for (unsigned i = 0; i < WII_NET_MAX_SOCKETS; i++) {
      if (net->sockets[i].open) {
         (void) net_free_slot(&net->sockets[i]);
      }
   }
   net->available = false;
}

void
wii_net_set_address(wii_net *net, const uint8_t ip[4], const uint8_t netmask[4],
                    const uint8_t gateway[4])
{
   if (!net || !ip || !netmask || !gateway) {
      return;
   }
   memcpy(net->ip, ip, 4);
   memcpy(net->netmask, netmask, 4);
   memcpy(net->gateway, gateway, 4);
   net_compute_broadcast(net);
}

uint32_t
wii_net_gethostid(const wii_net *net)
{
   if (!net) {
      return 0;
   }
   return ((uint32_t) net->ip[0] << 24) | ((uint32_t) net->ip[1] << 16) |
          ((uint32_t) net->ip[2] << 8) | net->ip[3];
}

int
wii_net_open_socket(wii_net *net, int domain, int type, int protocol)
{
   if (!net || !net->available) {
      return -NET_IOS_ENETDOWN;
   }
   if (domain != NET_AF_INET) {
      return -NET_IOS_EAFNOSUPPORT;
   }
   const bool nonblocking = (type & NET_SOCK_NONBLOCK) != 0;
   type &= ~(NET_SOCK_NONBLOCK | NET_SOCK_CLOEXEC);
   if (type != NET_SOCK_STREAM && type != NET_SOCK_DGRAM) {
      return -NET_IOS_EPROTOTYPE;
   }

   const int host = socket(AF_INET, type, protocol);
   if (host < 0) {
      return net_error();
   }
   if (!net_set_nonblocking(host)) {
      const int error = net_error();
      close(host);
      return error;
   }
#ifdef SO_NOSIGPIPE
   const int one = 1;
   (void) setsockopt(host, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
   net_set_receive_buffer(host);
   const int descriptor = net_alloc_slot(net, host, type == NET_SOCK_STREAM);
   if (descriptor < 0) {
      close(host);
      return descriptor;
   }
   net->sockets[descriptor].nonblocking = nonblocking;
   return descriptor;
}

int
wii_net_close(wii_net *net, int descriptor)
{
   wii_net_slot *slot = net_slot(net, descriptor);
   if (!slot) {
      return -NET_IOS_EBADF;
   }
   return net_free_slot(slot) == 0 ? 0 : net_error();
}

int
wii_net_bind(wii_net *net, int descriptor, const uint8_t address[4], uint16_t port)
{
   const wii_net_slot *slot = net_slot(net, descriptor);
   if (!slot || !address) {
      return -NET_IOS_EBADF;
   }
   struct sockaddr_in local;
   net_from_host(&local, address, port);
   return bind(slot->host, (const struct sockaddr *) &local, sizeof(local)) == 0
             ? 0
             : net_error();
}

/* A stream's connect completed: from now on wii_net_pump reads it. */
static int
net_connected(wii_net_slot *slot)
{
   slot->connected = slot->stream;
   return 0;
}

int
wii_net_connect(wii_net *net, int descriptor, const uint8_t address[4], uint16_t port)
{
   wii_net_slot *slot = net_slot(net, descriptor);
   if (!slot || !address) {
      return -NET_IOS_EBADF;
   }
   struct sockaddr_in remote;
   net_from_host(&remote, address, port);
   if (connect(slot->host, (const struct sockaddr *) &remote, sizeof(remote)) == 0) {
      return net_connected(slot);
   }
   if (errno == EISCONN) {
      return net_connected(slot);
   }
   if (errno != EINPROGRESS && errno != EALREADY && errno != EAGAIN) {
      return net_error();
   }

   /* A nonblocking connect to a local or reachable peer often completes
    * before the guest asks again; report that now instead of EINPROGRESS. */
   struct pollfd wait = { .fd = slot->host, .events = POLLOUT };
   if (poll(&wait, 1, 0) > 0) {
      int error = 0;
      socklen_t length = sizeof(error);
      if (getsockopt(slot->host, SOL_SOCKET, SO_ERROR, &error, &length) == 0 &&
          error == 0) {
         return net_connected(slot);
      }
      if (error) {
         return -net_ios_error(error);
      }
   }
   return -NET_IOS_EINPROGRESS;
}

int
wii_net_listen(wii_net *net, int descriptor, int backlog)
{
   const wii_net_slot *slot = net_slot(net, descriptor);
   if (!slot) {
      return -NET_IOS_EBADF;
   }
   return listen(slot->host, backlog) == 0 ? 0 : net_error();
}

int
wii_net_accept(wii_net *net, int descriptor, int *accepted, uint8_t address[4],
               uint16_t *port)
{
   const wii_net_slot *slot = net_slot(net, descriptor);
   if (!slot || !accepted) {
      return -NET_IOS_EBADF;
   }
   struct sockaddr_in peer;
   socklen_t length = sizeof(peer);
   const int host = accept(slot->host, (struct sockaddr *) &peer, &length);
   if (host < 0) {
      return net_error();
   }
   if (!net_set_nonblocking(host)) {
      const int error = net_error();
      close(host);
      return error;
   }
#ifdef SO_NOSIGPIPE
   const int one = 1;
   (void) setsockopt(host, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
   net_set_receive_buffer(host);
   const int guest = net_alloc_slot(net, host, true);
   if (guest < 0) {
      close(host);
      return guest;
   }
   net->sockets[guest].connected = true;
   if (address || port) {
      net_to_host(&peer, address, port);
   }
   *accepted = guest;
   return 0;
}

int
wii_net_getsockname(wii_net *net, int descriptor, uint8_t address[4], uint16_t *port)
{
   const wii_net_slot *slot = net_slot(net, descriptor);
   if (!slot) {
      return -NET_IOS_EBADF;
   }
   struct sockaddr_in local;
   socklen_t length = sizeof(local);
   if (getsockname(slot->host, (struct sockaddr *) &local, &length) != 0) {
      return net_error();
   }
   net_to_host(&local, address, port);
   return 0;
}

int
wii_net_getpeername(wii_net *net, int descriptor, uint8_t address[4], uint16_t *port)
{
   const wii_net_slot *slot = net_slot(net, descriptor);
   if (!slot) {
      return -NET_IOS_EBADF;
   }
   struct sockaddr_in peer;
   socklen_t length = sizeof(peer);
   if (getpeername(slot->host, (struct sockaddr *) &peer, &length) != 0) {
      return net_error();
   }
   net_to_host(&peer, address, port);
   return 0;
}

int
wii_net_send(wii_net *net, int descriptor, const void *data, size_t length,
             unsigned flags, const uint8_t address[4], uint16_t port)
{
   const wii_net_slot *slot = net_slot(net, descriptor);
   if (!slot) {
      return -NET_IOS_EBADF;
   }
   ssize_t sent;
   if (address) {
      struct sockaddr_in remote;
      net_from_host(&remote, address, port);
      sent = sendto(slot->host, data, length, (int) flags | MSG_NOSIGNAL,
                    (const struct sockaddr *) &remote, sizeof(remote));
   } else {
      sent = send(slot->host, data, length, (int) flags | MSG_NOSIGNAL);
   }
   return sent >= 0 ? (int) sent : net_error();
}

/* recv on a connected stream: the buffered bytes first, then what ended
 * the stream. MSG_PEEK leaves the bytes in place. The source is the peer,
 * as recvfrom on a host stream reports it. */
static int
net_recv_stream(wii_net_slot *slot, void *data, size_t length, unsigned flags,
                uint8_t address[4], uint16_t *port, bool *has_address)
{
   if (has_address) {
      *has_address = false;
      struct sockaddr_in peer;
      socklen_t peer_length = sizeof(peer);
      if ((address || port) &&
          getpeername(slot->host, (struct sockaddr *) &peer, &peer_length) == 0) {
         net_to_host(&peer, address, port);
         *has_address = true;
      }
   }
   net_drain(slot);
   if (slot->rx_length > 0 || length == 0) {
      const size_t count = length < slot->rx_length ? length : slot->rx_length;
      if (count) {
         memcpy(data, slot->rx + slot->rx_start, count);
      }
      if (!(flags & MSG_PEEK)) {
         slot->rx_start += count;
         slot->rx_length -= count;
      }
      return (int) count;
   }
   if (slot->rx_end < 0) {
      /* An error is reported once; the stream then reads as ended. */
      const int error = slot->rx_end;
      slot->rx_end = 1;
      return error;
   }
   return slot->rx_end > 0 ? 0 : -NET_IOS_EAGAIN;
}

int
wii_net_recv(wii_net *net, int descriptor, void *data, size_t length, unsigned flags,
             uint8_t address[4], uint16_t *port, bool *has_address)
{
   wii_net_slot *slot = net_slot(net, descriptor);
   if (!slot) {
      return -NET_IOS_EBADF;
   }
   if (slot->connected) {
      return net_recv_stream(slot, data, length, flags, address, port, has_address);
   }
   struct sockaddr_in peer;
   struct sockaddr *source = address || port ? (struct sockaddr *) &peer : NULL;
   socklen_t source_length = sizeof(peer);
   const ssize_t received =
      recvfrom(slot->host, data, length, (int) flags, source, source ? &source_length : NULL);
   if (received < 0) {
      return net_error();
   }
   if (has_address) {
      *has_address = source != NULL && received >= 0;
   }
   if (source && received >= 0) {
      net_to_host(&peer, address, port);
   }
   return (int) received;
}

bool
wii_net_is_nonblocking(const wii_net *net, int descriptor)
{
   if (!net || descriptor < 0 || descriptor >= WII_NET_MAX_SOCKETS ||
       !net->sockets[descriptor].open) {
      return false;
   }
   return net->sockets[descriptor].nonblocking;
}

int
wii_net_set_nonblocking(wii_net *net, int descriptor, bool nonblocking)
{
   wii_net_slot *slot = net_slot(net, descriptor);
   if (!slot) {
      return -NET_IOS_EBADF;
   }
   slot->nonblocking = nonblocking;
   return 0;
}

int
wii_net_resolve(wii_net *net, const char *name, uint8_t addresses[][4], unsigned max)
{
   if (!net || !net->available || !name || !name[0] || max == 0) {
      return -NET_IOS_EINVAL;
   }
   struct addrinfo hints;
   memset(&hints, 0, sizeof(hints));
   hints.ai_family = AF_INET;
   hints.ai_socktype = SOCK_STREAM;
   struct addrinfo *results = NULL;
   if (getaddrinfo(name, NULL, &hints, &results) != 0 || !results) {
      return -NET_IOS_EHOSTUNREACH;
   }
   unsigned count = 0;
   for (const struct addrinfo *entry = results; entry && count < max; entry = entry->ai_next) {
      if (entry->ai_family != AF_INET || !entry->ai_addr) {
         continue;
      }
      const struct sockaddr_in *in = (const struct sockaddr_in *) (const void *) entry->ai_addr;
      uint8_t address[4];
      memcpy(address, &in->sin_addr.s_addr, 4);
      bool seen = false;
      for (unsigned i = 0; i < count && !seen; i++) {
         seen = memcmp(addresses[i], address, 4) == 0;
      }
      if (!seen) {
         memcpy(addresses[count++], address, 4);
      }
   }
   freeaddrinfo(results);
   return count ? (int) count : -NET_IOS_EHOSTUNREACH;
}

int
wii_net_socket_shutdown(wii_net *net, int descriptor, int how)
{
   const wii_net_slot *slot = net_slot(net, descriptor);
   if (!slot) {
      return -NET_IOS_EBADF;
   }
   return shutdown(slot->host, how) == 0 ? 0 : net_error();
}

int
wii_net_setsockopt(wii_net *net, int descriptor, int level, int option,
                   const void *value, unsigned length)
{
   const wii_net_slot *slot = net_slot(net, descriptor);
   if (!slot || !value) {
      return -NET_IOS_EBADF;
   }
   const int host_level = level == NET_SOL_SOCKET ? SOL_SOCKET : level;
   const int host_option = net_option_to_host(level, option);
   if (host_option < 0) {
      return -NET_IOS_ENOPROTOOPT;
   }
   if (NET_HOST_RCVBUF > 0 && level == NET_SOL_SOCKET && option == NET_SO_RCVBUF &&
       length >= sizeof(int)) {
      /* Keep the large host buffer; a smaller one only slows the stream. */
      int requested = 0;
      memcpy(&requested, value, sizeof(requested));
      if (requested < NET_HOST_RCVBUF) {
         return 0;
      }
   }
   return setsockopt(slot->host, host_level, host_option, value, (socklen_t) length) == 0
             ? 0
             : net_error();
}


