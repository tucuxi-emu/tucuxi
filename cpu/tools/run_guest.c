#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wii/cpu.h"
#include "wii/dol.h"
#include "wii/ios.h"
#include "wii/memory.h"

static uint8_t *
read_file(const char *path, size_t *out_size)
{
   FILE *file = fopen(path, "rb");
   if (!file) {
      perror(path);
      return NULL;
   }

   if (fseek(file, 0, SEEK_END) != 0) {
      fclose(file);
      return NULL;
   }
   const long length = ftell(file);
   if (length < 0) {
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
   *out_size = (size_t) length;
   return data;
}

static void
ios_tick(void *ctx)
{
   wii_ios_tick((wii_ios *) ctx);
}

int
main(int argc, char **argv)
{
   if (argc < 2 || argc > 4) {
      fprintf(stderr,
              "usage: %s <guest.dol|guest.elf> [max_steps] [dump_address]\n",
              argv[0]);
      return 2;
   }

   size_t file_size = 0;
   uint8_t *file_data = read_file(argv[1], &file_size);
   if (!file_data) {
      return 2;
   }

   uint8_t *mem1 = calloc(1, WII_MEM1_SIZE);
   uint8_t *mem2 = calloc(1, WII_MEM2_SIZE);
   if (!mem1 || !mem2) {
      fprintf(stderr, "out of memory\n");
      free(file_data);
      free(mem1);
      free(mem2);
      return 2;
   }

   wii_memory memory;
   if (!wii_memory_init(&memory, mem1, WII_MEM1_SIZE, mem2, WII_MEM2_SIZE)) {
      fprintf(stderr, "failed to initialise guest memory\n");
      return 2;
   }

   memory.permissive_mmio = true;
   wii_ios ios;
   wii_irq irq;
   wii_dsp dsp;
   wii_irq_init(&irq);
   wii_dsp_init(&dsp);
   wii_ios_init(&ios, &memory);
   wii_ios_attach_irq(&ios, &irq);
   wii_ios_attach_dsp(&ios, &dsp);

   wii_image_info info;
   char error[128] = { 0 };
   const bool is_elf = file_size >= 4 && memcmp(file_data, "\x7f" "ELF", 4) == 0;
   const bool loaded = is_elf
      ? wii_load_elf(&memory, file_data, file_size, &info, error, sizeof(error))
      : wii_load_dol(&memory, file_data, file_size, &info, error, sizeof(error));

   if (!loaded) {
      fprintf(stderr, "load failed: %s\n", error);
      free(file_data);
      free(mem1);
      free(mem2);
      return 1;
   }

   printf("loaded %s: entry 0x%08X text 0x%08X..0x%08X\n",
          is_elf ? "ELF" : "DOL", info.entry, info.text_min, info.text_max);

   wii_cpu cpu;
   wii_cpu_init(&cpu, &memory, info.entry);
   wii_cpu_set_guest_mode(&cpu, true);
   wii_cpu_set_sc_halt(&cpu, true);
   wii_cpu_attach_irq(&cpu, &irq);
   wii_cpu_set_tick(&cpu, ios_tick, &ios);

   const uint64_t max_steps = argc == 3 ? strtoull(argv[2], NULL, 0) : 1000000;
   const wii_halt_reason reason = wii_cpu_run(&cpu, max_steps);

   printf("halt: %s after %llu instructions, pc 0x%08X\n",
          wii_halt_reason_name(reason), (unsigned long long) cpu.instructions,
          cpu.pc);

   for (unsigned i = 3; i <= 10; i++) {
      printf("r%u = 0x%08X%s", i, cpu.gpr[i], (i % 4 == 2) ? "\n" : "  ");
   }
   printf("lr = 0x%08X ctr = 0x%08X cr = 0x%08X\n",
          cpu.lr, cpu.ctr, cpu.cr);
   printf("exceptions = %u first pc 0x%08X vector 0x%08X\n",
          cpu.exception_count, cpu.first_exception_pc,
          cpu.first_exception_vector);
   printf("ipc msg=%08X ctrl=%08X arm=%08X irq=%08X/%08X msr=%08X\n",
          ios.ppcmsg, ios.ppcctrl, ios.armmsg, irq.flags, irq.mask, cpu.msr);

   if (argc == 4) {
      const uint32_t dump_address = (uint32_t) strtoul(argv[3], NULL, 0);
      for (unsigned i = 0; i < 4; i++) {
         uint32_t word = 0;
         if (wii_mem_read(&memory, dump_address + i * 4u, 4, &word)) {
            printf("mem[0x%08X] = 0x%08X\n", dump_address + i * 4u, word);
         } else {
            printf("mem[0x%08X] = <fault>\n", dump_address + i * 4u);
         }
      }
   }

   free(file_data);
   free(mem1);
   free(mem2);
   return 0;
}
