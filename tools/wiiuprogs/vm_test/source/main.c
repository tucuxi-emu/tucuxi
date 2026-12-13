/**
 * @file main.c
 * @brief Wii U host for the Phase 2 VM.
 *
 * Maps guest MEM1/MEM2 through OSAllocVirtAddr + OSMapMemory when possible,
 * falls back to flat heap buffers, loads a DOL from the SD card (or a built-in
 * fallback program), runs the interpreter and prints the result.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>

#include <coreinit/memorymap.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <whb/log.h>
#include <whb/log_console.h>
#include <whb/proc.h>
#include <whb/sdcard.h>

#include "wii/boot.h"
#include "wii/cpu.h"
#include "wii/dol.h"
#include "wii/ios.h"
#include "wii/memory.h"
#include "wpad_wiiu.h"

#define VM_MEM1_VA 0xA0000000u
#define VM_MEM2_VA 0xA2000000u

typedef struct vm_memory
{
   uint8_t *mem1;
   uint8_t *mem2;
   void *backing1;
   void *backing2;
   bool mapped;
} vm_memory;

static bool
map_region(uint32_t virtual_address, size_t size, uint8_t **out, void **backing_out)
{
   uint32_t address = OSAllocVirtAddr(virtual_address, (uint32_t) size, OS_PAGE_SIZE);
   if (address != virtual_address) {
      if (address) {
         OSFreeVirtAddr(address, (uint32_t) size);
      }
      return false;
   }

   void *backing = memalign(OS_PAGE_SIZE, size);
   if (!backing) {
      OSFreeVirtAddr(address, (uint32_t) size);
      return false;
   }
   memset(backing, 0, size);

   for (size_t offset = 0; offset < size; offset += OS_PAGE_SIZE) {
      uint32_t physical = OSEffectiveToPhysical((uint32_t) ((uint8_t *) backing + offset));
      if (!OSMapMemory(address + (uint32_t) offset, physical, OS_PAGE_SIZE,
                       OS_MAP_MEMORY_READ_WRITE)) {
         for (size_t undo = 0; undo < offset; undo += OS_PAGE_SIZE) {
            OSUnmapMemory(address + (uint32_t) undo, OS_PAGE_SIZE);
         }
         OSFreeVirtAddr(address, (uint32_t) size);
         free(backing);
         return false;
      }
   }

   *out = (uint8_t *) (uintptr_t) address;
   *backing_out = backing;
   return true;
}

static void
unmap_region(uint32_t virtual_address, size_t size, void *backing)
{
   for (size_t offset = 0; offset < size; offset += OS_PAGE_SIZE) {
      OSUnmapMemory(virtual_address + (uint32_t) offset, OS_PAGE_SIZE);
   }
   OSFreeVirtAddr(virtual_address, (uint32_t) size);
   free(backing);
}

static bool
vm_memory_init(vm_memory *memory)
{
   memset(memory, 0, sizeof(*memory));

   if (map_region(VM_MEM1_VA, WII_MEM1_SIZE, &memory->mem1, &memory->backing1)) {
      if (map_region(VM_MEM2_VA, WII_MEM2_SIZE, &memory->mem2, &memory->backing2)) {
         memory->mapped = true;
         return true;
      }
      unmap_region(VM_MEM1_VA, WII_MEM1_SIZE, memory->backing1);
      memory->mem1 = NULL;
      memory->backing1 = NULL;
   }

   /* Fallback: flat buffers. The interpreter never dereferences guest
    * addresses directly, so this is functionally identical, just slower. */
   free(memory->backing1);
   memory->backing1 = NULL;
   memory->backing2 = NULL;
   memory->mem1 = memalign(OS_PAGE_SIZE, WII_MEM1_SIZE);
   memory->mem2 = memalign(OS_PAGE_SIZE, WII_MEM2_SIZE);
   if (!memory->mem1 || !memory->mem2) {
      free(memory->mem1);
      free(memory->mem2);
      memory->mem1 = NULL;
      memory->mem2 = NULL;
      return false;
   }
   memset(memory->mem1, 0, WII_MEM1_SIZE);
   memset(memory->mem2, 0, WII_MEM2_SIZE);
   memory->mapped = false;
   return true;
}

static void
vm_memory_destroy(vm_memory *memory)
{
   if (memory->mapped) {
      unmap_region(VM_MEM1_VA, WII_MEM1_SIZE, memory->backing1);
      unmap_region(VM_MEM2_VA, WII_MEM2_SIZE, memory->backing2);
   } else {
      free(memory->mem1);
      free(memory->mem2);
   }
   memset(memory, 0, sizeof(*memory));
}

static uint8_t *
read_file(const char *path, size_t *size)
{
   FILE *file = fopen(path, "rb");
   if (!file) {
      return NULL;
   }
   if (fseek(file, 0, SEEK_END) != 0) {
      fclose(file);
      return NULL;
   }
   const long length = ftell(file);
   if (length <= 0) {
      fclose(file);
      return NULL;
   }
   rewind(file);

   uint8_t *data = malloc((size_t) length);
   if (!data) {
      fclose(file);
      return NULL;
   }
   if (fread(data, 1, (size_t) length, file) != (size_t) length) {
      free(data);
      fclose(file);
      return NULL;
   }
   fclose(file);
   *size = (size_t) length;
   return data;
}

static void
fallback_program(wii_memory *memory)
{
   static const uint32_t code[] = {
      0x3860002Au, /* addi r3, r0, 42 */
      0x3C808000u, /* lis r4, 0x8000 */
      0x90641000u, /* stw r3, 0x1000(r4) */
      0x44000002u, /* sc */
   };
   for (size_t i = 0; i < sizeof(code) / sizeof(code[0]); i++) {
      wii_mem_write(memory, 0x80003100u + (uint32_t) i * 4, 4, code[i]);
   }
}

