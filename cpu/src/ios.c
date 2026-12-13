#include "wii/ios.h"

#include <stdio.h>
#include <string.h>

#define IPC_REG_PPCMSG  0u
#define IPC_REG_PPCCTRL 1u
#define IPC_REG_ARMMSG  2u
#define IPC_REG_ARMCTRL 3u

#define IPC_CMD_OPEN  1u
#define IPC_CMD_CLOSE 2u
#define IPC_CMD_IOCTL 6u
#define IPC_CMD_IOCTLV 7u

#define IPC_RESULT_INVALID 0xFFFFFFFCu /* -4 */
#define IPC_RESULT_NOENT   0xFFFFFFFAu /* -6 */
#define IPC_RESULT_ES_INVALID 0xFFFFFC07u /* -1017 */

#define WPAD_WIRE_SIZE 32u

static bool
is_ipc_address(uint32_t address, unsigned *register_index)
{
   if ((address & 3u) != 0) {
      return false;
   }
   if (address >= WII_IPC_BASE && address < WII_IPC_BASE + 0x10u) {
      *register_index = (address - WII_IPC_BASE) / 4u;
      return true;
   }
   if (address >= WII_IPC_ALT_BASE && address < WII_IPC_ALT_BASE + 0x10u) {
      *register_index = (address - WII_IPC_ALT_BASE) / 4u;
      return true;
   }
   return false;
}

/* Wii software stores physical addresses in IPC messages. */
static uint32_t
physical_to_guest(uint32_t address)
{
   if (address >= WII_MEM1_BASE || address >= WII_MEM2_BASE) {
      return address;
   }
   if (address < WII_MEM1_SIZE) {
      return WII_MEM1_BASE + address;
   }
   if (address >= 0x10000000u && address < 0x10000000u + WII_MEM2_SIZE) {
      return WII_MEM2_BASE + (address - 0x10000000u);
   }
   return 0;
}

static bool
read_string(wii_memory *memory, uint32_t address, char *out, size_t capacity)
{
   if (!address || capacity == 0) {
      return false;
   }

   for (size_t i = 0; i + 1 < capacity; i++) {
      uint32_t byte = 0;
      if (!wii_mem_read(memory, address + (uint32_t) i, 1, &byte)) {
         return false;
      }
      out[i] = (char) byte;
      if (byte == 0) {
         return i > 0;
      }
   }
   out[capacity - 1] = '\0';
   return false;
}

static void
write_request_result(wii_ios *ios, uint32_t request, uint32_t result, uint32_t fd)
{
   wii_mem_write(ios->memory, request + 4u, 4, result);
   wii_mem_write(ios->memory, request + 8u, 4, fd);
}

static bool
write_wire_u8(wii_memory *memory, uint32_t address, uint8_t value)
{
   return wii_mem_write(memory, address, 1, value);
}

static bool
write_wire_u16(wii_memory *memory, uint32_t address, uint16_t value)
{
   return wii_mem_write(memory, address, 2, value);
}

static bool
write_wire_u32(wii_memory *memory, uint32_t address, uint32_t value)
{
   return wii_mem_write(memory, address, 4, value);
}

/* Internal vIOS probe wire format. Keep this in sync with the IOS test and
 * the guest fixture; it is deliberately separate from the retail WPAD ABI. */
static bool
write_wpad_wire(wii_ios *ios, uint32_t output, const wii_wpad_report *report)
{
   return write_wire_u32(ios->memory, output + 0u, report->buttons) &&
          write_wire_u16(ios->memory, output + 4u,
                         (uint16_t) report->accel[0]) &&
          write_wire_u16(ios->memory, output + 6u,
                         (uint16_t) report->accel[1]) &&
          write_wire_u16(ios->memory, output + 8u,
                         (uint16_t) report->accel[2]) &&
          write_wire_u16(ios->memory, output + 10u,
                         (uint16_t) report->ir[0]) &&
          write_wire_u16(ios->memory, output + 12u,
                         (uint16_t) report->ir[1]) &&
          write_wire_u16(ios->memory, output + 14u,
                         (uint16_t) report->extension_buttons) &&
          write_wire_u8(ios->memory, output + 16u,
                        report->connected ? 1u : 0u) &&
          write_wire_u8(ios->memory, output + 17u,
                        report->ir_valid ? 1u : 0u) &&
          write_wire_u8(ios->memory, output + 18u,
                        (uint8_t) report->extension) &&
          write_wire_u8(ios->memory, output + 19u,
                        (uint8_t) report->battery) &&
          write_wire_u32(ios->memory, output + 20u, report->sequence) &&
          write_wire_u32(ios->memory, output + 24u, report->buttons_down) &&
          write_wire_u32(ios->memory, output + 28u, report->buttons_up);
}

