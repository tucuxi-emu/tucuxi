/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <stdlib.h>
#include <string.h>

#include "wii/ios.h"
#include "wii/wpad.h"

/* IOS error -4 (invalid argument), as the guest sees it. */
#define IPC_RESULT_INVALID_FOR_TESTS 0xFFFFFFFCu

typedef struct ios_fixture
{
   uint8_t *mem1;
   uint8_t *mem2;
   wii_memory memory;
   wii_ios ios;
} ios_fixture;

static void
fixture_init(ios_fixture *fixture)
{
   fixture->mem1 = calloc(1, 0x100000);
   fixture->mem2 = calloc(1, 0x100000);
   WII_CHECK(fixture->mem1 != NULL);
   WII_CHECK(fixture->mem2 != NULL);
   WII_CHECK(wii_memory_init(&fixture->memory, fixture->mem1, 0x100000,
                             fixture->mem2, 0x100000));
   WII_CHECK(wii_ios_init(&fixture->ios, &fixture->memory));
}

static void
fixture_free(ios_fixture *fixture)
{
   free(fixture->mem1);
   free(fixture->mem2);
}

static uint32_t s_broadway_hits;

static bool
count_broadway(void *ctx, uint32_t address, unsigned size, bool write, uint32_t *value)
{
   (void)ctx;
   (void)address;
   (void)size;
   (void)value;
   s_broadway_hits++;
   return write;
}

WII_TEST(ios_broadway_hook_sees_gx_registers)
{
   ios_fixture fixture;
   uint32_t value = 0;

   fixture_init(&fixture);
   s_broadway_hits = 0;
   wii_ios_attach_broadway(&fixture.ios, count_broadway, NULL);

   /* A handled write reaches the hook and succeeds. */
   WII_CHECK(wii_mem_write(&fixture.memory, 0xCC008000u, 4, 0x61200000u));
   WII_CHECK(s_broadway_hits == 1);

   /* A refused access falls through to the dispatcher's own handling. */
   fixture.memory.permissive_mmio = false;
   WII_CHECK(!wii_mem_read(&fixture.memory, 0xCC008004u, 4, &value));
   WII_CHECK(s_broadway_hits == 2);

   /* Hollywood IPC addresses never reach the Broadway hook. */
   value = 0;
   WII_CHECK(wii_mem_write(&fixture.memory, WII_IPC_BASE, 4, 0x1234));
   WII_CHECK(s_broadway_hits == 2);
   fixture_free(&fixture);
}

static void
make_request(ios_fixture *fixture, uint32_t command, uint32_t path_physical)
{
   const uint32_t request = 0x90001000u;
   WII_CHECK(wii_mem_write(&fixture->memory, request + 0u, 4, command));
   WII_CHECK(wii_mem_write(&fixture->memory, request + 4u, 4, 0));
   WII_CHECK(wii_mem_write(&fixture->memory, request + 8u, 4, 0));
   WII_CHECK(wii_mem_write(&fixture->memory, request + 12u, 4, path_physical));
   WII_CHECK(wii_mem_write(&fixture->memory, request + 16u, 4, 0));

   WII_CHECK(wii_mem_write(&fixture->memory, WII_IPC_BASE + 0u, 4, 0x10001000u));
   WII_CHECK(wii_mem_write(&fixture->memory, WII_IPC_BASE + 4u, 4, 1u));
}

static void
make_ioctlv_request(ios_fixture *fixture, uint32_t ioctl)
{
   const uint32_t request = 0x90001000u;
   const uint32_t vector = 0x90003000u;
   WII_CHECK(wii_mem_write(&fixture->memory, request + 0u, 4, 7u));
   WII_CHECK(wii_mem_write(&fixture->memory, request + 4u, 4, 0));
   WII_CHECK(wii_mem_write(&fixture->memory, request + 8u, 4, 1u));
   WII_CHECK(wii_mem_write(&fixture->memory, request + 12u, 4, ioctl));
   WII_CHECK(wii_mem_write(&fixture->memory, request + 16u, 4, 0u));
   WII_CHECK(wii_mem_write(&fixture->memory, request + 20u, 4, 1u));
   WII_CHECK(wii_mem_write(&fixture->memory, request + 24u, 4, 0x10003000u));

   WII_CHECK(wii_mem_write(&fixture->memory, vector + 0u, 4, 0x10004000u));
   WII_CHECK(wii_mem_write(&fixture->memory, vector + 4u, 4, 8u));

   WII_CHECK(wii_mem_write(&fixture->memory, WII_IPC_BASE + 0u, 4, 0x10001000u));
   WII_CHECK(wii_mem_write(&fixture->memory, WII_IPC_BASE + 4u, 4, 1u));
}

/* Re-send the ioctlv request at 0x90001000. IOS rewrote its command and fd
 * words when it replied (IPC_CMD_REPLY and the original command), so a guest
 * reusing a request must restore them first, as these tests do. */
static void
resend_ioctlv_request(ios_fixture *fixture)
{
   WII_CHECK(wii_mem_write(&fixture->memory, 0x90001000u, 4, 7u));
   WII_CHECK(wii_mem_write(&fixture->memory, 0x90001008u, 4, 1u));
   WII_CHECK(wii_mem_write(&fixture->memory, WII_IPC_BASE + 4u, 4, 1u));
}

static void
make_ioctl_request(ios_fixture *fixture, uint32_t fd, uint32_t ioctl,
                   uint32_t output, uint32_t output_length)
{
   const uint32_t request = 0x90001000u;
   WII_CHECK(wii_mem_write(&fixture->memory, request + 0u, 4, 6u));
   WII_CHECK(wii_mem_write(&fixture->memory, request + 4u, 4, 0u));
   WII_CHECK(wii_mem_write(&fixture->memory, request + 8u, 4, fd));
   WII_CHECK(wii_mem_write(&fixture->memory, request + 12u, 4, ioctl));
   WII_CHECK(wii_mem_write(&fixture->memory, request + 16u, 4, 0u));
   WII_CHECK(wii_mem_write(&fixture->memory, request + 20u, 4, 0u));
   WII_CHECK(wii_mem_write(&fixture->memory, request + 24u, 4, output));
   WII_CHECK(wii_mem_write(&fixture->memory, request + 28u, 4, output_length));

   WII_CHECK(wii_mem_write(&fixture->memory, WII_IPC_BASE + 0u, 4, 0x10001000u));
   WII_CHECK(wii_mem_write(&fixture->memory, WII_IPC_BASE + 4u, 4, 1u));
}

