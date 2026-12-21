/* SPDX-License-Identifier: GPL-2.0-or-later */
/* /dev/net through the IPC mailbox.
 *
 * The ioctl numbers, the 8-byte IOS sockaddr_in and the libogc startup
 * sequence come from libogc's network_wii.c, not from ios.c. The sockets are
 * real host sockets on loopback: this is the layer that replaces IOS's own
 * TCP/IP stack, so a fake backend would not exercise it. */
#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE

#include "test.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "wii/ios.h"
#include "wii/net.h"

/* IPC commands (libogc ipc.c). */
#define CMD_OPEN   1u
#define CMD_CLOSE  2u
#define CMD_IOCTL  6u
#define CMD_IOCTLV 7u

/* /dev/net/ip/top ioctls and ioctlvs (libogc network_wii.c). */
#define SO_ACCEPT     0x01u
#define SO_BIND       0x02u
#define SO_CLOSE      0x03u
#define SO_CONNECT    0x04u
#define SO_FCNTL      0x05u
#define SO_GETPEERNAME 0x06u
#define SO_GETSOCKNAME 0x07u
#define SO_SETSOCKOPT 0x09u
#define SO_LISTEN     0x0Au
#define SO_RECVFROM   0x0Cu
#define SO_SENDTO     0x0Du
#define SO_SHUTDOWN   0x0Eu
#define SO_SOCKET     0x0Fu
#define SO_GETHOSTID  0x10u
#define SO_GETHOSTBYNAME 0x11u
#define SO_GETINTERFACEOPT 0x1Cu
#define SO_STARTUP    0x1Fu

/* /dev/net/ncd/manage and /dev/net/kd/request. */
#define NCD_GETLINKSTATUS 0x07u
#define NCD_GETMACADDRESS 0x08u
#define NWC24_STARTUP     0x06u

/* SO_GETINTERFACEOPT options. */
#define SO_GETINTERFACEOPT_MAC       0x1004u
#define SO_GETINTERFACEOPT_LINKSTATE 0x1005u
#define SO_GETINTERFACEOPT_IPCONFIG  0x4003u
#define SO_GETINTERFACEOPT_ROUTING_SIZE 0x4005u
#define SO_GETINTERFACEOPT_ROUTING   0x4006u

/* Guest MEM2 addresses, and the physical form libogc puts in IPC requests. */
#define MEM2 0x90000000u
#define PHYS(guest) ((guest) - 0x80000000u)
#define REQUEST 0x90001000u
#define REQUEST2 0x90007000u
#define INPUT   0x90002000u
#define OUTPUT  0x90003000u
#define OUTPUT2 0x90004000u
#define PATH    0x90005000u
#define VECTORS 0x90006000u
#define DATA    0x90010000u

#define IPC_RESULT_NOENT 0xFFFFFFFAu /* -6 */
#define IPC_RESULT_INVALID 0xFFFFFFFCu /* -4 */
#define IOS_EINPROGRESS (-26)
#define CMD_REPLY 8u
/* send_request's result for a request vIOS is holding (no reply yet). */
#define HELD 0x7FFFFFFF
#define IOS_EAGAIN (-6)

typedef struct net_fixture
{
   uint8_t *mem1;
   uint8_t *mem2;
   wii_memory memory;
   wii_ios ios;
   wii_net net;
} net_fixture;

static void
fixture_init(net_fixture *f)
{
   memset(f, 0, sizeof(*f));
   f->mem1 = calloc(1, 0x100000);
   f->mem2 = calloc(1, 0x100000);
   WII_CHECK(f->mem1 != NULL && f->mem2 != NULL);
   WII_CHECK(wii_memory_init(&f->memory, f->mem1, 0x100000, f->mem2, 0x100000));
   WII_CHECK(wii_ios_init(&f->ios, &f->memory));
   WII_CHECK(wii_net_init(&f->net));
   /* A deterministic interface, so assertions do not depend on the host's
    * address or whether it has a route. */
   const uint8_t ip[4] = { 127, 0, 0, 1 };
   const uint8_t netmask[4] = { 255, 0, 0, 0 };
   const uint8_t gateway[4] = { 127, 0, 0, 1 };
   wii_net_set_address(&f->net, ip, netmask, gateway);
   wii_ios_attach_net(&f->ios, &f->net);
}

static void
fixture_free(net_fixture *f)
{
   wii_net_shutdown(&f->net);
   free(f->mem1);
   free(f->mem2);
}

static void
put_bytes(net_fixture *f, uint32_t address, const void *data, size_t size)
{
   WII_CHECK(wii_mem_write_bytes(&f->memory, address, data, size));
}

static void
put_u32(net_fixture *f, uint32_t address, uint32_t value)
{
   WII_CHECK(wii_mem_write(&f->memory, address, 4, value));
}

/* Complete the IPC handshake for the last request so replies do not pile up
 * in the model's queue during a test. */
static void
consume_reply(net_fixture *f)
{
   wii_ios_tick(&f->ios);
   WII_CHECK(wii_mem_write(&f->memory, WII_IPC_BASE + 4u, 4, 0x04u));
}

/* The result of the request at `request`, or HELD while it has no reply. */
static int32_t
request_result(net_fixture *f, uint32_t request)
{
   uint32_t command = 0;
   uint32_t result = 0;
   WII_CHECK(wii_mem_read(&f->memory, request, 4, &command));
   WII_CHECK(wii_mem_read(&f->memory, request + 4u, 4, &result));
   return command == CMD_REPLY ? (int32_t) result : HELD;
}

static int32_t
send_request_at(net_fixture *f, uint32_t request, uint32_t command, uint32_t fd, uint32_t a0,
                uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4)
{
   const uint32_t words[8] = { command, 0, fd, a0, a1, a2, a3, a4 };

   for (unsigned i = 0; i < 8; i++) {
      put_u32(f, request + i * 4u, words[i]);
   }
   put_u32(f, WII_IPC_BASE + 0u, PHYS(request));
   put_u32(f, WII_IPC_BASE + 4u, 1u);
   const int32_t result = request_result(f, request);
   consume_reply(f);
   return result;
}