static void
handle_ioctl(wii_ios *ios, uint32_t request)
{
   uint32_t fd = 0;
   uint32_t ioctl = 0;
   uint32_t input = 0;
   uint32_t input_length = 0;
   uint32_t output = 0;
   uint32_t output_length = 0;

   if (!wii_mem_read(ios->memory, request + 8u, 4, &fd) ||
       !wii_mem_read(ios->memory, request + 12u, 4, &ioctl) ||
       !wii_mem_read(ios->memory, request + 16u, 4, &input) ||
       !wii_mem_read(ios->memory, request + 20u, 4, &input_length) ||
       !wii_mem_read(ios->memory, request + 24u, 4, &output) ||
       !wii_mem_read(ios->memory, request + 28u, 4, &output_length)) {
      write_request_result(ios, request, IPC_RESULT_INVALID, 0);
      return;
   }
   (void) input;
   (void) input_length;

   if (ios->wpad && ios->wpad_fd >= 0 && fd == (uint32_t) ios->wpad_fd &&
       (ioctl & 0xFFu) == WII_WPAD_IOCTL_READ) {
      const unsigned slot = (ioctl >> WII_WPAD_IOCTL_SLOT_SHIFT) & 0xFFu;
      const uint32_t guest = physical_to_guest(output);
      wii_wpad_report report;

      if (slot >= WII_WPAD_MAX_SLOTS || output_length < WPAD_WIRE_SIZE ||
          !guest || !wii_mem_is_mapped(ios->memory, guest, WPAD_WIRE_SIZE) ||
          !wii_wpad_read(ios->wpad, slot, &report) ||
          !write_wpad_wire(ios, guest, &report)) {
         write_request_result(ios, request, IPC_RESULT_INVALID, 0);
         return;
      }
      write_request_result(ios, request, 0, 0);
      return;
   }

   write_request_result(ios, request, IPC_RESULT_INVALID, 0);
}

static bool
read_vector(wii_memory *memory, uint32_t address, uint32_t *data, uint32_t *length)
{
   return wii_mem_read(memory, address, 4, data) &&
          wii_mem_read(memory, address + 4u, 4, length);
}

static void
handle_ioctlv(wii_ios *ios, uint32_t request)
{
   uint32_t ioctl = 0;
   uint32_t count_in = 0;
   uint32_t count_io = 0;
   uint32_t vector_physical = 0;

   if (!wii_mem_read(ios->memory, request + 12u, 4, &ioctl) ||
       !wii_mem_read(ios->memory, request + 16u, 4, &count_in) ||
       !wii_mem_read(ios->memory, request + 20u, 4, &count_io) ||
       !wii_mem_read(ios->memory, request + 24u, 4, &vector_physical)) {
      write_request_result(ios, request, IPC_RESULT_INVALID, 0);
      return;
   }

   const uint32_t vectors = physical_to_guest(vector_physical);
   if (!vectors) {
      write_request_result(ios, request, IPC_RESULT_INVALID, 0);
      return;
   }
   const uint64_t output_address = (uint64_t) vectors + (uint64_t) count_in * 8u;
   if (output_address > UINT32_MAX) {
      write_request_result(ios, request, IPC_RESULT_ES_INVALID, 0);
      return;
   }
   const uint32_t output_vectors = (uint32_t) output_address;

   /* ES_GetTitleId: one output vector of 8 bytes. */
   if (ioctl == 0x20u && count_io >= 1) {
      uint32_t data = 0;
      uint32_t length = 0;
      if (!read_vector(ios->memory, output_vectors, &data, &length) ||
          length < 8) {
         write_request_result(ios, request, IPC_RESULT_ES_INVALID, 0);
         return;
      }
      const uint32_t guest = physical_to_guest(data);
      if (!guest || !wii_mem_is_mapped(ios->memory, guest, 8) ||
          !wii_mem_write(ios->memory, guest, 4, 0x00000001u) ||
          !wii_mem_write(ios->memory, guest + 4u, 4, 0x00000002u)) {
         write_request_result(ios, request, IPC_RESULT_ES_INVALID, 0);
         return;
      }
      write_request_result(ios, request, 0, 0);
      return;
   }

   /* ES_GetDeviceId: one output vector of 4 bytes. */
   if (ioctl == 0x07u && count_io >= 1) {
      uint32_t data = 0;
      uint32_t length = 0;
      if (!read_vector(ios->memory, output_vectors, &data, &length) ||
          length < 4) {
         write_request_result(ios, request, IPC_RESULT_ES_INVALID, 0);
         return;
      }
      const uint32_t guest = physical_to_guest(data);
      if (!guest || !wii_mem_is_mapped(ios->memory, guest, 4) ||
          !wii_mem_write(ios->memory, guest, 4, 0u)) {
         write_request_result(ios, request, IPC_RESULT_ES_INVALID, 0);
         return;
      }
      write_request_result(ios, request, 0, 0);
      return;
   }

   write_request_result(ios, request, IPC_RESULT_ES_INVALID, 0);
}