WII_TEST(ios_open_es)
{
   ios_fixture fixture;
   fixture_init(&fixture);

   const char path[] = "/dev/es";
   WII_CHECK(wii_mem_write_bytes(&fixture.memory, 0x90002000u, path, sizeof(path)));
   make_request(&fixture, 1u, 0x10002000u);

   uint32_t result = 0xFFFFFFFFu;
   uint32_t fd = 0xFFFFFFFFu;
   WII_CHECK(wii_mem_read(&fixture.memory, 0x90001004u, 4, &result));
   WII_CHECK(wii_mem_read(&fixture.memory, 0x90001008u, 4, &fd));
   WII_CHECK_U32(result, 1u);
   WII_CHECK_U32(fd, 1u);

   uint32_t ctrl = 0;
   WII_CHECK(wii_mem_read(&fixture.memory, WII_IPC_BASE + 4u, 4, &ctrl));
   WII_CHECK((ctrl & 0x02u) == 0x02u);
   WII_CHECK((ctrl & 0x04u) == 0u);

   wii_ios_tick(&fixture.ios);
   WII_CHECK(wii_mem_read(&fixture.memory, WII_IPC_BASE + 4u, 4, &ctrl));
   WII_CHECK((ctrl & 0x06u) == 0x06u);

   uint32_t acr = 0x40000000u;
   WII_CHECK(wii_ios_mmio(&fixture.ios, 0xCD000030u, 4, true, &acr));
   wii_ios_tick(&fixture.ios);
   WII_CHECK(wii_mem_read(&fixture.memory, WII_IPC_BASE + 4u, 4, &ctrl));
   WII_CHECK((ctrl & 0x22u) == 0x22u);

   fixture_free(&fixture);
}

/* IOS runs on its own processor: a reply arrives some time after the
 * request, never at once. libogc's net_init() starts an asynchronous chain
 * of nine requests and only then sleeps on the queue its callback wakes;
 * with instant replies the callback ran before the sleep and the guest
 * never woke. */
WII_TEST(ios_reply_waits_for_the_ios_latency)
{
   ios_fixture fixture;
   fixture_init(&fixture);
   uint64_t tb = 1000u;
   wii_ios_attach_timebase(&fixture.ios, &tb);
   WII_CHECK(wii_ios_next_event(&fixture.ios) == UINT64_MAX);

   const char path[] = "/dev/es";
   WII_CHECK(wii_mem_write_bytes(&fixture.memory, 0x90002000u, path, sizeof(path)));
   make_request(&fixture, 1u, 0x10002000u);
   WII_CHECK(wii_ios_next_event(&fixture.ios) == 1000u + WII_IOS_REPLY_LATENCY);

   uint32_t ctrl = 0;
   tb = 1000u + WII_IOS_REPLY_LATENCY - 1u;
   wii_ios_tick(&fixture.ios);
   WII_CHECK(wii_mem_read(&fixture.memory, WII_IPC_BASE + 4u, 4, &ctrl));
   WII_CHECK_U32(ctrl & 0x04u, 0u);

   tb = 1000u + WII_IOS_REPLY_LATENCY;
   wii_ios_tick(&fixture.ios);
   WII_CHECK(wii_mem_read(&fixture.memory, WII_IPC_BASE + 4u, 4, &ctrl));
   WII_CHECK_U32(ctrl & 0x04u, 0x04u);
   WII_CHECK(wii_ios_next_event(&fixture.ios) == UINT64_MAX);

   fixture_free(&fixture);
}

/* The idle skip moves time to wii_ios_next_event(): the earlier of a queued
 * reply and the next display interrupt. */
WII_TEST(ios_next_event_includes_the_display)
{
   ios_fixture fixture;
   fixture_init(&fixture);
   uint64_t tb = 0u;
   wii_vi vi;
   wii_vi_init(&vi, NULL, &tb);
   wii_ios_attach_vi(&fixture.ios, &vi);
   wii_ios_attach_timebase(&fixture.ios, &tb);
   vi.next_event = 5000u;
   WII_CHECK(wii_ios_next_event(&fixture.ios) == 5000u);

   const char path[] = "/dev/es";
   WII_CHECK(wii_mem_write_bytes(&fixture.memory, 0x90002000u, path, sizeof(path)));
   make_request(&fixture, 1u, 0x10002000u);
   WII_CHECK(wii_ios_next_event(&fixture.ios) == WII_IOS_REPLY_LATENCY);
   vi.next_event = 10u;
   WII_CHECK(wii_ios_next_event(&fixture.ios) == 10u);

   fixture_free(&fixture);
}

/* Y1 and Y2 are status bits the guest clears by writing 1. The Nintendo
 * SDK's reply handler writes Y1 (0x34), then X2 (0x38). If IOS posts its
 * acknowledgement (Y2) in between, the X2 write must neither clear Y2 nor
 * drop the interrupt, or the SDK never sends its next request. */
WII_TEST(ios_x2_write_keeps_an_unread_acknowledgement)
{
   ios_fixture fixture;
   fixture_init(&fixture);
   wii_irq irq;
   wii_irq_init(&irq);
   irq.mask = WII_IRQ_PI_ACR;
   wii_ios_attach_irq(&fixture.ios, &irq);

   const char path[] = "/dev/es";
   WII_CHECK(wii_mem_write_bytes(&fixture.memory, 0x90002000u, path, sizeof(path)));
   make_request(&fixture, 1u, 0x10002000u);
   WII_CHECK(wii_mem_write(&fixture.memory, WII_IPC_BASE + 4u, 4, 0x30u)); /* IY1, IY2 */
   wii_ios_tick(&fixture.ios); /* the reply: Y1 */
   WII_CHECK(wii_irq_pending(&irq));

   uint32_t ctrl = 0;
   WII_CHECK(wii_mem_write(&fixture.memory, WII_IPC_BASE + 4u, 4, 0x34u));
   uint32_t acr = 0x40000000u;
   WII_CHECK(wii_ios_mmio(&fixture.ios, 0xCD000030u, 4, true, &acr));
   wii_ios_tick(&fixture.ios); /* the acknowledgement: Y2 */
   WII_CHECK(wii_mem_read(&fixture.memory, WII_IPC_BASE + 4u, 4, &ctrl));
   WII_CHECK((ctrl & 0x02u) != 0u);
   WII_CHECK(wii_irq_pending(&irq));

   WII_CHECK(wii_mem_write(&fixture.memory, WII_IPC_BASE + 4u, 4, 0x38u)); /* X2 */
   WII_CHECK(wii_mem_read(&fixture.memory, WII_IPC_BASE + 4u, 4, &ctrl));
   WII_CHECK((ctrl & 0x02u) != 0u);
   WII_CHECK(wii_irq_pending(&irq));

   WII_CHECK(wii_mem_write(&fixture.memory, WII_IPC_BASE + 4u, 4, 0x32u)); /* Y2 read */
   WII_CHECK(!wii_irq_pending(&irq));

   fixture_free(&fixture);
}

