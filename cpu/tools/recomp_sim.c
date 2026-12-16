/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "recomp_sim.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wii/recomp.h"
#include "wii/recomp_emit.h"
#include "wii/recomp_mem.h"

/* Host address space layout. */
#define SIM_EXIT   0x80001000u
#define SIM_LOAD   0x80001100u
#define SIM_STORE  0x80001200u
#define SIM_EXEC   0x80001300u
#define SIM_FP     0x80001400u
#define SIM_MIRROR 0x80002000u
#define SIM_STACK  0x80010000u
#define SIM_CODE   0x80100000u
#define SIM_CODE_END 0x81700000u
#define SIM_MEM_SIZE 0x01800000u

/* A block runs at most a few thousand host instructions; far more means
 * the emitted code loops. */
#define SIM_MAX_HOST_STEPS 1000000u

static const wii_recomp_ops k_sim_ops = { SIM_LOAD, SIM_STORE, SIM_EXEC,
                                          SIM_FP };

bool
recomp_sim_init(recomp_sim *sim, wii_cpu *guest)
{
   memset(sim, 0, sizeof(*sim));
   sim->guest = guest;
   sim->mem1 = calloc(1, SIM_MEM_SIZE);
   sim->mem2 = calloc(1, 0x10000);
   if (!sim->mem1 || !sim->mem2 ||
       !wii_memory_init(&sim->memory, sim->mem1, SIM_MEM_SIZE, sim->mem2,
                        0x10000)) {
      recomp_sim_free(sim);
      return false;
   }
   sim->code_next = SIM_CODE;
   return true;
}

void
recomp_sim_free(recomp_sim *sim)
{
   free(sim->mem1);
   free(sim->mem2);
   sim->mem1 = NULL;
   sim->mem2 = NULL;
}

/* --- The registers emitted code reads and writes, mirrored big-endian. --- */

static const size_t k_sim_scalars[] = {
   offsetof(wii_cpu, pc), offsetof(wii_cpu, lr), offsetof(wii_cpu, ctr),
   offsetof(wii_cpu, cr), offsetof(wii_cpu, xer),
};

static uint32_t *
sim_scalar(wii_cpu *cpu, size_t offset)
{
   return (uint32_t *) ((uint8_t *) cpu + offset);
}

static void
mirror_put(recomp_sim *sim, size_t offset, uint32_t value)
{
   (void) wii_mem_write(&sim->memory, SIM_MIRROR + (uint32_t) offset, 4, value);
}

static uint32_t
mirror_get(recomp_sim *sim, size_t offset)
{
   uint32_t value = 0;
   (void) wii_mem_read(&sim->memory, SIM_MIRROR + (uint32_t) offset, 4, &value);
   return value;
}

static void
mirror_from_guest(recomp_sim *sim)
{
   for (unsigned i = 0; i < 32; i++) {
      mirror_put(sim, offsetof(wii_cpu, gpr) + i * 4u, sim->guest->gpr[i]);
   }
   for (size_t i = 0; i < WII_ARRAY_SIZE(k_sim_scalars); i++) {
      mirror_put(sim, k_sim_scalars[i], *sim_scalar(sim->guest, k_sim_scalars[i]));
   }
}

static void
guest_from_mirror(recomp_sim *sim)
{
   for (unsigned i = 0; i < 32; i++) {
      sim->guest->gpr[i] = mirror_get(sim, offsetof(wii_cpu, gpr) + i * 4u);
   }
   for (size_t i = 0; i < WII_ARRAY_SIZE(k_sim_scalars); i++) {
      *sim_scalar(sim->guest, k_sim_scalars[i]) =
         mirror_get(sim, k_sim_scalars[i]);
   }
}