static void
handle_request(wii_ios *ios)
{
   const uint32_t request = physical_to_guest(ios->ppcmsg);
   uint32_t command = 0;
   uint32_t argument = 0;

   if (!request ||
       !wii_mem_read(ios->memory, request, 4, &command) ||
       !wii_mem_read(ios->memory, request + 12u, 4, &argument)) {
      return;
   }

   ios->request_count++;

   switch (command) {
   case IPC_CMD_OPEN: {
      char path[64];
      const uint32_t path_address = physical_to_guest(argument);
      uint32_t mode = 0;

      if (!wii_mem_read(ios->memory, request + 16u, 4, &mode)) {
         write_request_result(ios, request, IPC_RESULT_INVALID, 0);
         break;
      }
      (void) mode;

      if (!path_address || !read_string(ios->memory, path_address, path, sizeof(path))) {
         write_request_result(ios, request, IPC_RESULT_INVALID, 0);
         break;
      }
      snprintf(ios->last_path, sizeof(ios->last_path), "%s", path);

      if (strcmp(path, "/dev/es") == 0 ||
          strcmp(path, "/dev/fs") == 0 ||
          strcmp(path, "/dev/di") == 0 ||
          (strcmp(path, "/dev/wpad") == 0 && ios->wpad != NULL)) {
         const uint32_t fd = (uint32_t) ios->next_fd++;
         if (strcmp(path, "/dev/wpad") == 0) {
            ios->wpad_fd = (int) fd;
         }
         /* An OPEN reply returns the descriptor as the request result; libogc
          * ignores the union/fd word when returning from IOS_Open. */
         write_request_result(ios, request, fd, fd);
      } else {
         write_request_result(ios, request, IPC_RESULT_NOENT, 0);
      }
      break;
   }
   case IPC_CMD_CLOSE: {
      uint32_t fd = 0;
      if (wii_mem_read(ios->memory, request + 8u, 4, &fd) &&
          ios->wpad_fd >= 0 && fd == (uint32_t) ios->wpad_fd) {
         ios->wpad_fd = -1;
      }
      write_request_result(ios, request, 0, 0);
      break;
   }
   case IPC_CMD_IOCTL:
      handle_ioctl(ios, request);
      break;
   case IPC_CMD_IOCTLV:
      handle_ioctlv(ios, request);
      break;
   default:
      write_request_result(ios, request, IPC_RESULT_INVALID, 0);
      break;
   }

   ios->completion_request = ios->ppcmsg;
   /* Acknowledge now; the reply is published at the next safe point. */
   ios->ppcctrl = (ios->ppcctrl & 0x30u) | 0x02u;
   ios->completion_pending = true;
}

bool
wii_ios_init(wii_ios *ios, wii_memory *memory)
{
   if (!ios || !memory) {
      return false;
   }

   memset(ios, 0, sizeof(*ios));
   ios->memory = memory;
   ios->next_fd = 1;
   ios->wpad_fd = -1;
   ios->completion_pending = false;
   memory->mmio = wii_ios_mmio;
   memory->mmio_ctx = ios;
   return true;
}

void
wii_ios_attach_irq(wii_ios *ios, wii_irq *irq)
{
   if (ios) {
      ios->irq = irq;
   }
}

void
wii_ios_attach_dsp(wii_ios *ios, wii_dsp *dsp)
{
   if (ios) {
      ios->dsp = dsp;
   }
}