/* PPCCTRL Y1 (0x04, reply) and Y2 (0x02, acknowledge) clear only when written
 * with 1 (WiiBrew "Hardware/IPC"). The SDK clears Y2 with (ctrl & 0x30) | 2
 * and sends with (ctrl & 0x30) | 1; neither may drop a reply waiting in Y1. */
WII_TEST(ios_ppcctrl_writes_keep_a_waiting_reply)
{
   ios_fixture fixture;
   fixture_init(&fixture);
   wii_irq irq;
   wii_irq_init(&irq);
   irq.mask = WII_IRQ_PI_ACR;
   wii_ios_attach_irq(&fixture.ios, &irq);

   const char path[] = "/dev/es";
   WII_CHECK(wii_mem_write_bytes(&fixture.memory, 0x90002000u, path, sizeof(path)));
   make_request(&fixture, 1u, 0x10002000u);
   WII_CHECK(wii_mem_write(&fixture.memory, WII_IPC_BASE + 4u, 4, 0x30u)); /* IY1, IY2 */
   wii_ios_tick(&fixture.ios); /* the reply: Y1 */

   uint32_t ctrl = 0;
   WII_CHECK(wii_mem_write(&fixture.memory, WII_IPC_BASE + 4u, 4, 0x32u)); /* clear Y2 */
   WII_CHECK(wii_mem_read(&fixture.memory, WII_IPC_BASE + 4u, 4, &ctrl));
   WII_CHECK_U32(ctrl & 0x04u, 0x04u);
   WII_CHECK(wii_irq_pending(&irq));

   /* Sending the next request leaves the reply waiting too. */
   WII_CHECK(wii_mem_write(&fixture.memory, 0x90001000u, 4, 1u));
   WII_CHECK(wii_mem_write(&fixture.memory, WII_IPC_BASE + 0u, 4, 0x10001000u));
   WII_CHECK(wii_mem_write(&fixture.memory, WII_IPC_BASE + 4u, 4, 0x31u));
   WII_CHECK(wii_mem_read(&fixture.memory, WII_IPC_BASE + 4u, 4, &ctrl));
   WII_CHECK_U32(ctrl & 0x04u, 0x04u);
   WII_CHECK(wii_irq_pending(&irq));

   /* Writing Y1 clears it. */
   WII_CHECK(wii_mem_write(&fixture.memory, WII_IPC_BASE + 4u, 4, 0x34u));
   WII_CHECK(wii_mem_read(&fixture.memory, WII_IPC_BASE + 4u, 4, &ctrl));
   WII_CHECK_U32(ctrl & 0x04u, 0u);

   fixture_free(&fixture);
}

WII_TEST(ios_close_and_unknown_path)
{
   ios_fixture fixture;
   fixture_init(&fixture);

   const char close_request[] = "/dev/es";
   WII_CHECK(wii_mem_write_bytes(&fixture.memory, 0x90002000u, close_request,
                                 sizeof(close_request)));
   make_request(&fixture, 2u, 0u);

   uint32_t result = 0xFFFFFFFFu;
   WII_CHECK(wii_mem_read(&fixture.memory, 0x90001004u, 4, &result));
   WII_CHECK_U32(result, 0u);

   const char unknown[] = "/dev/nope";
   WII_CHECK(wii_mem_write_bytes(&fixture.memory, 0x90002000u, unknown,
                                 sizeof(unknown)));
   make_request(&fixture, 1u, 0x10002000u);
   WII_CHECK(wii_mem_read(&fixture.memory, 0x90001004u, 4, &result));
   WII_CHECK_U32(result, 0xFFFFFFFAu);

   fixture_free(&fixture);
}

WII_TEST(ios_es_get_title_id)
{
   ios_fixture fixture;
   fixture_init(&fixture);

   make_ioctlv_request(&fixture, 0x20u);

   uint32_t result = 0xFFFFFFFFu;
   uint32_t high = 0;
   uint32_t low = 0;
   WII_CHECK(wii_mem_read(&fixture.memory, 0x90001004u, 4, &result));
   WII_CHECK(wii_mem_read(&fixture.memory, 0x90004000u, 4, &high));
   WII_CHECK(wii_mem_read(&fixture.memory, 0x90004004u, 4, &low));
   WII_CHECK_U32(result, 0u);
   WII_CHECK_U32(high, 1u);
   WII_CHECK_U32(low, 2u);

   fixture_free(&fixture);
}

WII_TEST(ios_completion_raises_irq)
{
   ios_fixture fixture;
   fixture_init(&fixture);

   wii_irq irq;
   wii_irq_init(&irq);
   irq.mask = WII_IRQ_PI_ACR;
   wii_ios_attach_irq(&fixture.ios, &irq);

   const char path[] = "/dev/es";
   WII_CHECK(wii_mem_write_bytes(&fixture.memory, 0x90002000u, path, sizeof(path)));
   make_request(&fixture, 1u, 0x10002000u);
   WII_CHECK(!wii_irq_pending(&irq));

   wii_ios_tick(&fixture.ios);
   WII_CHECK(wii_irq_pending(&irq));

   uint32_t value = WII_IRQ_PI_ACR;
   WII_CHECK(wii_irq_mmio(&irq, WII_IRQ_FLAG, 4, true, &value));
   WII_CHECK(!wii_irq_pending(&irq));

   fixture_free(&fixture);
}

WII_TEST(ios_rejects_unaligned_register_access)
{
   ios_fixture fixture;
   fixture_init(&fixture);
   uint32_t value = 0;

   WII_CHECK(!wii_ios_mmio(&fixture.ios, WII_IPC_BASE + 1u, 4, false, &value));
   WII_CHECK(!wii_ios_mmio(&fixture.ios, WII_IPC_ALT_BASE + 2u, 4, true, &value));

   fixture_free(&fixture);
}