static recomp_sim_entry *
sim_slot(recomp_sim *sim, uint32_t pc, bool *found)
{
   unsigned index = (pc >> 2) & (RECOMP_SIM_HASH - 1u);

   for (unsigned probe = 0; probe < RECOMP_SIM_HASH; probe++) {
      recomp_sim_entry *entry = &sim->entries[index];
      if (entry->pc == 0) {
         *found = false;
         return entry;
      }
      if (entry->pc == pc) {
         *found = true;
         return entry;
      }
      index = (index + 1u) & (RECOMP_SIM_HASH - 1u);
   }
   *found = false;
   return NULL;
}

/* As vm_recomp's emit_prefix: shorten the block to what the emitter can
 * write. */
static bool
sim_emit(wii_recomp_block *block, wii_recomp_emitter *emitter, uint32_t *code,
         size_t capacity)
{
   for (unsigned attempt = 0; attempt < 3 && block->count > 0; attempt++) {
      wii_recomp_emitter_init(emitter, code, capacity);
      if (wii_recomp_emit_block(emitter, block, &k_sim_ops) &&
          !emitter->overflow) {
         return true;
      }
      if (emitter->failed_index >= block->count) {
         block->count--;
      } else {
         block->count = emitter->failed_index;
      }
      block->next_pc = block->start_pc + block->count * 4u;
      block->end = WII_RECOMP_END_EXTERNAL;
      block->target_known = false;
   }
   return false;
}

static recomp_sim_entry *
sim_compile(recomp_sim *sim, recomp_sim_entry *entry, uint32_t pc)
{
   static uint32_t code[WII_RECOMP_MAX_CODE_WORDS];
   wii_recomp_block block;
   wii_recomp_emitter emitter;

   memset(entry, 0, sizeof(*entry));
   entry->pc = pc;
   if (!wii_recomp_discover(sim->guest->memory, pc, &block) ||
       !sim_emit(&block, &emitter, code, WII_ARRAY_SIZE(code))) {
      return entry; /* interpret here */
   }
   if (sim->code_next + emitter.count * 4u > SIM_CODE_END) {
      fprintf(stderr, "recomp sim: code area full\n");
      sim->failed = true;
      return entry;
   }
   for (size_t i = 0; i < emitter.count; i++) {
      (void) wii_mem_write(&sim->memory, sim->code_next + (uint32_t) i * 4u, 4,
                           code[i]);
   }
   entry->code = sim->code_next;
   entry->instructions = (uint16_t) block.count;
   entry->native = (uint16_t) emitter.native_count;
   sim->code_next += (uint32_t) ((emitter.count * 4u + 63u) & ~(size_t) 63u);
   sim->blocks_compiled++;
   return entry;
}

static bool
sim_call_helper(recomp_sim *sim)
{
   wii_cpu *host = &sim->host;
   wii_cpu *guest = sim->guest;
   bool ok;

   guest_from_mirror(sim);
   switch (host->pc) {
   case SIM_LOAD:
      ok = wii_recomp_load(guest, host->gpr[4], host->gpr[5],
                           host->gpr[6] != 0, host->gpr[7]);
      break;
   case SIM_STORE:
      ok = wii_recomp_store(guest, host->gpr[4], host->gpr[5], host->gpr[6]);
      break;
   case SIM_EXEC:
      ok = wii_recomp_execute(guest, host->gpr[4], host->gpr[5]);
      break;
   default:
      ok = wii_recomp_fp(guest, host->gpr[4], host->gpr[5], host->gpr[6]);
      break;
   }
   mirror_from_guest(sim);
   sim->helper_calls++;
   /* Volatile registers are clobbered by a real call; poison a few so
    * emitted code that relies on them fails here too. */
   for (unsigned r = 4; r <= 12; r++) {
      host->gpr[r] = 0xDEAD0000u | r;
   }
   host->gpr[0] = 0xDEAD0000u;
   host->ctr = 0xDEADC7A0u;
   host->gpr[3] = ok ? 1u : 0u;
   host->pc = host->lr;
   return true;
}