static int32_t
send_request(net_fixture *f, uint32_t command, uint32_t fd, uint32_t a0, uint32_t a1,
             uint32_t a2, uint32_t a3, uint32_t a4)
{
   return send_request_at(f, REQUEST, command, fd, a0, a1, a2, a3, a4);
}

static int32_t
open_path(net_fixture *f, const char *path)
{
   uint8_t buffer[64] = { 0 };
   const size_t length = strlen(path) + 1u;
   WII_CHECK(length <= sizeof(buffer));
   memcpy(buffer, path, length);
   put_bytes(f, PATH, buffer, sizeof(buffer));
   return send_request(f, CMD_OPEN, 0, PHYS(PATH), 0, 0, 0, 0);
}

static int32_t
close_fd(net_fixture *f, uint32_t fd)
{
   return send_request(f, CMD_CLOSE, fd, 0, 0, 0, 0, 0);
}

static int32_t
ioctl_call(net_fixture *f, uint32_t fd, uint32_t ioctl, uint32_t input,
           uint32_t input_length, uint32_t output, uint32_t output_length)
{
   return send_request(f, CMD_IOCTL, fd, ioctl, input, input_length, output,
                       output_length);
}

static void
set_vector(net_fixture *f, unsigned index, uint32_t guest, uint32_t length)
{
   put_u32(f, VECTORS + index * 8u, guest ? PHYS(guest) : 0);
   put_u32(f, VECTORS + index * 8u + 4u, length);
}

static int32_t
ioctlv_call(net_fixture *f, uint32_t fd, uint32_t ioctl, uint32_t count_in,
            uint32_t count_io)
{
   return send_request(f, CMD_IOCTLV, fd, ioctl, count_in, count_io, PHYS(VECTORS), 0);
}

static void
put_sockaddr(net_fixture *f, uint32_t address, const uint8_t ip[4], uint16_t port)
{
   uint8_t bytes[8] = { 8, 2, (uint8_t) (port >> 8), (uint8_t) port, 0, 0, 0, 0 };
   memcpy(bytes + 4, ip, 4);
   put_bytes(f, address, bytes, sizeof(bytes));
}

static int32_t
net_fcntl(net_fixture *f, uint32_t fd, uint32_t sd, uint32_t command, uint32_t flags)
{
   put_u32(f, INPUT + 0u, sd);
   put_u32(f, INPUT + 4u, command);
   put_u32(f, INPUT + 8u, flags);
   return ioctl_call(f, fd, SO_FCNTL, PHYS(INPUT), 12, 0, 0);
}

/* A socket as IOS creates it: blocking. */
static int32_t
net_socket_blocking(net_fixture *f, uint32_t fd, uint32_t type)
{
   put_u32(f, INPUT + 0u, 2u); /* AF_INET */
   put_u32(f, INPUT + 4u, type);
   put_u32(f, INPUT + 8u, 0u);
   return ioctl_call(f, fd, SO_SOCKET, PHYS(INPUT), 12, 0, 0);
}

/* A nonblocking socket (F_SETFL O_NONBLOCK), so tests can poll its calls. */
static int32_t
net_socket(net_fixture *f, uint32_t fd, uint32_t type)
{
   const int32_t sd = net_socket_blocking(f, fd, type);
   if (sd >= 0) {
      WII_CHECK_U32((uint32_t) net_fcntl(f, fd, (uint32_t) sd, 4u, 4u), 0);
   }
   return sd;
}

static int32_t
net_connect(net_fixture *f, uint32_t fd, uint32_t sd, const uint8_t ip[4], uint16_t port)
{
   put_u32(f, INPUT + 0u, sd);
   put_u32(f, INPUT + 4u, 1u); /* has_addr */
   put_sockaddr(f, INPUT + 8u, ip, port);
   return ioctl_call(f, fd, SO_CONNECT, PHYS(INPUT), 36, 0, 0);
}

static int32_t
net_listen(net_fixture *f, uint32_t fd, uint32_t sd, uint32_t backlog)
{
   put_u32(f, INPUT + 0u, sd);
   put_u32(f, INPUT + 4u, backlog);
   return ioctl_call(f, fd, SO_LISTEN, PHYS(INPUT), 8, 0, 0);
}

static int32_t
net_bind(net_fixture *f, uint32_t fd, uint32_t sd, const uint8_t ip[4], uint16_t port)
{
   put_u32(f, INPUT + 0u, sd);
   put_u32(f, INPUT + 4u, 1u); /* has_name */
   put_sockaddr(f, INPUT + 8u, ip, port);
   return ioctl_call(f, fd, SO_BIND, PHYS(INPUT), 36, 0, 0);
}

static int32_t
net_getsockname(net_fixture *f, uint32_t fd, uint32_t sd, uint8_t ip[4], uint16_t *port)
{
   put_u32(f, INPUT + 0u, sd);
   const int32_t result = ioctl_call(f, fd, SO_GETSOCKNAME, PHYS(INPUT), 4, PHYS(OUTPUT), 8);
   if (result >= 0) {
      uint8_t bytes[8] = { 0 };
      WII_CHECK(wii_mem_read_bytes(&f->memory, OUTPUT, bytes, sizeof(bytes)));
      if (ip) {
         memcpy(ip, bytes + 4, 4);
      }
      if (port) {
         *port = (uint16_t) ((bytes[2] << 8) | bytes[3]);
      }
   }
   return result;
}

static int32_t
net_accept(net_fixture *f, uint32_t fd, uint32_t sd)
{
   put_u32(f, INPUT + 0u, sd);
   return ioctl_call(f, fd, SO_ACCEPT, PHYS(INPUT), 4, PHYS(OUTPUT), 8);
}

