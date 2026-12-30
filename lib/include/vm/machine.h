/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file machine.h
 * @brief A complete guest machine for a Wii U VM host.
 *
 * Bundles what every host sets up the same way: the guest RAM banks
 * (vm/memory.h), the guest address space, the interrupt controller, DSP,
 * Bluetooth dongle and Wii Remote model behind vIOS, the guest NAND on the SD
 * card, the DOL loader and the CPU with its device tick. A host then only
 * decides what to load and how to run and present it.
 *
 * Typical use:
 *
 * @code
 * static vm_machine machine;  // large, and must not move once started
 * if (vm_machine_init(&machine, "TEST", error, sizeof(error))) {
 *    vm_machine_attach_sd_nand(&machine, &installed);  // SD card mounted
 *    vm_machine_load_dol(&machine, path, &entry, error, sizeof(error));
 *    vm_machine_start(&machine, entry);
 *    wii_cpu_run(&machine.cpu, steps);
 *    vm_machine_destroy(&machine, NULL);
 * }
 * @endcode
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "vm/codegen.h"
#include "vm/memory.h"
#include "vm/recomp.h"
#include "vm/wpad.h"
#include "wii/bt_remote.h"
#include "wii/cpu.h"
#include "wii/di.h"
#include "wii/dol.h"
#include "wii/ios.h"
#include "wii/memory.h"

/** @brief The guest NAND on the SD card, under its mount path: one file. */
#define VM_SD_NAND_FILE "/wiiu/vm/nand.bin"
/** @brief The folder it was in before; used until the menu has moved it. */
#define VM_SD_NAND_DIR "/wiiu/vm/nand"
/** @brief Folder on the SD card with disc images (wii/disc_scan.h). */
#define VM_SD_DISCS_DIR "/wiiu/vm/discs"
/** @brief Folder on the SD card that holds the guest's own SD card. */
#define VM_SD_CARD_DIR "/wiiu/vm/sd"

/**
 * @brief Everything one running guest needs.
 *
 * @note Fields are public so a host can reach the devices (attach MMIO
 *       handlers to `ios`, run `cpu`, read `guest`); set them up only through
 *       the functions below. The struct holds the NAND's file tables and is
 *       large: give it static storage. The CPU tick points at it, so it must
 *       not move after vm_machine_start().
 */
typedef struct vm_machine
{
   vm_memory memory;      /**< Host storage for MEM1/MEM2. */
   wii_memory guest;      /**< Guest address space over `memory`. */
   wii_irq irq;           /**< Hollywood interrupt controller. */
   wii_dsp dsp;           /**< DSP mailbox and control registers. */
   wii_si si;             /**< Serial interface: empty controller ports. */
   wii_ai ai;             /**< Audio interface placeholder (sample counter). */
   wii_vi vi;             /**< Video interface: retrace interrupts, XFB. */
   wii_bt bt;             /**< Emulated Bluetooth dongle (ADR 0003). */
   wii_bt_remote remote;  /**< Virtual Wii Remote on `bt`, driven by `wpad` slot 0. */
   wii_wpad wpad;         /**< Wii Remote model, fed by vm/wpad.h. */
   wii_net net;           /**< Host-backed network behind `/dev/net`, if available. */
   wii_ios ios;           /**< vIOS: IPC and its devices. */
   wii_nand nand;         /**< Guest NAND (ADR 0005), valid if `have_nand`. */
   bool have_nand;        /**< true once vm_machine_attach_sd_nand() succeeded. */
   wii_sd *sd;            /**< Guest SD card, or NULL (vm_machine_attach_sd_card()). */
   wii_di di;             /**< The disc in the drive (vm_machine_load_disc()). */
   wii_image_info image;  /**< Layout of the last image vm_machine_load_dol() loaded. */
   uint32_t image_size;   /**< Bytes in its file. */
   uint32_t image_crc32;  /**< CRC-32 of its file. */
   wii_cpu cpu;           /**< The guest CPU, valid after vm_machine_start(). */
   unsigned poll_counter; /**< Ticks since start; WPAD is polled every 256. */
   vm_codegen codegen;    /**< Codegen area, valid once the recompiler is enabled. */
   vm_recomp recomp;      /**< Block cache and dispatcher. */
   bool recompiler;       /**< true once vm_machine_enable_recompiler() succeeded. */
   bool ready;            /**< true between init and destroy. */
} vm_machine;

