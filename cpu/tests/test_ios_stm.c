/* SPDX-License-Identifier: GPL-2.0-or-later */
/* /dev/stm through the IPC mailbox. Ioctl numbers and buffers from libogc's
 * stm.c (the guest side: IOCTL_STM_*, __STM_SetEventHook and
 * __STMEventHandler), events from WiiBrew's "/dev/stm/eventhook", not from
 * ios.c. */
#include "test.h"

#include <stdlib.h>
#include <string.h>

#include "wii/ios.h"

#define CMD_OPEN  1u
#define CMD_CLOSE 2u
#define CMD_IOCTL 6u

#define STM_EVENTHOOK  0x1000u /* on /dev/stm/eventhook, completes on an event */
#define STM_RELEASE_EH 0x3002u /* on /dev/stm/immediate */
#define STM_LEDMODE    0x6002u

#define EVENT_RESET 0x00020000u
#define EVENT_POWER 0x00000800u

#define HOOK_REQUEST 0x90001000u
#define REQUEST      0x90001100u
#define PATH         0x90002000u
#define HOOK_IN      0x90003000u
#define HOOK_OUT     0x90003100u
#define PENDING      0xDEADBEEFu
#define PHYS(guest) ((guest) - 0x80000000u)

typedef struct
{
   uint8_t *mem1;
   uint8_t *mem2;
   wii_memory memory;
   wii_ios ios;
} stm_fixture;

static void
fixture_init(stm_fixture *f)
{
   f->mem1 = calloc(1, 0x100000);
   f->mem2 = calloc(1, 0x100000);
   WII_CHECK(f->mem1 != NULL && f->mem2 != NULL);
   WII_CHECK(wii_memory_init(&f->memory, f->mem1, 0x100000, f->mem2, 0x100000));
   WII_CHECK(wii_ios_init(&f->ios, &f->memory));
}

static void
fixture_free(stm_fixture *f)
{
   free(f->mem1);
   free(f->mem2);
}

/* Send one request at @p at; its result word starts as PENDING. */
static uint32_t
send(stm_fixture *f, uint32_t at, uint32_t command, uint32_t fd, uint32_t a0, uint32_t a1,
     uint32_t a2, uint32_t a3, uint32_t a4)
{
   const uint32_t words[8] = { command, PENDING, fd, a0, a1, a2, a3, a4 };
   uint32_t result = 0;
   for (unsigned i = 0; i < 8; i++) {
      WII_CHECK(wii_mem_write(&f->memory, at + i * 4u, 4, words[i]));
   }
   WII_CHECK(wii_mem_write(&f->memory, WII_IPC_BASE + 0u, 4, PHYS(at)));
   WII_CHECK(wii_mem_write(&f->memory, WII_IPC_BASE + 4u, 4, 1u));
   WII_CHECK(wii_mem_read(&f->memory, at + 4u, 4, &result));
   return result;
}

static uint32_t
open_path(stm_fixture *f, const char *path)
{
   WII_CHECK(wii_mem_write_bytes(&f->memory, PATH, path, strlen(path) + 1u));
   return send(f, REQUEST, CMD_OPEN, 0, PHYS(PATH), 0, 0, 0, 0);
}

static uint32_t
hook_result(stm_fixture *f)
{
   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&f->memory, HOOK_REQUEST + 4u, 4, &value));
   return value;
}

static uint32_t
hook_event(stm_fixture *f)
{
   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&f->memory, HOOK_OUT, 4, &value));
   return value;
}

/* __STM_SetEventHook: 0x20-byte input and output buffers. */
static uint32_t
set_hook(stm_fixture *f, uint32_t fd)
{
   WII_CHECK(wii_mem_write(&f->memory, HOOK_OUT, 4, 0xFFFFFFFFu));
   return send(f, HOOK_REQUEST, CMD_IOCTL, fd, STM_EVENTHOOK, PHYS(HOOK_IN), 0x20u,
               PHYS(HOOK_OUT), 0x20u);
}

WII_TEST(ios_stm_event_hook_waits_until_released)
{
   stm_fixture f;
   fixture_init(&f);

   const uint32_t immediate = open_path(&f, "/dev/stm/immediate");
   const uint32_t eventhook = open_path(&f, "/dev/stm/eventhook");
   WII_CHECK((int32_t) immediate > 0);
   WII_CHECK((int32_t) eventhook > 0);
   WII_CHECK(immediate != eventhook);

   WII_CHECK_U32(set_hook(&f, eventhook), PENDING);
   WII_CHECK_U32(f.ios.reply_count, 2u); /* the two opens */

   /* Other immediate calls complete at once. */
   WII_CHECK_U32(send(&f, REQUEST, CMD_IOCTL, immediate, STM_LEDMODE, PHYS(HOOK_IN), 0x20u,
                      PHYS(REQUEST + 0x40u), 0x20u),
                 0u);
   WII_CHECK_U32(hook_result(&f), PENDING);

   /* Releasing it completes the hook with event 0, then the release. */
   WII_CHECK_U32(send(&f, REQUEST, CMD_IOCTL, immediate, STM_RELEASE_EH, PHYS(HOOK_IN),
                      0x20u, PHYS(REQUEST + 0x40u), 0x20u),
                 0u);
   WII_CHECK_U32(hook_result(&f), 0u);
   WII_CHECK_U32(hook_event(&f), 0u);
   WII_CHECK_U32(f.ios.reply_count, 5u);
   WII_CHECK_U32(f.ios.replies[(f.ios.reply_head + 3u) % WII_IOS_REPLY_QUEUE],
                 PHYS(HOOK_REQUEST));
   WII_CHECK_U32(f.ios.replies[(f.ios.reply_head + 4u) % WII_IOS_REPLY_QUEUE], PHYS(REQUEST));

   /* With no hook waiting there is nothing to release. */
   WII_CHECK_U32(send(&f, REQUEST, CMD_IOCTL, immediate, STM_RELEASE_EH, PHYS(HOOK_IN),
                      0x20u, PHYS(REQUEST + 0x40u), 0x20u),
                 0xFFFFFFFAu); /* -6 */

   fixture_free(&f);
}

WII_TEST(ios_stm_buttons_complete_the_event_hook)
{
   stm_fixture f;
   fixture_init(&f);

   WII_CHECK(!wii_ios_stm_event(&f.ios, EVENT_RESET));
   const uint32_t eventhook = open_path(&f, "/dev/stm/eventhook");
   WII_CHECK_U32(set_hook(&f, eventhook), PENDING);

   WII_CHECK(wii_ios_stm_event(&f.ios, EVENT_RESET));
   WII_CHECK_U32(hook_result(&f), 0u);
   WII_CHECK_U32(hook_event(&f), EVENT_RESET);
   WII_CHECK(!wii_ios_stm_event(&f.ios, EVENT_POWER));

   /* A second hook may wait once the first has completed. */
   WII_CHECK_U32(set_hook(&f, eventhook), PENDING);
   WII_CHECK(wii_ios_stm_event(&f.ios, EVENT_POWER));
   WII_CHECK_U32(hook_event(&f), EVENT_POWER);

   /* Closing the device fails a hook that is still waiting. */
   WII_CHECK_U32(set_hook(&f, eventhook), PENDING);
   WII_CHECK_U32(send(&f, REQUEST, CMD_CLOSE, eventhook, 0, 0, 0, 0, 0), 0u);
   WII_CHECK_U32(hook_result(&f), 0xFFFFFFFCu); /* -4 */
   WII_CHECK(!wii_ios_stm_event(&f.ios, EVENT_RESET));

   fixture_free(&f);
}
