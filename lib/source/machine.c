/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/machine.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <whb/sdcard.h>

#include "vm/audio.h"
#include "vm/console_keys.h"
#include "vm/file.h"
#include "wii/session.h"
#include "vm/wpad.h"
#include "wii/boot.h"
#include "wii/crypto.h"
#include "wii/disc_boot.h"
#include "wii/dol.h"
#include "wii/net.h"
#include "wii/title.h"

static void
set_error(char *error, size_t error_size, const char *message)
{
   if (error && error_size) {
      snprintf(error, error_size, "%s", message);
   }
}

bool
vm_machine_init(vm_machine *machine, const char *game_id, char *error, size_t error_size)
{
   memset(machine, 0, sizeof(*machine));

   if (!vm_memory_init(&machine->memory)) {
      set_error(error, error_size, "out of memory");
      return false;
   }
   if (!wii_memory_init(&machine->guest, machine->memory.mem1, WII_MEM1_SIZE,
                        machine->memory.mem2, WII_MEM2_SIZE)) {
      vm_memory_destroy(&machine->memory);
      set_error(error, error_size, "guest memory init failed");
      return false;
   }
   machine->guest.permissive_mmio = true;

   wii_irq_init(&machine->irq);
   wii_dsp_init(&machine->dsp);
   wii_dsp_attach_memory(&machine->dsp, &machine->guest);
   wii_bt_init(&machine->bt);
   wii_ios_init(&machine->ios, &machine->guest);
   wii_ios_attach_irq(&machine->ios, &machine->irq);
   wii_ios_attach_dsp(&machine->ios, &machine->dsp);
   wii_si_init(&machine->si, &machine->irq);
   wii_ios_attach_si(&machine->ios, &machine->si);
   /* The CPU is initialised later, in place, so its timebase stays here. */
   wii_vi_init(&machine->vi, &machine->irq, &machine->cpu.tb);
   wii_dsp_attach(&machine->dsp, &machine->irq, &machine->cpu.tb);
   wii_ios_attach_vi(&machine->ios, &machine->vi);
   wii_ios_attach_timebase(&machine->ios, &machine->cpu.tb);
   wii_ai_init(&machine->ai, &machine->cpu.tb);
   wii_ios_attach_ai(&machine->ios, &machine->ai);
   wii_dsp_attach_ai(&machine->dsp, &machine->ai.control);
   /* Without a voice the guest runs all the same, silently. */
   (void) vm_audio_init(&machine->dsp, &machine->guest);
   wii_ios_attach_bt(&machine->ios, &machine->bt);
   /* One virtual Wii Remote in slot 0, reachable for pairing, as in
    * run_guest. It reports whatever the model holds for slot 0: a real
    * remote on WPAD channel 0, otherwise the GamePad (vm_wpad_set_gamepad). */
   wii_bt_remote_init(&machine->remote, 0);
   wii_bt_attach_remote(&machine->bt, &machine->remote);
   wii_bt_set_timebase(&machine->bt, &machine->cpu.tb);
   wii_bt_remote_set_enabled(&machine->remote, true);
   wii_wpad_init(&machine->wpad);
   wii_ios_attach_wpad(&machine->ios, &machine->wpad);
   vm_wpad_init(&machine->wpad);
   if (wii_net_init(&machine->net)) {
      wii_ios_attach_net(&machine->ios, &machine->net);
   }
   wii_init_boot_info(&machine->guest, game_id);

   machine->ready = true;
   return true;
}

wii_nand_store
vm_machine_attach_sd_nand(vm_machine *machine, int32_t *installed)
{
   static const char *const dirs[] = { "/wiiu", "/wiiu/vm" };
   char path[WII_NAND_ROOT_MAX];
   char file[WII_NAND_ROOT_MAX];

   for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
      snprintf(path, sizeof(path), "%s%s", WHBGetSdCardMountPath(), dirs[i]);
      /* Existing directories fail with EEXIST, which is fine. */
      mkdir(path, 0777);
   }
   snprintf(path, sizeof(path), "%s%s", WHBGetSdCardMountPath(), VM_SD_NAND_DIR);
   snprintf(file, sizeof(file), "%s%s", WHBGetSdCardMountPath(), VM_SD_NAND_FILE);
   const wii_nand_store store = wii_nand_open_store(&machine->nand, file, path);
   if (store <= WII_NAND_STORE_DAMAGED) {
      return store;
   }
   const int32_t result = wii_nand_install_defaults(&machine->nand, NULL);
   if (installed) {
      *installed = result;
   }
   wii_ios_attach_nand(&machine->ios, &machine->nand);
   machine->have_nand = true;
   /* The virtual remote is paired with this console, as after a sync, so
    * SDK titles accept it when it reconnects. */
   wii_nand_register_remote(&machine->nand, machine->remote.slot, machine->remote.bdaddr);
   (void) wii_nand_sync(&machine->nand);
   return store;
}