WII_TEST(ios_rejects_unterminated_device_path)
{
   ios_fixture fixture;
   fixture_init(&fixture);
   char path[64];
   memset(path, 'x', sizeof(path));
   WII_CHECK(wii_mem_write_bytes(&fixture.memory, 0x90002000u, path, sizeof(path)));

   make_request(&fixture, 1u, 0x10002000u);
   uint32_t result = 0;
   WII_CHECK(wii_mem_read(&fixture.memory, 0x90001004u, 4, &result));
   WII_CHECK_U32(result, 0xFFFFFFFCu);

   fixture_free(&fixture);
}

WII_TEST(ios_completion_retains_request_address)
{
   ios_fixture fixture;
   fixture_init(&fixture);
   const char path[] = "/dev/es";
   WII_CHECK(wii_mem_write_bytes(&fixture.memory, 0x90002000u, path, sizeof(path)));
   make_request(&fixture, 1u, 0x10002000u);

   WII_CHECK(wii_mem_write(&fixture.memory, WII_IPC_BASE, 4, 0x10005000u));
   wii_ios_tick(&fixture.ios);

   uint32_t reply = 0;
   WII_CHECK(wii_mem_read(&fixture.memory, WII_IPC_BASE + 8u, 4, &reply));
   WII_CHECK_U32(reply, 0x10001000u);

   fixture_free(&fixture);
}

WII_TEST(ios_ioctlv_rejects_vector_offset_overflow)
{
   ios_fixture fixture;
   fixture_init(&fixture);
   make_ioctlv_request(&fixture, 0x20u);
   WII_CHECK(wii_mem_write(&fixture.memory, 0x90001010u, 4, 0x20000000u));

   /* Restart the request after changing the input-vector count. */
   resend_ioctlv_request(&fixture);
   uint32_t result = 0;
   WII_CHECK(wii_mem_read(&fixture.memory, 0x90001004u, 4, &result));
   WII_CHECK_U32(result, 0xFFFFFC07u);

   fixture_free(&fixture);
}

WII_TEST(ios_ioctlv_output_is_written_atomically)
{
   ios_fixture fixture;
   fixture_init(&fixture);
   make_ioctlv_request(&fixture, 0x20u);
   WII_CHECK(wii_mem_write(&fixture.memory, 0x90003000u, 4, 0x100FFFFCu));
   WII_CHECK(wii_mem_write(&fixture.memory, 0x900FFFFCu, 4, 0xCAFEBABEu));

   resend_ioctlv_request(&fixture);
   uint32_t result = 0;
   uint32_t high = 0;
   WII_CHECK(wii_mem_read(&fixture.memory, 0x90001004u, 4, &result));
   WII_CHECK(wii_mem_read(&fixture.memory, 0x900FFFFCu, 4, &high));
   WII_CHECK_U32(result, 0xFFFFFC07u);
   WII_CHECK_U32(high, 0xCAFEBABEu);

   fixture_free(&fixture);
}

WII_TEST(ios_wpad_probe_reports_input)
{
   ios_fixture fixture;
   fixture_init(&fixture);

   wii_wpad wpad;
   wii_wpad_init(&wpad);
   WII_CHECK(wii_wpad_set_connected(&wpad, 0, true));
   WII_CHECK(wii_wpad_set_buttons(&wpad, 0,
                                  WII_WPAD_BUTTON_A | WII_WPAD_BUTTON_B));
   WII_CHECK(wii_wpad_set_accel(&wpad, 0, 11, -22, 33));
   WII_CHECK(wii_wpad_set_ir(&wpad, 0, true, 123, 456));
   wii_ios_attach_wpad(&fixture.ios, &wpad);

   const char path[] = "/dev/wpad";
   WII_CHECK(wii_mem_write_bytes(&fixture.memory, 0x90002000u, path, sizeof(path)));
   make_request(&fixture, 1u, 0x10002000u);

   uint32_t fd = 0;
   WII_CHECK(wii_mem_read(&fixture.memory, 0x90001008u, 4, &fd));
   WII_CHECK_U32(fd, 1u);

   make_ioctl_request(&fixture, fd,
                      WII_WPAD_IOCTL_READ | (0u << WII_WPAD_IOCTL_SLOT_SHIFT),
                      0x10004000u, 32u);

   uint32_t result = 0xFFFFFFFFu;
   uint32_t buttons = 0;
   uint32_t down = 0;
   uint32_t accelerator = 0;
   WII_CHECK(wii_mem_read(&fixture.memory, 0x90001004u, 4, &result));
   WII_CHECK(wii_mem_read(&fixture.memory, 0x90004000u, 4, &buttons));
   WII_CHECK(wii_mem_read(&fixture.memory, 0x90004018u, 4, &down));
   WII_CHECK(wii_mem_read(&fixture.memory, 0x90004004u, 2, &accelerator));
   WII_CHECK_U32(result, 0u);
   WII_CHECK_U32(buttons, WII_WPAD_BUTTON_A | WII_WPAD_BUTTON_B);
   WII_CHECK_U32(down, WII_WPAD_BUTTON_A | WII_WPAD_BUTTON_B);
   WII_CHECK_U32(accelerator, 11u);

   /* A second poll consumes the edge bits. */
   make_ioctl_request(&fixture, fd,
                      WII_WPAD_IOCTL_READ | (0u << WII_WPAD_IOCTL_SLOT_SHIFT),
                      0x10004000u, 32u);
   WII_CHECK(wii_mem_read(&fixture.memory, 0x90004018u, 4, &down));
   WII_CHECK_U32(down, 0u);

   fixture_free(&fixture);
}