/** @brief Outcome of vm_machine_load_dol() and vm_machine_load_disc(). */
typedef enum vm_load_result
{
   VM_LOAD_OK,      /**< Loaded; the entry point is valid. */
   VM_LOAD_MISSING, /**< No readable, non-empty file at the path. */
   VM_LOAD_INVALID, /**< The file is not a loadable DOL; see the error text. */
} vm_load_result;

/**
 * @brief Allocate guest RAM and bring up the devices behind vIOS.
 *
 * Maps or allocates MEM1/MEM2, initialises the address space (with permissive
 * MMIO, as on hardware tests), the IRQ controller, DSP, Bluetooth and WPAD
 * model, attaches them to vIOS, starts the padscore backend and writes the
 * boot information for `game_id`.
 *
 * @param[out] machine Machine to set up. Cleared first.
 * @param game_id      Four-character game ID for the boot information.
 * @param[out] error   Optional buffer for the reason on failure.
 * @param error_size   Size of `error`.
 *
 * @return true on success; check `machine->memory.mapped` for the RAM layout.
 *         On failure nothing is left allocated.
 */
bool
vm_machine_init(vm_machine *machine, const char *game_id, char *error, size_t error_size);

/**
 * @brief Attach the guest NAND in sd:/wiiu/vm/nand.bin to vIOS, or the one in
 *        the folder sd:/wiiu/vm/nand if it was not moved into a file yet
 *        (wii_nand_open_store()).
 *
 * Creates the file and the default system files (SYSCONF,
 * setting.txt) on first use. The SD card must be mounted
 * (WHBMountSdCard()) and stay mounted while the guest runs.
 *
 * @param machine         Machine from vm_machine_init().
 * @param[out] installed  Optional: the wii_nand_install_defaults() result
 *                        (WII_FS_OK, or the FS error; the NAND is still used).
 *
 * @return Where it is; up to ::WII_NAND_STORE_DAMAGED the guest runs without
 *         a NAND.
 */
wii_nand_store
vm_machine_attach_sd_nand(vm_machine *machine, int32_t *installed);

/**
 * @brief Put the folder sd:/wiiu/vm/sd in the guest's front SD slot.
 *
 * The guest sees a FAT32 card holding that folder's files (wii/sd.h);
 * vm_machine_destroy() writes its changes back. Creates the folder on first
 * use. The SD card must be mounted and stay mounted until then.
 *
 * @param machine Machine from vm_machine_init().
 * @param rules   What the program may see and change; NULL for everything.
 * @return false if the folder cannot be read; the slot stays empty.
 */
bool
vm_machine_attach_sd_card(vm_machine *machine, const wii_sd_rules *rules);

/**
 * @brief Load a DOL (or a PowerPC ELF, as `boot.elf` apps ship) from a host
 *        file into guest memory.
 *
 * @param machine      Machine from vm_machine_init().
 * @param path         Host path of the DOL or ELF, or ::WII_TITLE_NAND_PREFIX and
 *                     a path in the attached NAND.
 * @param[out] entry   Receives the entry point on VM_LOAD_OK.
 * @param[out] error   Optional buffer for the reason on VM_LOAD_INVALID.
 * @param error_size   Size of `error`.
 *
 * @return VM_LOAD_OK, VM_LOAD_MISSING or VM_LOAD_INVALID.
 */
vm_load_result
vm_machine_load_dol(vm_machine *machine, const char *path, uint32_t *entry, char *error,
                    size_t error_size);

/**
 * @brief Put a disc image in the drive and load the game on it, as the Wii
 *        Menu does: with the disc's own loader, title and IOS.
 *
 * The console's keys are read for it if the disc needs them, and wiped
 * (vm/console_keys.h). The image stays open until vm_machine_destroy().
 * `image_size` and `image_crc32` are then of the disc's TMD, which is another
 * one for each game and version. Call after vm_machine_attach_sd_nand().
 *
 * @param path  Host path of the ISO or WBFS, or of its first part.
 * @param error Optional buffer for the reason on failure.
 */
vm_load_result
vm_machine_load_disc(vm_machine *machine, const char *path, uint32_t *entry, char *error,
                     size_t error_size);

