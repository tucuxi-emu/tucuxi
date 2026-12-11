#include "test.h"

#include <stdlib.h>
#include <string.h>

#include "wii/ios.h"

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
   WII_CHECK_U32(result, 0u);
   WII_CHECK_U32(fd, 1u);

   uint32_t ctrl = 0;
   WII_CHECK(wii_mem_read(&fixture.memory, WII_IPC_BASE + 4u, 4, &ctrl));
   WII_CHECK((ctrl & 0x06u) == 0x06u);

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