WII_TEST(ios_wpad_rejects_invalid_slot_and_buffer)
{
   ios_fixture fixture;
   fixture_init(&fixture);

   wii_wpad wpad;
   wii_wpad_init(&wpad);
   wii_ios_attach_wpad(&fixture.ios, &wpad);

   const char path[] = "/dev/wpad";
   WII_CHECK(wii_mem_write_bytes(&fixture.memory, 0x90002000u, path, sizeof(path)));
   make_request(&fixture, 1u, 0x10002000u);
   uint32_t fd = 0;
   WII_CHECK(wii_mem_read(&fixture.memory, 0x90001008u, 4, &fd));

   make_ioctl_request(&fixture, fd,
                      WII_WPAD_IOCTL_READ | (4u << WII_WPAD_IOCTL_SLOT_SHIFT),
                      0x10004000u, 32u);
   uint32_t result = 0;
   WII_CHECK(wii_mem_read(&fixture.memory, 0x90001004u, 4, &result));
   WII_CHECK_U32(result, 0xFFFFFFFCu);

   make_ioctl_request(&fixture, fd, WII_WPAD_IOCTL_READ,
                      0x10004000u, 31u);
   WII_CHECK(wii_mem_read(&fixture.memory, 0x90001004u, 4, &result));
   WII_CHECK_U32(result, 0xFFFFFFFCu);

   fixture_free(&fixture);
}

/* ---- Bluetooth dongle (/dev/usb/oh1/57e/305) ------------------------------ */

#define BT_REQ_OPEN  0x90001000u
#define BT_REQ_READ  0x90001100u
#define BT_REQ_CTRL  0x90001200u
#define BT_REQ_CLOSE 0x90001300u
#define BT_EVENT_BUF 0x90004100u

static uint32_t
physical(uint32_t guest)
{
   return guest - 0x80000000u;
}

static void
send_request(ios_fixture *fixture, uint32_t request)
{
   WII_CHECK(wii_mem_write(&fixture->memory, WII_IPC_BASE + 0u, 4, physical(request)));
   WII_CHECK(wii_mem_write(&fixture->memory, WII_IPC_BASE + 4u, 4, 1u));
}

static void
put_vector(ios_fixture *fixture, uint32_t table, unsigned index, uint32_t data, uint32_t length)
{
   WII_CHECK(wii_mem_write(&fixture->memory, table + index * 8u, 4, physical(data)));
   WII_CHECK(wii_mem_write(&fixture->memory, table + index * 8u + 4u, 4, length));
}

static void
put_ioctlv(ios_fixture *fixture, uint32_t request, uint32_t fd, uint32_t ioctl,
           uint32_t count_in, uint32_t count_io, uint32_t table)
{
   WII_CHECK(wii_mem_write(&fixture->memory, request + 0u, 4, 7u));
   WII_CHECK(wii_mem_write(&fixture->memory, request + 4u, 4, 0x12345678u));
   WII_CHECK(wii_mem_write(&fixture->memory, request + 8u, 4, fd));
   WII_CHECK(wii_mem_write(&fixture->memory, request + 12u, 4, ioctl));
   WII_CHECK(wii_mem_write(&fixture->memory, request + 16u, 4, count_in));
   WII_CHECK(wii_mem_write(&fixture->memory, request + 20u, 4, count_io));
   WII_CHECK(wii_mem_write(&fixture->memory, request + 24u, 4, physical(table)));
}

static uint32_t
read_word(ios_fixture *fixture, uint32_t address)
{
   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&fixture->memory, address, 4, &value));
   return value;
}

/* Open the dongle; returns its descriptor. */
static uint32_t
open_bt(ios_fixture *fixture)
{
   WII_CHECK(wii_mem_write_bytes(&fixture->memory, 0x90002000u, WII_IOS_BT_PATH,
                                 sizeof(WII_IOS_BT_PATH)));
   WII_CHECK(wii_mem_write(&fixture->memory, BT_REQ_OPEN + 0u, 4, 1u));
   WII_CHECK(wii_mem_write(&fixture->memory, BT_REQ_OPEN + 12u, 4, 0x10002000u));
   WII_CHECK(wii_mem_write(&fixture->memory, BT_REQ_OPEN + 16u, 4, 0u));
   send_request(fixture, BT_REQ_OPEN);
   return read_word(fixture, BT_REQ_OPEN + 4u);
}

/* libbte's interrupt read: endpoint 0x81, big-endian length, buffer. */
static void
send_event_read(ios_fixture *fixture, uint32_t fd)
{
   const uint32_t table = 0x90003000u;
   WII_CHECK(wii_mem_write(&fixture->memory, 0x90004000u, 1, 0x81u));
   WII_CHECK(wii_mem_write(&fixture->memory, 0x90004020u, 2, 0x40u));
   put_vector(fixture, table, 0, 0x90004000u, 1);
   put_vector(fixture, table, 1, 0x90004020u, 2);
   put_vector(fixture, table, 2, BT_EVENT_BUF, 0x40);
   put_ioctlv(fixture, BT_REQ_READ, fd, 2u, 2u, 1u, table);
   send_request(fixture, BT_REQ_READ);
}

/* libbte's HCI command: control message 0x20 with LE16 value/index/length. */
static void
send_hci_reset(ios_fixture *fixture, uint32_t fd)
{
   const uint32_t table = 0x90003100u;
   const uint8_t command[3] = {0x03, 0x0C, 0x00};
   WII_CHECK(wii_mem_write(&fixture->memory, 0x90004200u, 1, 0x20u));
   WII_CHECK(wii_mem_write(&fixture->memory, 0x90004220u, 1, 0x00u));
   WII_CHECK(wii_mem_write(&fixture->memory, 0x90004240u, 2, 0x0000u));
   WII_CHECK(wii_mem_write(&fixture->memory, 0x90004260u, 2, 0x0000u));
   WII_CHECK(wii_mem_write(&fixture->memory, 0x90004280u, 2, 0x0300u)); /* 3, LE */
   WII_CHECK(wii_mem_write(&fixture->memory, 0x900042A0u, 1, 0x00u));
   WII_CHECK(wii_mem_write_bytes(&fixture->memory, 0x900042C0u, command, sizeof(command)));
   put_vector(fixture, table, 0, 0x90004200u, 1);
   put_vector(fixture, table, 1, 0x90004220u, 1);
   put_vector(fixture, table, 2, 0x90004240u, 2);
   put_vector(fixture, table, 3, 0x90004260u, 2);
   put_vector(fixture, table, 4, 0x90004280u, 2);
   put_vector(fixture, table, 5, 0x900042A0u, 1);
   put_vector(fixture, table, 6, 0x900042C0u, 3);
   put_ioctlv(fixture, BT_REQ_CTRL, fd, 0u, 6u, 1u, table);
   send_request(fixture, BT_REQ_CTRL);
}