bool
vm_machine_attach_sd_card(vm_machine *machine, const wii_sd_rules *rules)
{
   char path[WII_NAND_ROOT_MAX];
   snprintf(path, sizeof(path), "%s/wiiu", WHBGetSdCardMountPath());
   mkdir(path, 0777);
   snprintf(path, sizeof(path), "%s/wiiu/vm", WHBGetSdCardMountPath());
   mkdir(path, 0777);
   snprintf(path, sizeof(path), "%s%s", WHBGetSdCardMountPath(), VM_SD_CARD_DIR);
   machine->sd = wii_sd_open_rules(path, rules);
   wii_ios_attach_sd(&machine->ios, machine->sd);
   return machine->sd != NULL;
}

vm_load_result
vm_machine_load_dol(vm_machine *machine, const char *path, uint32_t *entry, char *error,
                    size_t error_size)
{
   size_t size = 0;
   const size_t prefix = strlen(WII_TITLE_NAND_PREFIX);
   uint8_t *data = NULL;
   if (strncmp(path, WII_TITLE_NAND_PREFIX, prefix) != 0) {
      data = vm_read_file(path, &size);
   } else if (machine->have_nand) {
      data = wii_nand_load(&machine->nand, path + prefix, &size);
   }
   if (!data) {
      return VM_LOAD_MISSING;
   }

   wii_image_info info;
   char reason[128] = { 0 };
   const bool is_elf = size >= 4u && memcmp(data, "\x7f" "ELF", 4) == 0;
   const bool loaded =
      is_elf ? wii_load_elf(&machine->guest, data, size, &info, reason, sizeof(reason))
             : wii_load_dol(&machine->guest, data, size, &info, reason, sizeof(reason));
   const uint32_t crc32 = loaded ? wii_session_crc32(data, size) : 0;
   free(data);
   if (!loaded) {
      set_error(error, error_size, reason);
      return VM_LOAD_INVALID;
   }
   machine->image = info;
   machine->image_size = (uint32_t) size;
   machine->image_crc32 = crc32;
   *entry = info.entry;
   return VM_LOAD_OK;
}

/* The keys the disc in the drive needs, if it needs any. */
static void
load_disc_keys(wii_di *di)
{
   static uint8_t otp[WII_OTP_SIZE] __attribute__((aligned(0x40)));
   char dump[256];
   snprintf(dump, sizeof(dump), "%s%s", WHBGetSdCardMountPath(), VM_SD_OTP_FILE);
   if (di->info.encrypted && console_keys_read(otp, dump)) {
      wii_disc_keys keys;
      wii_disc_keys_from_otp(&keys, otp);
      wii_di_set_keys(di, &keys);
      wii_wipe(&keys, sizeof(keys));
   }
   wii_wipe(otp, sizeof(otp));
}

vm_load_result
vm_machine_load_disc(vm_machine *machine, const char *path, uint32_t *entry, char *error,
                     size_t error_size)
{
   wii_di *di = &machine->di;
   wii_di_close(di);
   if (!wii_di_init(di, path)) {
      set_error(error, error_size, "the disc image cannot be opened, or part of it is missing");
      return VM_LOAD_MISSING;
   }
   load_disc_keys(di);
   wii_disc_result result = wii_di_open_partition(di, di->info.game);
   wii_di_set_keys(di, NULL);
   if (result == WII_DISC_OK) {
      result = wii_disc_boot(&machine->guest, &di->disc, &di->info, &di->partition, entry);
   }
   if (result != WII_DISC_OK) {
      set_error(error, error_size, wii_disc_result_text(result));
      wii_di_close(di);
      return VM_LOAD_INVALID;
   }
   wii_ios_attach_di(&machine->ios, di);
   (void) wii_ios_set_disc_title(&machine->ios); /* without room in the NAND: no saves */
   uint32_t number;
   uint16_t revision;
   if (wii_ios_disc_ios(&machine->ios, &number, &revision)) {
      (void) wii_boot_set_ios(&machine->guest, number, revision);
   }
   machine->image_size = di->partition.tmd_size;
   machine->image_crc32 = wii_session_crc32(di->partition.tmd, di->partition.tmd_size);
   return VM_LOAD_OK;
}