static int32_t
net_send(net_fixture *f, uint32_t fd, uint32_t sd, const void *data, uint32_t length,
         const uint8_t destination[4], uint16_t port)
{
   put_bytes(f, DATA, data, length);
   put_u32(f, INPUT + 0u, sd);
   put_u32(f, INPUT + 4u, 0u); /* flags */
   put_u32(f, INPUT + 8u, destination ? 1u : 0u);
   if (destination) {
      put_sockaddr(f, INPUT + 12u, destination, port);
   }
   set_vector(f, 0, DATA, length);
   set_vector(f, 1, INPUT, 20);
   return ioctlv_call(f, fd, SO_SENDTO, 2, 0);
}

static int32_t
net_recv(net_fixture *f, uint32_t fd, uint32_t sd, uint32_t capacity, uint32_t from_length,
         uint32_t *from_guest)
{
   put_u32(f, INPUT + 0u, sd);
   put_u32(f, INPUT + 4u, 0u); /* flags */
   set_vector(f, 0, INPUT, 8);
   set_vector(f, 1, DATA, capacity);
   set_vector(f, 2, from_length ? OUTPUT2 : 0, from_length);
   if (from_guest) {
      *from_guest = OUTPUT2;
   }
   return ioctlv_call(f, fd, SO_RECVFROM, 1, 2);
}

WII_TEST(ios_net_init_chain_completes)
{
   net_fixture f;
   fixture_init(&f);

   /* libogc net_init: open manage, read link status, close it. */
   const int32_t manage = open_path(&f, "/dev/net/ncd/manage");
   WII_CHECK(manage >= 0);
   set_vector(&f, 0, OUTPUT, 0x20);
   WII_CHECK_U32((uint32_t) ioctlv_call(&f, (uint32_t) manage, NCD_GETLINKSTATUS, 0, 1), 0);
   uint32_t link = 0;
   WII_CHECK(wii_mem_read(&f.memory, OUTPUT, 4, &link));
   WII_CHECK_U32(link, 1);
   WII_CHECK_U32((uint32_t) close_fd(&f, (uint32_t) manage), 0);

   /* Then kd/request for NWC24 startup, whose output word is the result. */
   const int32_t kd = open_path(&f, "/dev/net/kd/request");
   WII_CHECK(kd >= 0);
   WII_CHECK_U32((uint32_t) ioctl_call(&f, (uint32_t) kd, NWC24_STARTUP, 0, 0,
                                       PHYS(OUTPUT), 0x20),
                 0);
   uint32_t nwc24 = 1;
   WII_CHECK(wii_mem_read(&f.memory, OUTPUT, 4, &nwc24));
   WII_CHECK_U32(nwc24, 0);
   WII_CHECK_U32((uint32_t) close_fd(&f, (uint32_t) kd), 0);

   /* Then ip/top: startup and an address must both succeed. */
   const int32_t top = open_path(&f, "/dev/net/ip/top");
   WII_CHECK(top >= 0);
   WII_CHECK_U32((uint32_t) ioctl_call(&f, (uint32_t) top, SO_STARTUP, 0, 0, 0, 0), 0);
   /* A malformed socket request returns IOS's EINVAL ordinal. */
   WII_CHECK_U32((uint32_t) ioctl_call(&f, (uint32_t) top, SO_SOCKET, 0, 0, 0, 0),
                 0xFFFFFFE4u);
   WII_CHECK_U32((uint32_t) ioctl_call(&f, (uint32_t) top, SO_GETHOSTID, 0, 0, 0, 0),
                 0x7F000001u);

   /* if_config reads the address table and the default route. */
   put_u32(&f, INPUT, 0xFFFEu);
   put_u32(&f, INPUT + 4u, SO_GETINTERFACEOPT_IPCONFIG);
   set_vector(&f, 0, INPUT, 8);
   set_vector(&f, 1, OUTPUT, 12);
   set_vector(&f, 2, OUTPUT2, 4);
   WII_CHECK_U32((uint32_t) ioctlv_call(&f, (uint32_t) top, SO_GETINTERFACEOPT, 1, 2), 0);
   uint32_t words[3] = { 0, 0, 0 };
   for (unsigned i = 0; i < 3; i++) {
      WII_CHECK(wii_mem_read(&f.memory, OUTPUT + i * 4u, 4, &words[i]));
   }
   WII_CHECK_U32(words[0], 0x7F000001u);
   WII_CHECK_U32(words[1], 0xFF000000u);
   WII_CHECK_U32(words[2], 0x7FFFFFFFu);

   put_u32(&f, INPUT + 4u, SO_GETINTERFACEOPT_ROUTING_SIZE);
   set_vector(&f, 1, OUTPUT, 4);
   WII_CHECK_U32((uint32_t) ioctlv_call(&f, (uint32_t) top, SO_GETINTERFACEOPT, 1, 2), 0);
   uint32_t routes = 0;
   WII_CHECK(wii_mem_read(&f.memory, OUTPUT, 4, &routes));
   WII_CHECK_U32(routes, 1);

   put_u32(&f, INPUT + 4u, SO_GETINTERFACEOPT_ROUTING);
   set_vector(&f, 1, OUTPUT, 24);
   WII_CHECK_U32((uint32_t) ioctlv_call(&f, (uint32_t) top, SO_GETINTERFACEOPT, 1, 2), 0);
   uint32_t gateway = 0;
   WII_CHECK(wii_mem_read(&f.memory, OUTPUT + 8u, 4, &gateway));
   WII_CHECK_U32(gateway, 0x7F000001u);

   WII_CHECK_U32((uint32_t) close_fd(&f, (uint32_t) top), 0);
   fixture_free(&f);
}