WII_TEST(ios_bt_command_completes_waiting_event_read)
{
   ios_fixture fixture;
   wii_bt bt;
   fixture_init(&fixture);
   wii_bt_init(&bt);
   wii_ios_attach_bt(&fixture.ios, &bt);

   const uint32_t fd = open_bt(&fixture);
   WII_CHECK(fd < 0x80000000u);
   WII_CHECK_U32((uint32_t) fixture.ios.bt_fd, fd);

   /* No event yet: the read waits, untouched, but is acknowledged at once. */
   send_event_read(&fixture, fd);
   WII_CHECK_U32(read_word(&fixture, BT_REQ_READ + 4u), 0x12345678u);
   WII_CHECK_U32(fixture.ios.bt_event_reads.count, 1u);
   WII_CHECK_U32(fixture.ios.ack_pending, 1u);

   send_hci_reset(&fixture, fd);
   WII_CHECK_U32(bt.command_count, 1u);
   WII_CHECK_U32(bt.last_opcode, WII_BT_OP_RESET);

   /* The control message completes with its length, the read with the
    * Command Complete event. Both replies look like hardware IOS replies:
    * +0 is IPC_CMD_REPLY (8) and +8 the original command (IOCTLV, 7). */
   WII_CHECK_U32(read_word(&fixture, BT_REQ_CTRL + 4u), 3u);
   WII_CHECK_U32(read_word(&fixture, BT_REQ_CTRL + 0u), 8u);
   WII_CHECK_U32(read_word(&fixture, BT_REQ_CTRL + 8u), 7u);
   WII_CHECK_U32(read_word(&fixture, BT_REQ_READ + 4u), 6u);
   WII_CHECK_U32(read_word(&fixture, BT_REQ_READ + 0u), 8u);
   WII_CHECK_U32(read_word(&fixture, BT_REQ_READ + 8u), 7u);
   uint8_t event[6] = {0};
   const uint8_t reset_complete[6] = {0x0E, 0x04, 0x01, 0x03, 0x0C, 0x00};
   WII_CHECK(wii_mem_read_bytes(&fixture.memory, BT_EVENT_BUF, event, sizeof(event)));
   WII_CHECK(memcmp(event, reset_complete, sizeof(event)) == 0);
   WII_CHECK_U32(fixture.ios.bt_event_reads.count, 0u);

   fixture_free(&fixture);
}

WII_TEST(ios_replies_are_published_one_at_a_time)
{
   ios_fixture fixture;
   wii_bt bt;
   fixture_init(&fixture);
   wii_bt_init(&bt);
   wii_ios_attach_bt(&fixture.ios, &bt);

   const uint32_t fd = open_bt(&fixture);
   send_event_read(&fixture, fd);
   send_hci_reset(&fixture, fd);
   /* Completed in this order: open, control message, event read. */
   WII_CHECK_U32(fixture.ios.reply_count, 3u);

   /* The deferred read's acknowledgement goes first. */
   wii_ios_tick(&fixture.ios);
   WII_CHECK_U32(fixture.ios.ack_pending, 0u);
   WII_CHECK_U32(fixture.ios.armmsg, 0u);

   wii_ios_tick(&fixture.ios);
   WII_CHECK_U32(fixture.ios.armmsg, physical(BT_REQ_OPEN));

   /* Not again until the guest acknowledges the reply (Y1). */
   wii_ios_tick(&fixture.ios);
   WII_CHECK_U32(fixture.ios.armmsg, physical(BT_REQ_OPEN));
   WII_CHECK_U32(fixture.ios.reply_count, 2u);

   uint32_t ack = 0x04u;
   WII_CHECK(wii_ios_mmio(&fixture.ios, WII_IPC_BASE + 4u, 4, true, &ack));
   wii_ios_tick(&fixture.ios);
   WII_CHECK_U32(fixture.ios.armmsg, physical(BT_REQ_CTRL));

   WII_CHECK(wii_ios_mmio(&fixture.ios, WII_IPC_BASE + 4u, 4, true, &ack));
   wii_ios_tick(&fixture.ios);
   WII_CHECK_U32(fixture.ios.armmsg, physical(BT_REQ_READ));
   WII_CHECK_U32(fixture.ios.reply_count, 0u);

   fixture_free(&fixture);
}

WII_TEST(ios_bt_close_fails_waiting_reads)
{
   ios_fixture fixture;
   wii_bt bt;
   fixture_init(&fixture);
   wii_bt_init(&bt);
   wii_ios_attach_bt(&fixture.ios, &bt);

   const uint32_t fd = open_bt(&fixture);
   send_event_read(&fixture, fd);

   /* Only one host stack may own the dongle. */
   WII_CHECK_U32(open_bt(&fixture), IPC_RESULT_INVALID_FOR_TESTS);

   WII_CHECK(wii_mem_write(&fixture.memory, BT_REQ_CLOSE + 0u, 4, 2u));
   WII_CHECK(wii_mem_write(&fixture.memory, BT_REQ_CLOSE + 8u, 4, fd));
   send_request(&fixture, BT_REQ_CLOSE);

   WII_CHECK_U32(read_word(&fixture, BT_REQ_CLOSE + 4u), 0u);
   WII_CHECK_U32(read_word(&fixture, BT_REQ_READ + 4u), IPC_RESULT_INVALID_FOR_TESTS);
   WII_CHECK_U32(fixture.ios.bt_event_reads.count, 0u);
   WII_CHECK(fixture.ios.bt_fd < 0);

   fixture_free(&fixture);
}

/* ---- /dev/sdio/slot0 ---------------------------------------------------- */

/* SENDCMD as libogc's wiisd.c sends it with a buffer: an ioctlv with the
 * request and buffer in and the response out. Request at 0x90005000,
 * vectors at 0x90005100, response at 0x90005200, data at 0x90006000. */
