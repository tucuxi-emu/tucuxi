/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * cpu_probe — report the memory/privilege facts the CPU-side plan depends on.
 *
 * This is a Wii U homebrew app. It only calls documented coreinit/WHB APIs and
 * does not try privileged instructions, so it is safe to run on retail hardware.
 * Results are shown on screen (TV + GamePad) and written to the SD card as
 * cpu_probe.txt so they can be copied back into docs/cpu-side.md.
 *
 * Open questions this answers:
 *   - what virtual range does OSGetMapVirtAddrRange actually return?
 *   - can OSAllocVirtAddr reserve the Wii's 0x80000000 / 0x90000000? (expected: no)
 *   - does OSMapMemory work at the start of the map window, and is the mapping
 *     coherent when written through?
 *   - how much MEM1/MEM2/foreground memory does a root app actually get?
 */

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>

#include <coreinit/cache.h>
#include <coreinit/memory.h>
#include <coreinit/memorymap.h>
#include <coreinit/systeminfo.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <whb/log.h>
#include <whb/log_console.h>
#include <whb/proc.h>
#include <whb/sdcard.h>

#define MAX_LINES 16
#define LINE_LEN  128

static char sLines[MAX_LINES][LINE_LEN];
static int sLineCount = 0;

static void
addLine(const char *fmt, ...)
{
   if (sLineCount >= MAX_LINES) {
      return;
   }

   va_list args;
   va_start(args, fmt);
   vsnprintf(sLines[sLineCount], LINE_LEN, fmt, args);
   va_end(args);

   WHBLogPrint(sLines[sLineCount]);
   sLineCount++;
}

static void
saveToSdCard(void)
{
   if (!WHBMountSdCard()) {
      addLine("sd: mount failed");
      return;
   }

   char path[256];
   snprintf(path, sizeof(path), "%s/cpu_probe.txt", WHBGetSdCardMountPath());

   FILE *file = fopen(path, "w");
   if (!file) {
      addLine("sd: open failed");
      WHBUnmountSdCard();
      return;
   }

   for (int i = 0; i < sLineCount; i++) {
      fprintf(file, "%s\n", sLines[i]);
   }
   fclose(file);

   addLine("sd: wrote cpu_probe.txt");
   WHBUnmountSdCard();
}

int
main(int argc, char **argv)
{
   WHBProcInit();
   WHBLogConsoleInit();

   addLine("cpu_probe: Wii U memory map probe");

   OSSystemInfo *info = OSGetSystemInfo();
   addLine("sys: bus=%u core=%u ratio=%u",
           info->busClockSpeed, info->coreClockSpeed,
           info->busClockSpeed ? info->coreClockSpeed / info->busClockSpeed : 0);

   uint32_t fgAddr = 0, fgSize = 0;
   OSGetForegroundBucket(&fgAddr, &fgSize);
   uint32_t freeAddr = 0, freeSize = 0;
   OSGetForegroundBucketFreeArea(&freeAddr, &freeSize);
   addLine("fg: %08X+%08X free: %08X+%08X",
           fgAddr, fgSize, freeAddr, freeSize);

   uint32_t vaStart = 0, vaSize = 0;
   OSGetMapVirtAddrRange(&vaStart, &vaSize);
   addLine("mapVA: %08X+%08X", vaStart, vaSize);

   uint32_t physAddr = 0, physSize = 0;
   OSGetAvailPhysAddrRange(&physAddr, &physSize);
   uint32_t dataPhysAddr = 0, dataPhysSize = 0;
   OSGetDataPhysAddrRange(&dataPhysAddr, &dataPhysSize);
   addLine("phys: %08X+%08X data: %08X+%08X",
           physAddr, physSize, dataPhysAddr, dataPhysSize);

   uint32_t mem1Addr = 0, mem1Size = 0, mem2Addr = 0, mem2Size = 0;
   int mem1Result = OSGetMemBound(OS_MEM1, &mem1Addr, &mem1Size);
   int mem2Result = OSGetMemBound(OS_MEM2, &mem2Addr, &mem2Size);
   addLine("mem1(%d): %08X+%08X mem2(%d): %08X+%08X",
           mem1Result, mem1Addr, mem1Size, mem2Result, mem2Addr, mem2Size);

   addLine("query: 80000000=%X 90000000=%X A0000000=%X F4000000=%X",
           (unsigned) OSQueryVirtAddr(0x80000000u),
           (unsigned) OSQueryVirtAddr(0x90000000u),
           (unsigned) OSQueryVirtAddr(0xA0000000u),
           (unsigned) OSQueryVirtAddr(0xF4000000u));
   addLine("valid: 80000000=%d 90000000=%d A0000000=%d F4000000=%d",
           OSIsAddressValid(0x80000000u), OSIsAddressValid(0x90000000u),
           OSIsAddressValid(0xA0000000u), OSIsAddressValid(0xF4000000u));

   uint32_t wiiMem1 = OSAllocVirtAddr(0x80000000u, 0x01800000u, OS_PAGE_SIZE);
   addLine("alloc 80000000/24M -> %08X", wiiMem1);
   if (wiiMem1) {
      OSFreeVirtAddr(wiiMem1, 0x01800000u);
   }

   uint32_t wiiMem2 = OSAllocVirtAddr(0x90000000u, 0x04000000u, OS_PAGE_SIZE);
   addLine("alloc 90000000/64M -> %08X", wiiMem2);
   if (wiiMem2) {
      OSFreeVirtAddr(wiiMem2, 0x04000000u);
   }

   uint32_t autoAddr = OSAllocVirtAddr(0, 0x01000000u, OS_PAGE_SIZE);
   addLine("alloc auto/16M -> %08X", autoAddr);
   if (autoAddr) {
      OSFreeVirtAddr(autoAddr, 0x01000000u);
   }

   uint32_t mapAddr = OSAllocVirtAddr(vaStart, OS_PAGE_SIZE, OS_PAGE_SIZE);
   addLine("alloc mapstart -> %08X", mapAddr);

   if (mapAddr) {
      void *backing = memalign(OS_PAGE_SIZE, OS_PAGE_SIZE);
      BOOL mapped = FALSE;
      BOOL coherent = FALSE;

      if (backing) {
         uint32_t backingPhys = OSEffectiveToPhysical((uint32_t) backing);
         mapped = OSMapMemory(mapAddr, backingPhys, OS_PAGE_SIZE,
                              OS_MAP_MEMORY_READ_WRITE);

         if (mapped) {
            *(volatile uint32_t *) mapAddr = 0xCAFEBABE;
            DCFlushRange((void *) mapAddr, OS_PAGE_SIZE);
            DCInvalidateRange(backing, OS_PAGE_SIZE);
            coherent = (*(volatile uint32_t *) backing == 0xCAFEBABE);
            OSUnmapMemory(mapAddr, OS_PAGE_SIZE);
         }

         free(backing);
      }

      OSFreeVirtAddr(mapAddr, OS_PAGE_SIZE);
      addLine("map page: ok=%d coherent=%d", mapped, coherent);
   } else {
      addLine("map page: skipped (no VA)");
   }

   saveToSdCard();
   addLine("HOME to exit");

   while (WHBProcIsRunning()) {
      WHBLogConsoleDraw();
      OSSleepTicks(OSMillisecondsToTicks(50));
   }

   WHBLogConsoleFree();
   WHBProcShutdown();
   return 0;
}