WII_TEST(ios_net_mac_and_link_options)
{
   net_fixture f;
   fixture_init(&f);

   const int32_t manage = open_path(&f, "/dev/net/ncd/manage");
   WII_CHECK(manage >= 0);
   set_vector(&f, 0, OUTPUT, 0x20);
   set_vector(&f, 1, OUTPUT2, 6);
   WII_CHECK_U32((uint32_t) ioctlv_call(&f, (uint32_t) manage, NCD_GETMACADDRESS, 0, 2), 0);
   uint8_t mac[6] = { 0 };
   WII_CHECK(wii_mem_read_bytes(&f.memory, OUTPUT2, mac, sizeof(mac)));
   WII_CHECK(memcmp(mac, f.net.mac, sizeof(mac)) == 0);
   WII_CHECK_U32((uint32_t) close_fd(&f, (uint32_t) manage), 0);

   const int32_t top = open_path(&f, "/dev/net/ip/top");
   WII_CHECK(top >= 0);
   put_u32(&f, INPUT, 0xFFFEu);
   put_u32(&f, INPUT + 4u, SO_GETINTERFACEOPT_LINKSTATE);
   set_vector(&f, 0, INPUT, 8);
   set_vector(&f, 1, OUTPUT, 4);
   set_vector(&f, 2, OUTPUT2, 4);
   WII_CHECK_U32((uint32_t) ioctlv_call(&f, (uint32_t) top, SO_GETINTERFACEOPT, 1, 2), 0);
   uint32_t state = 0;
   WII_CHECK(wii_mem_read(&f.memory, OUTPUT, 4, &state));
   WII_CHECK_U32(state, 1);

   put_u32(&f, INPUT + 4u, SO_GETINTERFACEOPT_MAC);
   set_vector(&f, 1, OUTPUT, 6);
   WII_CHECK_U32((uint32_t) ioctlv_call(&f, (uint32_t) top, SO_GETINTERFACEOPT, 1, 2), 0);
   WII_CHECK(wii_mem_read_bytes(&f.memory, OUTPUT, mac, sizeof(mac)));
   WII_CHECK(memcmp(mac, f.net.mac, sizeof(mac)) == 0);
   WII_CHECK_U32((uint32_t) close_fd(&f, (uint32_t) top), 0);
   fixture_free(&f);
}

WII_TEST(ios_net_tcp_loopback)
{
   net_fixture f;
   fixture_init(&f);

   const int listener = socket(AF_INET, SOCK_STREAM, 0);
   WII_CHECK(listener >= 0);
   struct sockaddr_in address;
   memset(&address, 0, sizeof(address));
   address.sin_family = AF_INET;
   address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
   address.sin_port = 0;
   WII_CHECK(bind(listener, (struct sockaddr *) &address, sizeof(address)) == 0);
   WII_CHECK(listen(listener, 1) == 0);
   const int listener_flags = fcntl(listener, F_GETFL, 0);
   WII_CHECK(fcntl(listener, F_SETFL, listener_flags | O_NONBLOCK) == 0);
   socklen_t address_length = sizeof(address);
   WII_CHECK(getsockname(listener, (struct sockaddr *) &address, &address_length) == 0);
   const uint16_t port = ntohs(address.sin_port);

   const int32_t top = open_path(&f, "/dev/net/ip/top");
   WII_CHECK(top >= 0);
   const int32_t sd = net_socket(&f, (uint32_t) top, 1u); /* SOCK_STREAM */
   WII_CHECK(sd >= 0);

   const uint8_t loopback[4] = { 127, 0, 0, 1 };
   int32_t connected = net_connect(&f, (uint32_t) top, (uint32_t) sd, loopback, port);
   for (unsigned i = 0; i < 1000 && connected == IOS_EINPROGRESS; i++) {
      connected = net_connect(&f, (uint32_t) top, (uint32_t) sd, loopback, port);
   }
   WII_CHECK_U32((uint32_t) connected, 0);

   struct pollfd waiting = { .fd = listener, .events = POLLIN };
   WII_CHECK(poll(&waiting, 1, 1000) > 0);
   const int accepted = accept(listener, NULL, NULL);
   WII_CHECK(accepted >= 0);
   if (accepted < 0) {
      close(listener);
      fixture_free(&f);
      return;
   }
   const int accepted_flags = fcntl(accepted, F_GETFL, 0);
   WII_CHECK(fcntl(accepted, F_SETFL, accepted_flags | O_NONBLOCK) == 0);

   const char ping[] = "ping";
   WII_CHECK_U32((uint32_t) net_send(&f, (uint32_t) top, (uint32_t) sd, ping, 4, NULL, 0),
                 4);
   char received[8] = { 0 };
   struct pollfd readable = { .fd = accepted, .events = POLLIN };
   WII_CHECK(poll(&readable, 1, 1000) > 0);
   WII_CHECK(read(accepted, received, 4) == 4);
   WII_CHECK(memcmp(received, ping, 4) == 0);

   WII_CHECK(write(accepted, "pong", 4) == 4);
   struct pollfd wait = { .fd = f.net.sockets[sd].host, .events = POLLIN };
   WII_CHECK(poll(&wait, 1, 1000) > 0);
   uint32_t from = 0;
   const int32_t got = net_recv(&f, (uint32_t) top, (uint32_t) sd, 16, 8, &from);
   WII_CHECK_U32((uint32_t) got, 4);
   WII_CHECK(wii_mem_read_bytes(&f.memory, DATA, received, 4));
   WII_CHECK(memcmp(received, "pong", 4) == 0);
   uint8_t peer[8] = { 0 };
   WII_CHECK(wii_mem_read_bytes(&f.memory, from, peer, sizeof(peer)));
   WII_CHECK_U32(peer[1], 2);

   /* Peer lookup, socket options and fcntl are part of libogc's path too. */
   put_u32(&f, INPUT, (uint32_t) sd);
   WII_CHECK_U32((uint32_t) ioctl_call(&f, (uint32_t) top, SO_GETPEERNAME, PHYS(INPUT), 4,
                                       PHYS(OUTPUT), 8),
                 0);
   WII_CHECK(wii_mem_read_bytes(&f.memory, OUTPUT, peer, sizeof(peer)));
   WII_CHECK_U32(peer[1], 2);
   WII_CHECK_U32(((uint32_t) peer[2] << 8) | peer[3], port);
   WII_CHECK(memcmp(peer + 4, loopback, 4) == 0);

   put_u32(&f, INPUT + 0u, (uint32_t) sd);
   put_u32(&f, INPUT + 4u, 0xFFFFu); /* SOL_SOCKET */
   put_u32(&f, INPUT + 8u, 0x1002u); /* SO_RCVBUF */
   put_u32(&f, INPUT + 12u, 4u);
   put_u32(&f, INPUT + 16u, 32768u);
   WII_CHECK_U32((uint32_t) ioctl_call(&f, (uint32_t) top, SO_SETSOCKOPT, PHYS(INPUT), 36,
                                       0, 0),
                 0);

   /* F_GETFL reports the mode the guest set: nonblocking, then blocking. */
   WII_CHECK_U32((uint32_t) net_fcntl(&f, (uint32_t) top, (uint32_t) sd, 3u, 0u), 4);
   WII_CHECK_U32((uint32_t) net_fcntl(&f, (uint32_t) top, (uint32_t) sd, 4u, 0u), 0);
   WII_CHECK_U32((uint32_t) net_fcntl(&f, (uint32_t) top, (uint32_t) sd, 3u, 0u), 0);

   put_u32(&f, INPUT + 0u, (uint32_t) sd);
   put_u32(&f, INPUT + 4u, 1u); /* SHUT_WR */
   WII_CHECK_U32((uint32_t) ioctl_call(&f, (uint32_t) top, SO_SHUTDOWN, PHYS(INPUT), 8, 0, 0),
                 0);

   put_u32(&f, INPUT, (uint32_t) sd);
   WII_CHECK_U32((uint32_t) ioctl_call(&f, (uint32_t) top, SO_CLOSE, PHYS(INPUT), 4, 0, 0),
                 0);
   WII_CHECK_U32((uint32_t) close_fd(&f, (uint32_t) top), 0);
   close(accepted);
   close(listener);
   fixture_free(&f);
}