bool
vm_machine_set_title(vm_machine *machine, const char *path)
{
   uint64_t title;
   if (!wii_title_from_path(path, &title)) {
      return false;
   }
   wii_ios_set_title(&machine->ios, title);
   uint32_t number;
   uint16_t revision;
   if (wii_ios_title_ios(&machine->ios, &number, &revision)) {
      (void) wii_boot_set_ios(&machine->guest, number, revision);
   }
   return true;
}

bool
vm_machine_set_argv(vm_machine *machine, const char *const *args, unsigned count)
{
   return wii_image_set_argv(&machine->guest, &machine->image, args, count);
}

/* The CPU's device tick: input, then vIOS. */
static void
machine_tick(void *ctx)
{
   vm_machine *machine = ctx;
   vm_machine_tick_input(machine);
   vm_machine_tick_ios(machine);
}

void
vm_machine_start(vm_machine *machine, uint32_t entry)
{
   wii_cpu_init(&machine->cpu, &machine->guest, entry);
   wii_cpu_set_guest_mode(&machine->cpu, true);
   /* Only an exit sc ends the run (the test programs' marker, or no guest
    * handler); libogc and the SDK sync the hardware through sc. */
   wii_cpu_set_sc_exit(&machine->cpu);
   wii_cpu_attach_irq(&machine->cpu, &machine->irq);
   machine->poll_counter = 0;
   wii_cpu_set_tick(&machine->cpu, machine_tick, machine);
   /* Skip the guest's idle time to the next retrace or IOS reply; the
    * runner keeps the guest from running ahead of real time (vm_runner). */
   wii_cpu_set_idle(&machine->cpu, wii_ios_next_event, &machine->ios);
}

bool
vm_machine_enable_recompiler(vm_machine *machine, uint32_t code_limit)
{
   if (!machine || !machine->ready) {
      return false;
   }
   if (machine->recompiler) {
      return true;
   }
   if (!vm_codegen_init(&machine->codegen, code_limit)) {
      return false;
   }
   if (!vm_recomp_init(&machine->recomp, &machine->cpu, &machine->codegen)) {
      return false;
   }
   machine->recompiler = true;
   return true;
}

wii_halt_reason
vm_machine_run(vm_machine *machine, uint32_t max_instructions)
{
   uint64_t start;

   if (!machine) {
      return WII_HALT_INVALID_INSTRUCTION;
   }
   if (!machine->recompiler) {
      return wii_cpu_run(&machine->cpu, max_instructions);
   }

   start = machine->cpu.instructions;
   while (machine->cpu.halt == WII_HALT_NONE &&
          machine->cpu.instructions - start < max_instructions) {
      if (!vm_recomp_step(&machine->recomp)) {
         return machine->cpu.halt != WII_HALT_NONE
                   ? machine->cpu.halt
                   : WII_HALT_UNIMPLEMENTED;
      }
   }
   if (machine->cpu.halt != WII_HALT_NONE) {
      return machine->cpu.halt;
   }
   return WII_HALT_STEP_LIMIT;
}

void
vm_machine_destroy(vm_machine *machine, wii_sd_sync_stats *sync)
{
   if (sync) {
      memset(sync, 0, sizeof(*sync));
   }
   if (!machine->ready) {
      return;
   }
   vm_audio_shutdown();
   vm_wpad_shutdown();
   if (machine->recompiler) {
      /* The guest thread has stopped, so no block runs from the area. */
      (void) vm_codegen_release(&machine->codegen);
   }
   if (machine->have_nand) {
      wii_nand_close_all(&machine->nand);
   }
   if (machine->sd) {
      /* The guest has stopped: write its changes back to sd:/wiiu/vm/sd. */
      (void) wii_sd_sync(machine->sd, sync);
      wii_sd_close(machine->sd);
      machine->sd = NULL;
   }
   wii_di_close(&machine->di);
   wii_net_shutdown(&machine->net);
   vm_memory_destroy(&machine->memory);
   memset(machine, 0, sizeof(*machine));
}