/**
 * @brief Run the loaded program as an installed title, as ES starts one.
 *
 * If @p path is a content of a title in the attached NAND (wii/title.h), the
 * guest gets that title's ID, and low memory the IOS its TMD asks for.
 * Call after vm_machine_attach_sd_nand() and vm_machine_load_dol().
 *
 * @return false if @p path is not in a title; nothing is changed.
 */
bool
vm_machine_set_title(vm_machine *machine, const char *path);

/**
 * @brief Pass a command line to the loaded program (wii_image_set_argv()).
 *
 * Call between vm_machine_load_dol() and vm_machine_start(). For a homebrew
 * app, `args[0]` is its guest path, `sd:/apps/<folder>/boot.dol`
 * (wii_homebrew_argv()).
 *
 * @return false if the program does not take arguments (no libogc "_arg"
 *         record); it then runs with argc 0.
 */
bool
vm_machine_set_argv(vm_machine *machine, const char *const *args, unsigned count);

/**
 * @brief Set up the CPU at `entry` in guest mode, ready for wii_cpu_run().
 *
 * `sc` halts the run (the hardware tests exit through it). The CPU ticks the
 * devices before every instruction: vm_machine_tick_input(), then
 * vm_machine_tick_ios(). A host device that must run on every tick too
 * (vm_display) installs its own tick with wii_cpu_set_tick() after this call
 * and calls both helpers around its own work.
 *
 * @param machine Machine from vm_machine_init(); must not move afterwards.
 * @param entry   Guest entry point.
 */
void
vm_machine_start(vm_machine *machine, uint32_t entry);

/**
 * @brief Enable the block recompiler for this machine.
 *
 * Obtains the codegen area and initialises the block cache. If it returns
 * false, the machine keeps using the interpreter.
 *
 * @param machine    Machine after vm_machine_start().
 * @param code_limit Maximum codegen bytes (at most the area size).
 *
 * @return true if the codegen area and dispatcher are ready.
 */
bool
vm_machine_enable_recompiler(vm_machine *machine, uint32_t code_limit);

/**
 * @brief Run the guest for up to @p max_instructions.
 *
 * Uses the interpreter, or the recompiler when enabled, and returns
 * ::WII_HALT_STEP_LIMIT when the budget is consumed without halting.
 *
 * @param machine          Started machine.
 * @param max_instructions Instruction budget.
 *
 * @return The halt reason, or ::WII_HALT_STEP_LIMIT for a consumed budget.
 */
wii_halt_reason
vm_machine_run(vm_machine *machine, uint32_t max_instructions);

/**
 * @brief Stop the WPAD backend, hand back the code area, close NAND files
 *        and release guest RAM.
 *
 * Call before unmounting the SD card, after the guest thread has stopped,
 * and, with the recompiler, from the codegen core. Safe on a cleared or
 * failed machine.
 *
 * @param machine Machine to tear down; cleared afterwards.
 * @param sync    Receives what was written back to the guest's SD card
 *                folder, or NULL.
 */
void
vm_machine_destroy(vm_machine *machine, wii_sd_sync_stats *sync);

/**
 * @brief Tick, first half: poll the Wii Remotes every 256 ticks.
 *
 * @note Inline because the CPU ticks before every guest instruction; an
 *       extra call there costs measurable throughput on the Wii U.
 *
 * @param machine Started machine.
 */
static inline void
vm_machine_tick_input(vm_machine *machine)
{
   if ((machine->poll_counter++ & 0xFFu) == 0) {
      vm_wpad_poll(&machine->wpad);
      wii_ios_tick_touch(&machine->ios);
   }
}

/**
 * @brief Tick, second half: update the IRQ line and tick vIOS.
 *
 * With the recompiler, which ticks between chains of blocks, the tick runs
 * only when it can matter (wii_ios_tick_if_due()).
 *
 * @param machine Started machine.
 */
static inline void
vm_machine_tick_ios(vm_machine *machine)
{
   const bool irq_active = (machine->cpu.msr & WII_MSR_RI) == 0;

   if (machine->recompiler) {
      wii_ios_tick_if_due(&machine->ios, irq_active);
      return;
   }
   wii_ios_set_irq_active(&machine->ios, irq_active);
   wii_ios_tick(&machine->ios);
}