WII_TEST(ios_net_guest_listen_and_accept)
{
   net_fixture f;
   fixture_init(&f);

   const int32_t top = open_path(&f, "/dev/net/ip/top");
   WII_CHECK(top >= 0);
   const int32_t listener = net_socket(&f, (uint32_t) top, 1u);
   WII_CHECK(listener >= 0);
   const uint8_t loopback[4] = { 127, 0, 0, 1 };
   WII_CHECK_U32((uint32_t) net_bind(&f, (uint32_t) top, (uint32_t) listener, loopback, 0), 0);
   WII_CHECK_U32((uint32_t) net_listen(&f, (uint32_t) top, (uint32_t) listener, 1), 0);

   uint16_t port = 0;
   WII_CHECK_U32((uint32_t) net_getsockname(&f, (uint32_t) top, (uint32_t) listener,
                                            NULL, &port),
                 0);
   WII_CHECK(port != 0);

   const int32_t client = net_socket(&f, (uint32_t) top, 1u);
   WII_CHECK(client >= 0);
   int32_t connected = net_connect(&f, (uint32_t) top, (uint32_t) client, loopback, port);
   for (unsigned i = 0; i < 1000 && connected == IOS_EINPROGRESS; i++) {
      connected = net_connect(&f, (uint32_t) top, (uint32_t) client, loopback, port);
   }
   WII_CHECK_U32((uint32_t) connected, 0);

   int32_t accepted = IOS_EAGAIN;
   for (unsigned i = 0; i < 1000 && accepted == IOS_EAGAIN; i++) {
      accepted = net_accept(&f, (uint32_t) top, (uint32_t) listener);
   }
   WII_CHECK(accepted >= 0);
   if (accepted < 0) {
      close_fd(&f, (uint32_t) top);
      fixture_free(&f);
      return;
   }

   WII_CHECK_U32((uint32_t) net_send(&f, (uint32_t) top, (uint32_t) client, "x", 1, NULL, 0),
                 1);
   /* vIOS may already have read the byte into its buffer: wait for the
    * guest to see it, not for data on the host socket. */
   uint32_t from = 0;
   int32_t got = IOS_EAGAIN;
   for (unsigned i = 0; i < 1000 && got == IOS_EAGAIN; i++) {
      struct pollfd wait = { .fd = f.net.sockets[accepted].host, .events = POLLIN };
      (void) poll(&wait, 1, 1);
      got = net_recv(&f, (uint32_t) top, (uint32_t) accepted, 4, 0, &from);
   }
   WII_CHECK_U32((uint32_t) got, 1);
   char byte = 0;
   WII_CHECK(wii_mem_read_bytes(&f.memory, DATA, &byte, 1));
   WII_CHECK(byte == 'x');

   WII_CHECK_U32((uint32_t) close_fd(&f, (uint32_t) top), 0);
   fixture_free(&f);
}