typedef struct ios_tick_ctx
{
   wii_ios *ios;
   wii_cpu *cpu;
   wii_wpad *wpad;
   unsigned poll_counter;
} ios_tick_ctx;

static void
ios_tick(void *ctx)
{
   ios_tick_ctx *state = ctx;
   if (state->wpad != NULL && (state->poll_counter++ & 0xFFu) == 0) {
      wpad_wiiu_poll(state->wpad);
   }
   wii_ios_set_irq_active(state->ios, (state->cpu->msr & WII_MSR_RI) == 0);
   wii_ios_tick(state->ios);
}

static void
write_result(bool mapped, bool loaded, const char *halt, uint32_t pc,
             uint32_t r3, const uint32_t words[4])
{
   if (!WHBMountSdCard()) {
      return;
   }

   char path[256];
   snprintf(path, sizeof(path), "%s/vm_test.txt", WHBGetSdCardMountPath());
   FILE *file = fopen(path, "w");
   if (file) {
      fprintf(file, "memory=%s\n", mapped ? "mapped" : "flat");
      fprintf(file, "program=%s\n", loaded ? "dol" : "fallback");
      fprintf(file, "halt=%s\n", halt);
      fprintf(file, "pc=%08X\n", pc);
      fprintf(file, "r3=%08X\n", r3);
      fprintf(file, "mem80001000=%08X\n", words[0]);
      fprintf(file, "mem80001004=%08X\n", words[1]);
      fprintf(file, "mem80001008=%08X\n", words[2]);
      fprintf(file, "mem8000100C=%08X\n", words[3]);
      fclose(file);
   }
   WHBUnmountSdCard();
}

int
main(int argc, char **argv)
{
   WHBProcInit();
   WHBLogConsoleInit();

   vm_memory memory;
   if (!vm_memory_init(&memory)) {
      WHBLogPrint("vm_test: out of memory");
   } else {
      wii_memory guest;
      if (!wii_memory_init(&guest, memory.mem1, WII_MEM1_SIZE,
                           memory.mem2, WII_MEM2_SIZE)) {
         WHBLogPrint("vm_test: guest memory init failed");
      } else {
         WHBLogPrintf("vm_test: memory %s", memory.mapped ? "mapped" : "flat");
         guest.permissive_mmio = true;
         wii_ios ios;
         wii_irq irq;
         wii_dsp dsp;
         wii_irq_init(&irq);
         wii_dsp_init(&dsp);
         wii_ios_init(&ios, &guest);
         wii_ios_attach_irq(&ios, &irq);
         wii_ios_attach_dsp(&ios, &dsp);
         wii_wpad wpad;
         wii_wpad_init(&wpad);
         wii_ios_attach_wpad(&ios, &wpad);
         wpad_wiiu_init(&wpad);
         wii_init_boot_info(&guest, "TEST");

         uint32_t entry = 0x80003100u;
         bool loaded = false;

         if (WHBMountSdCard()) {
            char path[256];
            snprintf(path, sizeof(path), "%s/wiiu/vm/test.dol",
                     WHBGetSdCardMountPath());
            size_t size = 0;
            uint8_t *data = read_file(path, &size);
            if (data) {
               wii_image_info info;
               char error[128] = { 0 };
               if (wii_load_dol(&guest, data, size, &info, error, sizeof(error))) {
                  entry = info.entry;
                  loaded = true;
                  WHBLogPrint("vm_test: loaded sd:/wiiu/vm/test.dol");
               } else {
                  WHBLogPrintf("vm_test: DOL load failed: %s", error);
               }
               free(data);
            }
            WHBUnmountSdCard();
         }

         if (!loaded) {
            fallback_program(&guest);
            WHBLogPrint("vm_test: using fallback program");
         }

         wii_cpu cpu;
         wii_cpu_init(&cpu, &guest, entry);
         wii_cpu_set_guest_mode(&cpu, true);
         wii_cpu_set_sc_halt(&cpu, true);
         wii_cpu_attach_irq(&cpu, &irq);
         ios_tick_ctx tick_ctx = { 0 };
         tick_ctx.ios = &ios;
         tick_ctx.cpu = &cpu;
         tick_ctx.wpad = &wpad;
         wii_cpu_set_tick(&cpu, ios_tick, &tick_ctx);
         const wii_halt_reason reason = wii_cpu_run(&cpu, 1000000);

         uint32_t words[4] = { 0, 0, 0, 0 };
         for (unsigned i = 0; i < 4; i++) {
            wii_mem_read(&guest, 0x80001000u + i * 4u, 4, &words[i]);
         }

         WHBLogPrintf("vm_test: halt=%s pc=%08X", wii_halt_reason_name(reason),
                      cpu.pc);
         WHBLogPrintf("vm_test: r3=%08X mem=%08X %08X %08X %08X",
                      cpu.gpr[3], words[0], words[1], words[2], words[3]);
         write_result(memory.mapped, loaded, wii_halt_reason_name(reason),
                      cpu.pc, cpu.gpr[3], words);
         wpad_wiiu_shutdown();
      }
   }

   vm_memory_destroy(&memory);

   while (WHBProcIsRunning()) {
      WHBLogConsoleDraw();
      OSSleepTicks(OSMillisecondsToTicks(50));
   }

   WHBLogConsoleFree();
   WHBProcShutdown();
   return 0;
}
