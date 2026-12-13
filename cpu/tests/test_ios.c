#include "test.h"

#include <stdlib.h>
#include <string.h>

#include "wii/ios.h"
#include "wii/wpad.h"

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
   WII_CHECK(wii_mem_write(&fixture.memory, WII_IPC_BASE + 4u, 4, 1u));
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

   WII_CHECK(wii_mem_write(&fixture.memory, WII_IPC_BASE + 4u, 4, 1u));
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
