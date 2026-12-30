/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Requests: wut's filesystem_fsa.h (raw open, read, close). How a client is
 * allowed to make them is described by libmocha's source,
 * https://github.com/wiiu-env/libmocha. No code is copied.
 */
#include "vm/raw_device.h"

#include <malloc.h>
#include <stdlib.h>
#include <string.h>

#include <coreinit/ios.h>

#define MOCHA_UNLOCK_CLIENT 0x28u

/* What IOSU reads and writes, in cache lines of its own. */
typedef struct raw_request
{
   FSARequest request __attribute__((aligned(0x40)));
   FSAResponse response __attribute__((aligned(0x40)));
   IOSVec vectors[3] __attribute__((aligned(0x40)));
   FSADeviceInfo info __attribute__((aligned(0x40)));
} raw_request;

static bool
unlock(FSAClientHandle client, int32_t *error)
{
   static uint8_t buffer[0x40] __attribute__((aligned(0x40)));
   *error = IOS_Ioctl(client, MOCHA_UNLOCK_CLIENT, buffer, sizeof(buffer), buffer,
                      sizeof(buffer));
   return *error == IOS_ERROR_OK;
}

static bool
open_device(vm_raw_device *device, const char *path)
{
   raw_request *r = device->request;
   device->sector_size = 512u;
   if (FSAGetDeviceInfo(device->client, path, &r->info) >= 0) {
      device->sector_size = r->info.deviceSectorSize;
      device->sectors = r->info.deviceSizeInSectors;
   }
   strncpy(r->request.rawOpen.path, path, sizeof(r->request.rawOpen.path) - 1u);
   device->error = IOS_Ioctl(device->client, FSA_COMMAND_RAW_OPEN, &r->request,
                             sizeof(r->request), &r->response, sizeof(r->response));
   device->handle = r->response.rawOpen.handle;
   return device->error >= 0;
}

bool
vm_raw_device_open(vm_raw_device *device, const char *path)
{
   memset(device, 0, sizeof(*device));
   device->client = FSAAddClient(NULL);
   if (device->client < 0) {
      device->error = device->client;
      return false;
   }
   device->request = memalign(0x40, sizeof(raw_request));
   if (!device->request) {
      device->error = FS_ERROR_OUT_OF_RESOURCES;
   } else {
      memset(device->request, 0, sizeof(raw_request));
      if (unlock(device->client, &device->error) && open_device(device, path)) {
         return true;
      }
   }
   free(device->request);
   device->request = NULL;
   FSADelClient(device->client);
   return false;
}

void
vm_raw_device_close(vm_raw_device *device)
{
   raw_request *r = device->request;
   if (!r) {
      return;
   }
   memset(&r->request, 0, sizeof(r->request));
   r->request.rawClose.handle = device->handle;
   IOS_Ioctl(device->client, FSA_COMMAND_RAW_CLOSE, &r->request, sizeof(r->request),
             &r->response, sizeof(r->response));
   FSADelClient(device->client);
   free(r);
   device->request = NULL;
}

bool
vm_raw_device_read(vm_raw_device *device, uint64_t sector, uint32_t count, void *data)
{
   raw_request *r = device->request;
   memset(&r->request, 0, sizeof(r->request));
   r->request.rawRead.blocks_offset = sector;
   r->request.rawRead.count = count;
   r->request.rawRead.size = device->sector_size;
   r->request.rawRead.device_handle = (uint32_t) device->handle;
   memset(r->vectors, 0, sizeof(r->vectors));
   r->vectors[0].vaddr = &r->request;
   r->vectors[0].len = sizeof(r->request);
   r->vectors[1].vaddr = data;
   r->vectors[1].len = count * device->sector_size;
   r->vectors[2].vaddr = &r->response;
   r->vectors[2].len = sizeof(r->response);
   const IOSError error = IOS_Ioctlv(device->client, FSA_COMMAND_RAW_READ, 1, 2, r->vectors);
   if (error < 0) {
      device->error = error;
   }
   return error >= 0;
}