WII_TEST(ios_net_udp_loopback_reports_source)
{
   net_fixture f;
   fixture_init(&f);

   const int server = socket(AF_INET, SOCK_DGRAM, 0);
   WII_CHECK(server >= 0);
   struct sockaddr_in address;
   memset(&address, 0, sizeof(address));
   address.sin_family = AF_INET;
   address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
   address.sin_port = 0;
   WII_CHECK(bind(server, (struct sockaddr *) &address, sizeof(address)) == 0);
   const int server_flags = fcntl(server, F_GETFL, 0);
   WII_CHECK(fcntl(server, F_SETFL, server_flags | O_NONBLOCK) == 0);
   socklen_t address_length = sizeof(address);
   WII_CHECK(getsockname(server, (struct sockaddr *) &address, &address_length) == 0);
   const uint16_t server_port = ntohs(address.sin_port);

   const int32_t top = open_path(&f, "/dev/net/ip/top");
   WII_CHECK(top >= 0);
   const int32_t sd = net_socket(&f, (uint32_t) top, 2u); /* SOCK_DGRAM */
   WII_CHECK(sd >= 0);

   const uint8_t loopback[4] = { 127, 0, 0, 1 };
   WII_CHECK_U32((uint32_t) net_send(&f, (uint32_t) top, (uint32_t) sd, "hi", 2,
                                     loopback, server_port),
                 2);

   char datagram[8] = { 0 };
   struct sockaddr_in source;
   socklen_t source_length = sizeof(source);
   struct pollfd waiting = { .fd = server, .events = POLLIN };
   WII_CHECK(poll(&waiting, 1, 1000) > 0);
   const ssize_t received =
      recvfrom(server, datagram, sizeof(datagram), 0, (struct sockaddr *) &source,
               &source_length);
   WII_CHECK(received == 2);
   WII_CHECK(memcmp(datagram, "hi", 2) == 0);

   WII_CHECK(sendto(server, "yo", 2, 0, (struct sockaddr *) &source,
                    sizeof(source)) == 2);
   struct pollfd guest_wait = { .fd = f.net.sockets[sd].host, .events = POLLIN };
   WII_CHECK(poll(&guest_wait, 1, 1000) > 0);
   uint32_t from = 0;
   const int32_t got = net_recv(&f, (uint32_t) top, (uint32_t) sd, 8, 8, &from);
   WII_CHECK_U32((uint32_t) got, 2);
   WII_CHECK(wii_mem_read_bytes(&f.memory, DATA, datagram, 2));
   WII_CHECK(memcmp(datagram, "yo", 2) == 0);
   uint8_t peer[8] = { 0 };
   WII_CHECK(wii_mem_read_bytes(&f.memory, from, peer, sizeof(peer)));
   WII_CHECK_U32(peer[1], 2);
   WII_CHECK_U32(((uint32_t) peer[2] << 8) | peer[3], server_port);

   WII_CHECK_U32((uint32_t) close_fd(&f, (uint32_t) top), 0);
   close(server);
   fixture_free(&f);
}

WII_TEST(ios_net_close_device_closes_sockets)
{
   net_fixture f;
   fixture_init(&f);

   const int32_t top = open_path(&f, "/dev/net/ip/top");
   WII_CHECK(top >= 0);
   const int32_t sd = net_socket(&f, (uint32_t) top, 1u);
   WII_CHECK(sd >= 0);
   WII_CHECK(f.net.sockets[sd].open);
   WII_CHECK_U32((uint32_t) close_fd(&f, (uint32_t) top), 0);
   WII_CHECK(!f.net.sockets[sd].open);
   fixture_free(&f);
}

WII_TEST(ios_net_second_open_is_rejected)
{
   net_fixture f;
   fixture_init(&f);

   const int32_t top = open_path(&f, "/dev/net/ip/top");
   WII_CHECK(top >= 0);
   WII_CHECK_U32((uint32_t) open_path(&f, "/dev/net/ip/top"), IPC_RESULT_INVALID);
   WII_CHECK_U32((uint32_t) close_fd(&f, (uint32_t) top), 0);
   fixture_free(&f);
}

WII_TEST(ios_net_without_a_model_is_not_available)
{
   net_fixture f;
   fixture_init(&f);
   wii_ios_attach_net(&f.ios, NULL);
   WII_CHECK_U32((uint32_t) open_path(&f, "/dev/net/ip/top"), IPC_RESULT_NOENT);
   fixture_free(&f);
}

static uint32_t
get_u32(net_fixture *f, uint32_t address)
{
   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&f->memory, address, 4, &value));
   return value;
}

/* SO_GETHOSTBYNAME fills the 0x460-byte buffer with a hostent whose
 * pointers are physical addresses inside it; libogc's net_gethostbyname()
 * relocates them assuming the name starts 0x10 bytes in. */
WII_TEST(ios_net_gethostbyname_resolves_localhost)
{
   net_fixture f;
   fixture_init(&f);
   const int32_t top = open_path(&f, "/dev/net/ip/top");
   WII_CHECK(top >= 0);

   put_bytes(&f, INPUT, "localhost", 10);
   WII_CHECK_U32((uint32_t) ioctl_call(&f, (uint32_t) top, SO_GETHOSTBYNAME, PHYS(INPUT),
                                       10, PHYS(OUTPUT), 0x460),
                 0);
   /* h_name, then the IPv4 type and address length. */
   WII_CHECK_U32(get_u32(&f, OUTPUT), PHYS(OUTPUT) + 0x10u);
   char name[16] = { 0 };
   WII_CHECK(wii_mem_read_bytes(&f.memory, OUTPUT + 0x10u, name, sizeof(name) - 1u));
   WII_CHECK(strcmp(name, "localhost") == 0);
   WII_CHECK_U32(get_u32(&f, OUTPUT + 8u), 0x00020004u);
   /* h_aliases is an empty list inside the buffer. */
   const uint32_t aliases = get_u32(&f, OUTPUT + 4u);
   WII_CHECK(aliases >= PHYS(OUTPUT) && aliases < PHYS(OUTPUT) + 0x460u);
   WII_CHECK_U32(get_u32(&f, aliases + 0x80000000u), 0);
   /* h_addr_list: 127.0.0.1, then the terminator. */
   const uint32_t list = get_u32(&f, OUTPUT + 12u);
   WII_CHECK(list >= PHYS(OUTPUT) && list < PHYS(OUTPUT) + 0x460u);
   const uint32_t first = get_u32(&f, list + 0x80000000u);
   WII_CHECK(first >= PHYS(OUTPUT) && first < PHYS(OUTPUT) + 0x460u);
   WII_CHECK_U32(get_u32(&f, first + 0x80000000u), 0x7F000001u);
   WII_CHECK_U32(get_u32(&f, list + 4u + 0x80000000u), 0);

   /* A name that cannot resolve, and a buffer too small, both fail. */
   put_bytes(&f, INPUT, "no-such-host.invalid", 21);
   WII_CHECK((int32_t) ioctl_call(&f, (uint32_t) top, SO_GETHOSTBYNAME, PHYS(INPUT), 21,
                                  PHYS(OUTPUT), 0x460) < 0);
   put_bytes(&f, INPUT, "localhost", 10);
   WII_CHECK((int32_t) ioctl_call(&f, (uint32_t) top, SO_GETHOSTBYNAME, PHYS(INPUT), 10,
                                  PHYS(OUTPUT), 0x100) < 0);
   WII_CHECK_U32((uint32_t) close_fd(&f, (uint32_t) top), 0);
   fixture_free(&f);
}