static uint32_t
sdio_sendcmd(ios_fixture *fixture, uint32_t fd, uint32_t cmd, uint32_t arg, uint32_t blocks,
             uint32_t data_physical)
{
   const uint32_t words[9] = { cmd, 3u, 1u, arg, blocks, 512u, data_physical, 1u, 0u };
   for (unsigned i = 0; i < 9; i++) {
      WII_CHECK(wii_mem_write(&fixture->memory, 0x90005000u + 4u * i, 4, words[i]));
   }
   const uint32_t vectors[6] = { 0x10005000u, 36u, data_physical, blocks * 512u,
                                 0x10005200u, 16u };
   for (unsigned i = 0; i < 6; i++) {
      WII_CHECK(wii_mem_write(&fixture->memory, 0x90005100u + 4u * i, 4, vectors[i]));
   }
   const uint32_t request = 0x90001000u;
   WII_CHECK(wii_mem_write(&fixture->memory, request + 0u, 4, 7u));
   WII_CHECK(wii_mem_write(&fixture->memory, request + 8u, 4, fd));
   WII_CHECK(wii_mem_write(&fixture->memory, request + 12u, 4, 7u)); /* SENDCMD */
   WII_CHECK(wii_mem_write(&fixture->memory, request + 16u, 4, 2u));
   WII_CHECK(wii_mem_write(&fixture->memory, request + 20u, 4, 1u));
   WII_CHECK(wii_mem_write(&fixture->memory, request + 24u, 4, 0x10005100u));
   WII_CHECK(wii_mem_write(&fixture->memory, WII_IPC_BASE + 0u, 4, 0x10001000u));
   WII_CHECK(wii_mem_write(&fixture->memory, WII_IPC_BASE + 4u, 4, 1u));
   uint32_t result = 0;
   WII_CHECK(wii_mem_read(&fixture->memory, request + 4u, 4, &result));
   return result;
}

WII_TEST(ios_sdio_slot_reads_and_writes_sectors)
{
   ios_fixture fixture;
   fixture_init(&fixture);
   wii_sd *sd = wii_sd_open(NULL);
   WII_CHECK(sd != NULL);
   wii_ios_attach_sd(&fixture.ios, sd);

   const char path[] = "/dev/sdio/slot0";
   WII_CHECK(wii_mem_write_bytes(&fixture.memory, 0x90002000u, path, sizeof(path)));
   make_request(&fixture, 1u, 0x10002000u);
   uint32_t fd = 0;
   WII_CHECK(wii_mem_read(&fixture.memory, 0x90001004u, 4, &fd));
   WII_CHECK((int32_t) fd >= 0);

   /* GETSTATUS: inserted, and for the guest to set up. */
   uint32_t value = 0;
   make_ioctl_request(&fixture, fd, 0x0Bu, 0x10003000u, 4u);
   WII_CHECK(wii_mem_read(&fixture.memory, 0x90003000u, 4, &value));
   WII_CHECK_U32(value, 0x00000001u);
   /* RESETCARD returns the RCA in the top half. */
   make_ioctl_request(&fixture, fd, 0x04u, 0x10003000u, 4u);
   WII_CHECK(wii_mem_read(&fixture.memory, 0x90003000u, 4, &value));
   WII_CHECK_U32(value >> 16, 1u);

   /* CMD18 of sector 0: the MBR. */
   WII_CHECK_U32(sdio_sendcmd(&fixture, fd, 18u, 0u, 1u, 0x10006000u), 0u);
   uint8_t sector[512];
   WII_CHECK(wii_mem_read_bytes(&fixture.memory, 0x90006000u, sector, sizeof(sector)));
   WII_CHECK_U32(sector[510], 0x55u);
   WII_CHECK_U32(sector[511], 0xAAu);

   /* CMD25 of two sectors lands on the card. */
   for (unsigned i = 0; i < 1024u; i++) {
      WII_CHECK(wii_mem_write(&fixture.memory, 0x90006000u + i, 1, i & 0xFFu));
   }
   WII_CHECK_U32(sdio_sendcmd(&fixture, fd, 25u, 100000u, 2u, 0x10006000u), 0u);
   uint8_t back[1024];
   WII_CHECK(wii_sd_read(sd, 100000u, 2u, back));
   WII_CHECK_U32(back[0], 0u);
   WII_CHECK_U32(back[1023], 0xFFu);
   WII_CHECK(wii_sd_dirty(sd));

   /* Past the end of the card fails. */
   WII_CHECK(sdio_sendcmd(&fixture, fd, 18u, wii_sd_sectors(sd), 1u, 0x10006000u) != 0u);

   /* libogc sends an aligned buffer of any size as one CMD25 or CMD18
    * (wiisd.c); a 600-sector (300 KiB) transfer must not be refused. */
   for (unsigned i = 0; i < 600u * 512u; i += 4u) {
      WII_CHECK(wii_mem_write(&fixture.memory, 0x90010000u + i, 4, i * 2654435761u));
   }
   WII_CHECK_U32(sdio_sendcmd(&fixture, fd, 25u, 200000u, 600u, 0x10010000u), 0u);
   uint8_t last[512];
   WII_CHECK(wii_sd_read(sd, 200000u + 599u, 1u, last));
   uint32_t expected = 0;
   WII_CHECK(wii_mem_read(&fixture.memory, 0x90010000u + 599u * 512u, 4, &expected));
   WII_CHECK_U32(wii_load_be32(last), expected);
   for (unsigned i = 0; i < 600u * 512u; i += 4u) {
      WII_CHECK(wii_mem_write(&fixture.memory, 0x90010000u + i, 4, 0));
   }
   WII_CHECK_U32(sdio_sendcmd(&fixture, fd, 18u, 200000u, 600u, 0x10010000u), 0u);
   uint32_t word = 0;
   WII_CHECK(wii_mem_read(&fixture.memory, 0x90010000u + 599u * 512u, 4, &word));
   WII_CHECK_U32(word, expected);

   wii_sd_close(sd);
   fixture_free(&fixture);
}

/* SENDCMD as a plain ioctl, without data; response at 0x90005200. */
static uint32_t
sdio_plain_cmd(ios_fixture *fixture, uint32_t fd, uint32_t cmd, uint32_t type, uint32_t arg)
{
   const uint32_t words[9] = { cmd, 0u, type, arg, 0u, 0u, 0u, 0u, 0u };
   for (unsigned i = 0; i < 9; i++) {
      WII_CHECK(wii_mem_write(&fixture->memory, 0x90005000u + 4u * i, 4, words[i]));
   }
   const uint32_t request[8] = { 6u, 0u, fd, 7u, 0x10005000u, 36u, 0x10005200u, 16u };
   for (unsigned i = 0; i < 8; i++) {
      WII_CHECK(wii_mem_write(&fixture->memory, 0x90001000u + 4u * i, 4, request[i]));
   }
   WII_CHECK(wii_mem_write(&fixture->memory, WII_IPC_BASE + 0u, 4, 0x10001000u));
   WII_CHECK(wii_mem_write(&fixture->memory, WII_IPC_BASE + 4u, 4, 1u));
   uint32_t result = 0;
   WII_CHECK(wii_mem_read(&fixture->memory, 0x90001004u, 4, &result));
   return result;
}

