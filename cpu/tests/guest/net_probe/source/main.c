/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Network fixture: libogc's real network layer against the VM's /dev/net.
 *
 * Runs net_init_async() (the callback chain used by net_init, without the
 * LWP queue sleep that the guest scheduler cannot wake yet) and
 * if_config(), then opens a TCP listener and a client on 127.0.0.1,
 * accepts the connection and sends one message each way. This exercises the
 * libogc socket wrappers and IOS_IoctlvFormat buffers, not a hand-written
 * copy of the ABI.
 *
 * Results are stored at 0x80001000 for run_guest to dump:
 *   [0] number of the first failed step, 0 when every step passed
 *   [1] the failed step's result (0 when every step passed)
 *   [2] net_gethostip()
 *   [3] the listener's port
 *   [4] bytes received by the accepted socket (5 expected)
 *   [5] bytes received by the client (5 expected)
 *   [6] length of if_config's local IP string
 *   [7] length of if_config's netmask string
 *   [9] the last network call attempted (see the OUT[9] markers)
 */

#include <gccore.h>
#include <network.h>
#include <errno.h>
#include <string.h>

#define OUT ((volatile u32 *) 0x80001000)
#define RETRIES 10000

static u32 s_step;
static volatile s32 s_init_result = -EBUSY;

static s32
init_callback(s32 result, void *usrdata)
{
   (void) usrdata;
   s_init_result = result;
   return 0;
}

static bool
check(bool passed, s32 result)
{
   s_step++;
   if (!passed && OUT[0] == 0) {
      OUT[0] = s_step;
      OUT[1] = (u32) result;
   }
   return passed;
}

/* Nonblocking sockets report EAGAIN until the operation can complete. */
static s32
recv_all(s32 socket, void *buffer, s32 length)
{
   for (u32 i = 0; i < RETRIES; i++) {
      const s32 result = net_recv(socket, buffer, length, 0);
      if (result != -EAGAIN && result != -EWOULDBLOCK) {
         return result;
      }
   }
   return -EAGAIN;
}

static s32
accept_wait(s32 listener, struct sockaddr *address, socklen_t *length)
{
   for (u32 i = 0; i < RETRIES; i++) {
      const s32 result = net_accept(listener, address, length);
      if (result != -EAGAIN && result != -EWOULDBLOCK) {
         return result;
      }
   }
   return -EAGAIN;
}

int
main(void)
{
   char ip[32] = { 0 };
   char netmask[32] = { 0 };
   char gateway[32] = { 0 };
   struct sockaddr_in address;
   socklen_t address_length = sizeof(address);
   s32 listener = -1;
   s32 client = -1;
   s32 accepted = -1;
   s32 result = 0;

   memset((void *) OUT, 0xEE, 64);
   OUT[0] = 0;
   OUT[1] = 0;

   OUT[9] = 1;
   result = net_init_async(init_callback, NULL);
   if (!check(result == 0, result)) {
      goto done;
   }
   for (u32 i = 0; i < 10000000 && s_init_result == -EBUSY; i++) {
   }
   result = s_init_result;
   if (!check(result == 0, result)) {
      goto done;
   }

   OUT[9] = 2;
   result = if_config(ip, netmask, gateway, true, 16);
   if (!check(result == 0, result)) {
      goto done;
   }

   OUT[9] = 3;
   listener = net_socket(AF_INET, SOCK_STREAM, 0);
   if (!check(listener >= 0, listener)) {
      goto done;
   }

   memset(&address, 0, sizeof(address));
   address.sin_len = sizeof(address);
   address.sin_family = AF_INET;
   address.sin_addr.s_addr = htonl(0x7F000001u);
   address.sin_port = 0;
   OUT[9] = 4;
   result = net_bind(listener, (struct sockaddr *) &address, sizeof(address));
   if (!check(result == 0, result)) {
      goto done;
   }

   address_length = sizeof(address);
   OUT[9] = 5;
   result = net_getsockname(listener, (struct sockaddr *) &address, &address_length);
   if (!check(result == 0, result)) {
      goto done;
   }
   OUT[3] = (u32) ntohs(address.sin_port);
   OUT[6] = (u32) strlen(ip);
   OUT[7] = (u32) strlen(netmask);

   OUT[9] = 6;
   result = net_listen(listener, 1);
   if (!check(result == 0, result)) {
      goto done;
   }

   OUT[9] = 7;
   client = net_socket(AF_INET, SOCK_STREAM, 0);
   if (!check(client >= 0, client)) {
      goto done;
   }

   OUT[9] = 8;
   result = net_connect(client, (struct sockaddr *) &address, sizeof(address));
   for (u32 i = 0; i < RETRIES && (result == -EINPROGRESS || result == -EALREADY);
        i++) {
      result = net_connect(client, (struct sockaddr *) &address, sizeof(address));
   }
   if (!check(result == 0, result)) {
      goto done;
   }

   address_length = sizeof(address);
   OUT[9] = 9;
   accepted = accept_wait(listener, (struct sockaddr *) &address, &address_length);
   if (!check(accepted >= 0, accepted)) {
      goto done;
   }

   OUT[9] = 10;
   result = net_send(client, "hello", 5, 0);
   if (!check(result == 5, result)) {
      goto done;
   }
   char buffer[8] = { 0 };
   OUT[9] = 11;
   result = recv_all(accepted, buffer, 5);
   OUT[4] = (u32) result;
   if (!check(result == 5 && memcmp(buffer, "hello", 5) == 0, result)) {
      goto done;
   }

   OUT[9] = 12;
   result = net_send(accepted, "world", 5, 0);
   if (!check(result == 5, result)) {
      goto done;
   }
   memset(buffer, 0, sizeof(buffer));
   OUT[9] = 13;
   result = recv_all(client, buffer, 5);
   OUT[5] = (u32) result;
   if (!check(result == 5 && memcmp(buffer, "world", 5) == 0, result)) {
      goto done;
   }

   OUT[2] = net_gethostip();

done:
   if (accepted >= 0) {
      net_close(accepted);
   }
   if (client >= 0) {
      net_close(client);
   }
   if (listener >= 0) {
      net_close(listener);
   }

   /* The host and Wii U runners end the run at an sc with the exit marker
    * in r0 (WII_SC_EXIT_MARKER, "TUCX"); any other sc is a system call. */
   __asm__ volatile("lis 0, 0x5455\n\tori 0, 0, 0x4358\n\tsc" : : : "r0", "memory");

   for (;;) {
   }
   return 0;
}