/* IOS does not reply to a call on a blocking socket until it completes;
 * vIOS holds the request and answers it from wii_ios_tick. */
WII_TEST(ios_net_blocking_socket_holds_recv_until_data)
{
   net_fixture f;
   fixture_init(&f);
   const int32_t top = open_path(&f, "/dev/net/ip/top");
   WII_CHECK(top >= 0);
   const uint8_t loopback[4] = { 127, 0, 0, 1 };

   /* A new socket is blocking, as on IOS. */
   const int32_t client = net_socket_blocking(&f, (uint32_t) top, 1u);
   WII_CHECK(client >= 0);
   WII_CHECK_U32((uint32_t) net_fcntl(&f, (uint32_t) top, (uint32_t) client, 3u, 0u), 0);

   const int32_t listener = net_socket(&f, (uint32_t) top, 1u);
   WII_CHECK(listener >= 0);
   WII_CHECK_U32((uint32_t) net_bind(&f, (uint32_t) top, (uint32_t) listener, loopback, 0), 0);
   WII_CHECK_U32((uint32_t) net_listen(&f, (uint32_t) top, (uint32_t) listener, 1), 0);
   uint16_t port = 0;
   WII_CHECK_U32((uint32_t) net_getsockname(&f, (uint32_t) top, (uint32_t) listener,
                                            NULL, &port),
                 0);

   /* The blocking connect replies once it has connected, never with
    * EINPROGRESS. */
   put_u32(&f, INPUT + 0u, (uint32_t) client);
   put_u32(&f, INPUT + 4u, 1u);
   put_sockaddr(&f, INPUT + 8u, loopback, port);
   int32_t connected = send_request_at(&f, REQUEST2, CMD_IOCTL, (uint32_t) top, SO_CONNECT,
                                       PHYS(INPUT), 36, 0, 0);
   for (unsigned i = 0; i < 1000 && connected == HELD; i++) {
      consume_reply(&f);
      connected = request_result(&f, REQUEST2);
   }
   WII_CHECK_U32((uint32_t) connected, 0);

   int32_t accepted = IOS_EAGAIN;
   for (unsigned i = 0; i < 1000 && accepted == IOS_EAGAIN; i++) {
      accepted = net_accept(&f, (uint32_t) top, (uint32_t) listener);
   }
   WII_CHECK(accepted >= 0);

   /* recvfrom with nothing to read is held, not answered with EAGAIN. */
   put_u32(&f, OUTPUT + 0u, (uint32_t) client);
   put_u32(&f, OUTPUT + 4u, 0u);
   put_u32(&f, VECTORS + 0x100u, PHYS(OUTPUT));
   put_u32(&f, VECTORS + 0x104u, 8u);
   put_u32(&f, VECTORS + 0x108u, PHYS(OUTPUT2));
   put_u32(&f, VECTORS + 0x10Cu, 16u);
   put_u32(&f, VECTORS + 0x110u, 0u);
   put_u32(&f, VECTORS + 0x114u, 0u);
   WII_CHECK_U32((uint32_t) send_request_at(&f, REQUEST2, CMD_IOCTLV, (uint32_t) top,
                                            SO_RECVFROM, 1, 2, PHYS(VECTORS + 0x100u), 0),
                 (uint32_t) HELD);
   for (unsigned i = 0; i < 5; i++) {
      consume_reply(&f);
   }
   WII_CHECK_U32((uint32_t) request_result(&f, REQUEST2), (uint32_t) HELD);

   /* Data from the peer completes it. */
   WII_CHECK_U32((uint32_t) net_send(&f, (uint32_t) top, (uint32_t) accepted, "hi", 2, NULL, 0),
                 2);
   /* vIOS retries held requests while it handles others, so the send may
    * already have completed the recvfrom (on Linux the loopback data is
    * there at once and it does). Wait for the result, not for data on the
    * socket, which may already have been read. */
   int32_t got = request_result(&f, REQUEST2);
   for (unsigned i = 0; i < 200 && got == HELD; i++) {
      struct pollfd wait = { .fd = f.net.sockets[client].host, .events = POLLIN };
      (void) poll(&wait, 1, 10);
      consume_reply(&f);
      got = request_result(&f, REQUEST2);
   }
   WII_CHECK_U32((uint32_t) got, 2);
   char text[2] = { 0, 0 };
   WII_CHECK(wii_mem_read_bytes(&f.memory, OUTPUT2, text, 2));
   WII_CHECK(memcmp(text, "hi", 2) == 0);

   /* With MSG_DONTWAIT the same call answers at once. */
   put_u32(&f, OUTPUT + 4u, 0x04u);
   WII_CHECK_U32((uint32_t) send_request_at(&f, REQUEST2, CMD_IOCTLV, (uint32_t) top,
                                            SO_RECVFROM, 1, 2, PHYS(VECTORS + 0x100u), 0),
                 (uint32_t) IOS_EAGAIN);

   WII_CHECK_U32((uint32_t) close_fd(&f, (uint32_t) top), 0);
   fixture_free(&f);
}

/* A slow reader with a small receive window makes some servers end a
 * response with a reset instead of a clean close (seen with LibreShop's
 * downloads). IOS buffers the stream itself, so host sockets keep a large
 * receive buffer, and a guest asking for a smaller one does not shrink it. */
/* IOS reads a stream into its own buffers as it arrives. Data that has
 * arrived is the guest's even if the peer then resets the connection, as
 * hbb1.oscwii.org does to a client that reads slowly: the host discards a
 * socket's unread data on a reset, so vIOS must have taken it already. */
