/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file recomp_sim.h
 * @brief Run a whole guest through recompiled blocks on the host.
 *
 * The emitter writes PowerPC code, which a Mac cannot execute, so this
 * simulator runs the emitted blocks on a second wii_cpu acting as the host
 * CPU, with its own small address space for the code, a stack and a mirror
 * of the guest registers. The guest's RAM (MEM1 and MEM2 in one buffer) is
 * mapped there too, for the accesses blocks make without a helper. Helper calls land on stub addresses; the bridge
 * syncs the registers the emitted code uses (GPRs, FPRs, PC, LR, CTR, CR, XER,
 * the chain budget)
 * between the mirror and the real guest CPU and calls the C helper.
 *
 * The dispatcher follows vm_recomp_step: compile on first visit, interpret
 * where no block can be emitted, link chain slots, run a chain within the
 * budget, tick between chains, deliver interrupts and the decrementer
 * through an interpreter step, and advance timing by the instructions the
 * chain charged to the budget. Each block counts its runs in a counter in
 * the host address space, as on the Wii U. A guest that hangs or diverges
 * only on the Wii U recompiler can be reproduced here with run_guest's
 * diagnostics.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "wii/cpu.h"
#include "wii/memory.h"

/** @brief One cached block: guest start, host code address, sizes. */
typedef struct recomp_sim_entry
{
   uint32_t pc;
   uint32_t code;
   uint32_t chain;
   uint32_t counter;
   uint16_t instructions;
   uint16_t native;
   uint16_t words; /* host words emitted */
   uint32_t source; /* wii_recomp_code_hash() of the guest code */
   bool compiled;
} recomp_sim_entry;

#define RECOMP_SIM_HASH (1u << 16)
#define RECOMP_SIM_PENDING 8192u

/** @brief Simulator state. */
typedef struct recomp_sim
{
   wii_cpu *guest;
   uint8_t *mem1;
   uint8_t *mem2;
   wii_memory memory;
   wii_cpu host;
   uint32_t code_next;
   recomp_sim_entry entries[RECOMP_SIM_HASH];
   struct { uint32_t target; uint32_t slot; } pending[RECOMP_SIM_PENDING];
   unsigned pending_count;
   uint32_t counter_next;
   uint64_t links;
   uint64_t dispatches;
   uint64_t blocks_compiled;
   uint64_t code_changes;       /* times the guest replaced compiled code */
   wii_code_map code_map;
   uint64_t interp_steps;
   uint64_t helper_calls;
   uint64_t host_steps;         /* host instructions run by blocks */
   uint64_t block_instructions; /* guest instructions they charged */
   bool failed;
} recomp_sim;

/** @brief Allocate the host address space; false when out of memory. */
bool
recomp_sim_init(recomp_sim *sim, wii_cpu *guest);

/** @brief Free the host address space. */
void
recomp_sim_free(recomp_sim *sim);

/**
 * @brief Run one block (or one interpreter step) of the guest.
 *
 * @return false once the simulator itself failed (the host CPU halted, a
 *         block ran away, or the code area is full); details are printed.
 */
bool
recomp_sim_step(recomp_sim *sim);

/** @brief Print block and instruction counts. */
void
recomp_sim_print(const recomp_sim *sim);