static bool
sim_run_block(recomp_sim *sim, const recomp_sim_entry *entry)
{
   wii_cpu *host = &sim->host;

   mirror_from_guest(sim);
   wii_cpu_init(host, &sim->memory, entry->code);
   host->gpr[1] = SIM_STACK;
   host->gpr[3] = SIM_MIRROR;
   host->lr = SIM_EXIT;

   for (unsigned steps = 0; host->pc != SIM_EXIT; steps++) {
      if (steps >= SIM_MAX_HOST_STEPS) {
         fprintf(stderr, "recomp sim: block %08X ran away (host pc %08X)\n",
                 entry->pc, host->pc);
         return false;
      }
      if (host->pc == SIM_LOAD || host->pc == SIM_STORE ||
          host->pc == SIM_EXEC || host->pc == SIM_FP) {
         sim_call_helper(sim);
         continue;
      }
      if (wii_cpu_step(host) != WII_HALT_NONE) {
         fprintf(stderr,
                 "recomp sim: host halted (%s) in block %08X at host pc %08X "
                 "instruction %08X\n",
                 wii_halt_reason_name(host->halt), entry->pc, host->pc,
                 host->last_instruction);
         return false;
      }
   }
   guest_from_mirror(sim);
   if (host->gpr[1] != SIM_STACK) {
      fprintf(stderr, "recomp sim: block %08X left r1=%08X\n", entry->pc,
              host->gpr[1]);
      return false;
   }
   return true;
}

bool
recomp_sim_step(recomp_sim *sim)
{
   wii_cpu *cpu = sim->guest;
   recomp_sim_entry *entry;
   bool found;

   if (sim->failed) {
      return false;
   }
   entry = sim_slot(sim, cpu->pc, &found);
   if (!entry) {
      fprintf(stderr, "recomp sim: block table full\n");
      sim->failed = true;
      return false;
   }
   if (!found) {
      entry = sim_compile(sim, entry, cpu->pc);
      if (sim->failed) {
         return false;
      }
   }
   if (entry->code == 0) {
      wii_cpu_step(cpu);
      sim->interp_steps++;
      return true;
   }

   if (cpu->tick) {
      cpu->tick(cpu->tick_ctx);
   }
   if (cpu->halt != WII_HALT_NONE) {
      return true;
   }
   if ((cpu->guest_mode && !cpu->in_irq && cpu->irq &&
        (cpu->msr & WII_MSR_EE) && wii_irq_pending(cpu->irq)) ||
       (cpu->guest_mode && cpu->dec_pending && (cpu->msr & WII_MSR_EE))) {
      wii_cpu_step(cpu);
      sim->interp_steps++;
      return true;
   }

   if (!sim_run_block(sim, entry)) {
      sim->failed = true;
      return false;
   }
   sim->blocks_run++;
   sim->native += entry->native;
   sim->helper += (uint32_t) (entry->instructions - entry->native);
   cpu->instructions += entry->instructions;
   cpu->tb += entry->instructions;
   if (cpu->guest_mode && cpu->dec > 0) {
      if (cpu->dec > entry->instructions) {
         cpu->dec -= entry->instructions;
      } else {
         cpu->dec = 0;
         cpu->dec_pending = true;
      }
   }
   return true;
}

void
recomp_sim_print(const recomp_sim *sim)
{
   const uint64_t total = sim->native + sim->helper + sim->interp_steps;

   printf("recomp sim: blocks=%llu compiled=%llu native=%llu (%.2f%%) "
          "helper=%llu interpreted=%llu helper_calls=%llu code_kb=%u%s\n",
          (unsigned long long) sim->blocks_run,
          (unsigned long long) sim->blocks_compiled,
          (unsigned long long) sim->native,
          total ? 100.0 * (double) sim->native / (double) total : 0.0,
          (unsigned long long) sim->helper,
          (unsigned long long) sim->interp_steps,
          (unsigned long long) sim->helper_calls,
          (unsigned) ((sim->code_next - SIM_CODE) / 1024u),
          sim->failed ? " FAILED" : "");
}