void
wii_ios_attach_wpad(wii_ios *ios, wii_wpad *wpad)
{
   if (ios) {
      ios->wpad = wpad;
   }
}

void
wii_ios_attach_broadway(wii_ios *ios, wii_mmio_fn hook, void *ctx)
{
   if (ios) {
      ios->broadway = hook;
      ios->broadway_ctx = ctx;
   }
}

void
wii_ios_set_irq_active(wii_ios *ios, bool active)
{
   if (ios) {
      ios->irq_active = active;
   }
}

void
wii_ios_tick(wii_ios *ios)
{
   if (!ios || ios->irq_active) {
      return;
   }

   if (ios->ack_pending) {
      ios->ack_pending = false;
      ios->ppcctrl = (ios->ppcctrl & 0x30u) | 0x22u;
      if (ios->irq) {
         wii_irq_raise(ios->irq, WII_IRQ_PI_ACR);
      }
      return;
   }

   if (!ios->completion_pending) {
      return;
   }

   ios->completion_pending = false;
   ios->armmsg = ios->completion_request;
   ios->completion_request = 0;
   ios->ppcctrl = (ios->ppcctrl & 0x30u) | 0x02u | 0x04u;
   if (ios->irq) {
      ios->completion_latched = true;
      wii_irq_raise(ios->irq, WII_IRQ_PI_ACR);
   }
}

bool
wii_ios_mmio(void *ctx, uint32_t address, unsigned size, bool write, uint32_t *value)
{
   wii_ios *ios = ctx;
   unsigned reg;

   if (ios && ios->broadway && value && address >= 0xCC000000u &&
       address < 0xCD000000u &&
       !(ios->irq && (address == WII_IRQ_FLAG || address == WII_IRQ_MASK)) &&
       !(ios->dsp && address >= WII_DSP_BASE && address < WII_DSP_BASE + WII_DSP_SIZE)) {
      /* GX and other unmodelled Broadway devices get first refusal. */
      if (ios->broadway(ios->broadway_ctx, address, size, write, value)) {
         return true;
      }
   }

   if (ios && ios->irq &&
       (address == WII_IRQ_FLAG || address == WII_IRQ_MASK)) {
      return wii_irq_mmio(ios->irq, address, size, write, value);
   }

   if (ios && ios->dsp &&
       address >= WII_DSP_BASE && address < WII_DSP_BASE + WII_DSP_SIZE) {
      return wii_dsp_mmio(ios->dsp, address, size, write, value);
   }

   if (ios && value && size == 4 && address == 0xCD000030u) {
      if (write && *value == 0x40000000u && (ios->ppcctrl & 0x04u)) {
         /* libogc writes ACR after the reply phase. Hardware schedules a
          * second mailbox interrupt; the guest's ack handler then releases
          * the request slot and sends the next queued request. */
         ios->ack_pending = true;
      }
      return true;
   }

   if (!ios || !value || size != 4 || !is_ipc_address(address, &reg)) {
      return false;
   }

   if (write) {
      switch (reg) {
      case IPC_REG_PPCMSG:
         ios->ppcmsg = *value;
         break;
      case IPC_REG_PPCCTRL:
         ios->ppcctrl = *value;
         if (*value & 0x01u) {
            handle_request(ios);
         }
         if (*value & 0x04u) {
            /* The guest accepted the completion; a later reply can latch a
             * new completion interrupt. */
            ios->completion_latched = false;
         }
         if ((*value & 0x0Eu) != 0 && ios->irq) {
            /* The guest acknowledged the IPC reply; the PI cause clears,
             * unless its final control write belongs to a handler that has
             * already queued the next completion. */
            if ((*value & 0x08u) && ios->completion_latched) {
               break;
            }
            wii_irq_clear(ios->irq, WII_IRQ_PI_ACR);
         }
         break;
      case IPC_REG_ARMMSG:
         ios->armmsg = *value;
         break;
      case IPC_REG_ARMCTRL:
         ios->armctrl = *value;
         break;
      default:
         break;
      }
      return true;
   }

   switch (reg) {
   case IPC_REG_PPCMSG:
      *value = ios->ppcmsg;
      break;
   case IPC_REG_PPCCTRL:
      *value = ios->ppcctrl;
      break;
   case IPC_REG_ARMMSG:
      *value = ios->armmsg;
      break;
   case IPC_REG_ARMCTRL:
      *value = ios->armctrl;
      break;
   default:
      return false;
   }
   return true;
}