/* The start-up of libogc 1.7.0 (WiiXL): a card that is already set up is taken
 * for one addressed in bytes, whatever the SDHC bit says. Otherwise it sets
 * the card up itself and believes the capacity bit of ACMD41's answer. */
WII_TEST(ios_sdio_old_libogc_finds_an_sdhc_card)
{
   ios_fixture fixture;
   fixture_init(&fixture);
   wii_sd *sd = wii_sd_open(NULL);
   WII_CHECK(sd != NULL);
   const char path[] = "/dev/sdio/slot0";
   WII_CHECK(wii_mem_write_bytes(&fixture.memory, 0x90002000u, path, sizeof(path)));
   wii_ios_attach_sd(&fixture.ios, sd);
   make_request(&fixture, 1u, 0x10002000u);
   uint32_t fd = 0;
   WII_CHECK(wii_mem_read(&fixture.memory, 0x90001004u, 4, &fd));

   uint32_t status = 0;
   make_ioctl_request(&fixture, fd, 0x0Bu, 0x10003000u, 4u);
   WII_CHECK(wii_mem_read(&fixture.memory, 0x90003000u, 4, &status));
   WII_CHECK(status & 0x00000001u);
   bool sdhc = false;
   if (!(status & 0x00010000u)) {
      uint32_t answer = 0;
      WII_CHECK_U32(sdio_plain_cmd(&fixture, fd, 0u, 0u, 0u), 0u);
      WII_CHECK_U32(sdio_plain_cmd(&fixture, fd, 8u, 7u, 0x1AAu), 0u);
      WII_CHECK(wii_mem_read(&fixture.memory, 0x90005200u, 4, &answer));
      WII_CHECK_U32(answer & 0xFFu, 0xAAu);
      WII_CHECK_U32(sdio_plain_cmd(&fixture, fd, 55u, 1u, 0u), 0u);
      WII_CHECK_U32(sdio_plain_cmd(&fixture, fd, 41u, 4u, 0x40300000u), 0u);
      WII_CHECK(wii_mem_read(&fixture.memory, 0x90005200u, 4, &answer));
      WII_CHECK(answer & 0x80000000u); /* powered up */
      sdhc = (answer & 0x40000000u) != 0u;
      WII_CHECK_U32(sdio_plain_cmd(&fixture, fd, 2u, 3u, 1u << 16), 0u);
      WII_CHECK_U32(sdio_plain_cmd(&fixture, fd, 3u, 6u, 0u), 0u);
      WII_CHECK(wii_mem_read(&fixture.memory, 0x90005200u, 4, &answer));
      WII_CHECK_U32(answer >> 16, 1u);
   }
   WII_CHECK(sdhc);

   /* The partition's first sector, asked for as this library would. */
   uint8_t sector[512];
   WII_CHECK(wii_sd_read(sd, 0u, 1u, sector));
   const uint32_t lba = (uint32_t) sector[454] | (uint32_t) sector[455] << 8 |
                        (uint32_t) sector[456] << 16 | (uint32_t) sector[457] << 24;
   WII_CHECK_U32(sdio_sendcmd(&fixture, fd, 18u, sdhc ? lba : lba * 512u, 1u, 0x10006000u), 0u);
   uint8_t expected[512];
   WII_CHECK(wii_sd_read(sd, lba, 1u, expected));
   WII_CHECK(wii_mem_read_bytes(&fixture.memory, 0x90006000u, sector, sizeof(sector)));
   WII_CHECK(memcmp(sector, expected, sizeof(sector)) == 0);

   wii_sd_close(sd);
   fixture_free(&fixture);
}

/* libogc's TRAN_SPEED and CCC macros index the CSD as IOS returns it. */
WII_TEST(ios_sdio_csd_matches_libogc_indexing)
{
   ios_fixture fixture;
   fixture_init(&fixture);
   wii_sd *sd = wii_sd_open(NULL);
   WII_CHECK(sd != NULL);
   wii_ios_attach_sd(&fixture.ios, sd);
   const char path[] = "/dev/sdio/slot0";
   WII_CHECK(wii_mem_write_bytes(&fixture.memory, 0x90002000u, path, sizeof(path)));
   make_request(&fixture, 1u, 0x10002000u);
   uint32_t fd = 0;
   WII_CHECK(wii_mem_read(&fixture.memory, 0x90001004u, 4, &fd));

   const uint32_t words[9] = { 9u, 3u, 3u, 1u << 16, 0u, 0u, 0u, 0u, 0u };
   for (unsigned i = 0; i < 9; i++) {
      WII_CHECK(wii_mem_write(&fixture.memory, 0x90005000u + 4u * i, 4, words[i]));
   }
   const uint32_t request = 0x90001000u;
   WII_CHECK(wii_mem_write(&fixture.memory, request + 0u, 4, 6u));
   WII_CHECK(wii_mem_write(&fixture.memory, request + 8u, 4, fd));
   WII_CHECK(wii_mem_write(&fixture.memory, request + 12u, 4, 7u));
   WII_CHECK(wii_mem_write(&fixture.memory, request + 16u, 4, 0x10005000u));
   WII_CHECK(wii_mem_write(&fixture.memory, request + 20u, 4, 36u));
   WII_CHECK(wii_mem_write(&fixture.memory, request + 24u, 4, 0x10005200u));
   WII_CHECK(wii_mem_write(&fixture.memory, request + 28u, 4, 16u));
   WII_CHECK(wii_mem_write(&fixture.memory, WII_IPC_BASE + 0u, 4, 0x10001000u));
   WII_CHECK(wii_mem_write(&fixture.memory, WII_IPC_BASE + 4u, 4, 1u));

   uint8_t csd[16];
   WII_CHECK(wii_mem_read_bytes(&fixture.memory, 0x90005200u, csd, sizeof(csd)));
   WII_CHECK_U32(csd[8], 0x32u);                                   /* TRAN_SPEED */
   WII_CHECK_U32((uint32_t) (csd[9] << 4) | (csd[10] >> 4), 0x1B5u); /* CCC */
   wii_sd_close(sd);
   fixture_free(&fixture);
}