WII_TEST(ios_net_stream_keeps_data_that_arrived_before_a_reset)
{
   net_fixture f;
   fixture_init(&f);

   const int listener = socket(AF_INET, SOCK_STREAM, 0);
   WII_CHECK(listener >= 0);
   struct sockaddr_in address;
   memset(&address, 0, sizeof(address));
   address.sin_family = AF_INET;
   address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
   WII_CHECK(bind(listener, (struct sockaddr *) &address, sizeof(address)) == 0);
   WII_CHECK(listen(listener, 1) == 0);
   socklen_t address_length = sizeof(address);
   WII_CHECK(getsockname(listener, (struct sockaddr *) &address, &address_length) == 0);
   const uint16_t port = ntohs(address.sin_port);

   const int32_t top = open_path(&f, "/dev/net/ip/top");
   WII_CHECK(top >= 0);
   const int32_t sd = net_socket(&f, (uint32_t) top, 1u); /* SOCK_STREAM */
   WII_CHECK(sd >= 0);
   const uint8_t loopback[4] = { 127, 0, 0, 1 };
   int32_t connected = net_connect(&f, (uint32_t) top, (uint32_t) sd, loopback, port);
   for (unsigned i = 0; i < 1000 && connected == IOS_EINPROGRESS; i++) {
      connected = net_connect(&f, (uint32_t) top, (uint32_t) sd, loopback, port);
   }
   WII_CHECK_U32((uint32_t) connected, 0);
   const int accepted = accept(listener, NULL, NULL);
   WII_CHECK(accepted >= 0);
   if (accepted < 0) {
      close(listener);
      fixture_free(&f);
      return;
   }

   /* The peer sends a response while the guest is busy elsewhere; IOS
    * keeps running meanwhile. */
   enum { SIZE = 256 * 1024 };
   uint8_t *sent = malloc(SIZE);
   uint8_t *got = malloc(SIZE);
   WII_CHECK(sent != NULL && got != NULL);
   for (unsigned i = 0; i < SIZE; i++) {
      sent[i] = (uint8_t) (i * 7u + (i >> 9));
   }
   const int flags = fcntl(accepted, F_GETFL, 0);
   WII_CHECK(fcntl(accepted, F_SETFL, flags | O_NONBLOCK) == 0);
   size_t written = 0;
   for (unsigned i = 0; i < 100000 && written < SIZE; i++) {
      const ssize_t n = write(accepted, sent + written, SIZE - written);
      if (n > 0) {
         written += (size_t) n;
      }
      wii_ios_tick(&f.ios);
   }
   WII_CHECK(written == SIZE);
   for (unsigned i = 0; i < 1000 && f.net.sockets[sd].rx_length < SIZE; i++) {
      struct pollfd wait = { .fd = f.net.sockets[sd].host, .events = POLLIN };
      (void) poll(&wait, 1, 1);
      wii_ios_tick(&f.ios);
   }

   /* Then it gives up with a reset before the guest has read any of it. */
   const struct linger abort_close = { .l_onoff = 1, .l_linger = 0 };
   WII_CHECK(setsockopt(accepted, SOL_SOCKET, SO_LINGER, &abort_close,
                        sizeof(abort_close)) == 0);
   close(accepted);
   struct pollfd reset = { .fd = f.net.sockets[sd].host, .events = POLLIN };
   (void) poll(&reset, 1, 1000);
   wii_ios_tick(&f.ios);

   /* The guest still reads all of it, and only then learns of the reset. */
   size_t total = 0;
   int32_t last = 0;
   for (unsigned i = 0; i < 1000; i++) {
      last = net_recv(&f, (uint32_t) top, (uint32_t) sd, 4096, 0, NULL);
      if (last <= 0) {
         break;
      }
      WII_CHECK(total + (size_t) last <= SIZE);
      if (total + (size_t) last > SIZE) {
         break;
      }
      WII_CHECK(wii_mem_read_bytes(&f.memory, DATA, got + total, (size_t) last));
      total += (size_t) last;
   }
   WII_CHECK(total == SIZE);
   WII_CHECK(memcmp(got, sent, total) == 0);
   WII_CHECK_U32((uint32_t) last, (uint32_t) -15); /* IOS ECONNRESET */
   WII_CHECK_U32((uint32_t) net_recv(&f, (uint32_t) top, (uint32_t) sd, 4096, 0, NULL), 0);

   free(sent);
   free(got);
   put_u32(&f, INPUT, (uint32_t) sd);
   WII_CHECK_U32((uint32_t) ioctl_call(&f, (uint32_t) top, SO_CLOSE, PHYS(INPUT), 4, 0, 0), 0);
   WII_CHECK_U32((uint32_t) close_fd(&f, (uint32_t) top), 0);
   close(listener);
   fixture_free(&f);
}

WII_TEST(ios_net_host_sockets_keep_a_large_receive_buffer)
{
   net_fixture f;
   fixture_init(&f);
   const int32_t top = open_path(&f, "/dev/net/ip/top");
   WII_CHECK(top >= 0);
   const int32_t sd = net_socket(&f, (uint32_t) top, 1u);
   WII_CHECK(sd >= 0);

   int size = 0;
   socklen_t length = sizeof(size);
   WII_CHECK(getsockopt(f.net.sockets[sd].host, SOL_SOCKET, SO_RCVBUF, &size, &length) == 0);
   WII_CHECK(size >= 1024 * 1024);

   put_u32(&f, INPUT + 0u, (uint32_t) sd);
   put_u32(&f, INPUT + 4u, 0xFFFFu); /* SOL_SOCKET */
   put_u32(&f, INPUT + 8u, 0x1002u); /* SO_RCVBUF */
   put_u32(&f, INPUT + 12u, 4u);
   put_u32(&f, INPUT + 16u, 32768u);
   WII_CHECK_U32((uint32_t) ioctl_call(&f, (uint32_t) top, SO_SETSOCKOPT, PHYS(INPUT), 36,
                                       0, 0),
                 0);
   length = sizeof(size);
   WII_CHECK(getsockopt(f.net.sockets[sd].host, SOL_SOCKET, SO_RCVBUF, &size, &length) == 0);
   WII_CHECK(size >= 1024 * 1024);

   WII_CHECK_U32((uint32_t) close_fd(&f, (uint32_t) top), 0);
   fixture_free(&f);
}
