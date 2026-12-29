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
#define SIM_COUNTERS 0x80020000u
#define SIM_COUNTERS_END 0x80080000u
#define SIM_STACK  0x80010000u
/* A value for the nonvolatile r30, which blocks must restore. */
#define SIM_SAVED  0x5AFE0030u
#define SIM_TABLE  0x80080000u
/* A negative low half, which the emitted lookup must allow for. */
#define SIM_JUMPS  0x80098000u
/* The guest's MEM1 and MEM2, one after the other. */
#define SIM_GUEST  WII_MEM2_BASE
#define SIM_CODE   0x80100000u
#define SIM_CODE_END 0x81700000u
#define SIM_MEM_SIZE 0x01800000u

/* A block runs at most a few thousand host instructions; far more means
 * the emitted code loops. */
#define SIM_MAX_HOST_STEPS 1000000u

static wii_recomp_ops k_sim_ops = { SIM_LOAD, SIM_STORE, SIM_EXEC,
                                          SIM_FP, SIM_TABLE,
                                          WII_RECOMP_NATIVE_FP |
                                          WII_RECOMP_NATIVE_PS,

                                          WII_RECOMP_OPT_ALL, SIM_JUMPS };

bool
recomp_sim_init(recomp_sim *sim, wii_cpu *guest)
{
   static uint32_t table[WII_RECOMP_RAM_ENTRIES];

   memset(sim, 0, sizeof(*sim));
   sim->guest = guest;
   /* WII_RECOMP_OPT=<bits> selects ::wii_recomp_ops.optimise. */
   const char *opt = getenv("WII_RECOMP_OPT");
   k_sim_ops.optimise = opt ? (uint32_t) strtoul(opt, NULL, 0)
                            : WII_RECOMP_OPT_ALL;
   sim->mem1 = calloc(1, SIM_MEM_SIZE);
   sim->mem2 = calloc(1, 0x10000);
   if (!sim->mem1 || !sim->mem2 ||
       !wii_memory_init(&sim->memory, sim->mem1, SIM_MEM_SIZE, sim->mem2,
                        0x10000)) {
      recomp_sim_free(sim);
      return false;
   }
   if (guest->memory->mem2 != guest->memory->mem1 + guest->memory->mem1_size) {
      fprintf(stderr, "recomp sim: guest memory is not one buffer\n");
      recomp_sim_free(sim);
      return false;
   }
   sim->memory.mem2 = guest->memory->mem1;
   sim->memory.mem2_size = guest->memory->mem1_size + guest->memory->mem2_size;
   wii_recomp_ram_table_init(table, guest->memory, SIM_GUEST,
                             SIM_GUEST + (uint32_t) guest->memory->mem1_size);
   for (uint32_t i = 0; i < WII_RECOMP_RAM_ENTRIES; i++) {
      (void) wii_mem_write(&sim->memory, SIM_TABLE + i * 4u, 4, table[i]);
   }
   for (uint32_t i = 0; i < WII_RECOMP_JUMP_SLOTS; i++) {
      (void) wii_mem_write(&sim->memory, SIM_JUMPS + i * 8u, 4,
                           WII_RECOMP_JUMP_EMPTY);
   }
   sim->code_next = SIM_CODE;
   sim->counter_next = SIM_COUNTERS;
   guest->code_map = &sim->code_map;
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
   offsetof(wii_cpu, recomp_budget), offsetof(wii_cpu, fpscr),
   offsetof(wii_cpu, msr),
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
mirror_put_double(recomp_sim *sim, size_t offset, double value)
{
   uint64_t bits;
   memcpy(&bits, &value, sizeof(bits));
   mirror_put(sim, offset, (uint32_t) (bits >> 32));
   mirror_put(sim, offset + 4u, (uint32_t) bits);
}

static double
mirror_get_double(recomp_sim *sim, size_t offset)
{
   const uint64_t bits = ((uint64_t) mirror_get(sim, offset) << 32) |
                         mirror_get(sim, offset + 4u);
   double value;
   memcpy(&value, &bits, sizeof(value));
   return value;
}

static void
mirror_from_guest(recomp_sim *sim)
{
   for (unsigned i = 0; i < 32; i++) {
      mirror_put_double(sim, offsetof(wii_cpu, fpr) + i * 8u, sim->guest->fpr[i]);
      mirror_put_double(sim, offsetof(wii_cpu, ps1) + i * 8u, sim->guest->ps1[i]);
      mirror_put(sim, offsetof(wii_cpu, gpr) + i * 4u, sim->guest->gpr[i]);
   }
   for (unsigned i = 0; i < 8; i++) { /* GQR0-7 */
      mirror_put(sim, offsetof(wii_cpu, spr_high) + i * 4u,
                 sim->guest->spr_high[i]);
   }
   for (size_t i = 0; i < WII_ARRAY_SIZE(k_sim_scalars); i++) {
      mirror_put(sim, k_sim_scalars[i], *sim_scalar(sim->guest, k_sim_scalars[i]));
   }
}

static void
guest_from_mirror(recomp_sim *sim)
{
   for (unsigned i = 0; i < 32; i++) {
      sim->guest->fpr[i] = mirror_get_double(sim, offsetof(wii_cpu, fpr) + i * 8u);
      sim->guest->ps1[i] = mirror_get_double(sim, offsetof(wii_cpu, ps1) + i * 8u);
      sim->guest->gpr[i] = mirror_get(sim, offsetof(wii_cpu, gpr) + i * 4u);
   }
   for (unsigned i = 0; i < 8; i++) {
      sim->guest->spr_high[i] =
         mirror_get(sim, offsetof(wii_cpu, spr_high) + i * 4u);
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
      if (!entry->compiled) {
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
         size_t capacity, uint32_t counter)
{
   for (unsigned attempt = 0; attempt < 3 && block->count > 0; attempt++) {
      wii_recomp_emitter_init(emitter, code, capacity);
      emitter->run_counter = counter;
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

static void
sim_link(recomp_sim *sim, uint32_t slot, const recomp_sim_entry *target)
{
   uint32_t word;

   if (wii_recomp_link_word(slot, target->chain, &word)) {
      (void) wii_mem_write(&sim->memory, slot, 4, word);
      sim->links++;
   }
}

static void
sim_drop_pending(recomp_sim *sim, uint32_t pc, const recomp_sim_entry *entry)
{
   for (unsigned i = 0; i < sim->pending_count;) {
      if (sim->pending[i].target == pc) {
         if (entry) {
            sim_link(sim, sim->pending[i].slot, entry);
         }
         sim->pending[i] = sim->pending[--sim->pending_count];
      } else {
         i++;
      }
   }
}

static recomp_sim_entry *
sim_compile(recomp_sim *sim, recomp_sim_entry *entry, uint32_t pc)
{
   static uint32_t code[WII_RECOMP_MAX_CODE_WORDS];
   wii_recomp_block block;
   wii_recomp_emitter emitter;

   memset(entry, 0, sizeof(*entry));
   entry->pc = pc;
   entry->compiled = true;
   if (sim->counter_next >= SIM_COUNTERS_END) {
      fprintf(stderr, "recomp sim: counter area full\n");
      sim->failed = true;
      return entry;
   }
   entry->counter = sim->counter_next;
   sim->counter_next += 4u;
   if (!wii_recomp_discover_cached(sim->guest, pc, &block) ||
       !sim_emit(&block, &emitter, code, WII_ARRAY_SIZE(code),
                 entry->counter)) {
      sim_drop_pending(sim, pc, NULL);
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
   entry->chain = entry->code + (uint32_t) emitter.chain_entry * 4u;
   entry->instructions = (uint16_t) block.count;
   entry->words = (uint16_t) emitter.count;
   entry->native = (uint16_t) emitter.native_count;
   sim->code_next += (uint32_t) ((emitter.count * 4u + 63u) & ~(size_t) 63u);
   sim->blocks_compiled++;

   for (unsigned i = 0; i < emitter.exit_count; i++) {
      const uint32_t slot = entry->code + (uint32_t) emitter.exits[i].index * 4u;
      const uint32_t target_pc = emitter.exits[i].target;
      bool found;
      const recomp_sim_entry *target = target_pc == pc
         ? entry : sim_slot(sim, target_pc, &found);

      if (target_pc == pc) {
         found = true;
      }
      if (target && found) {
         if (target->code) {
            sim_link(sim, slot, target);
         }
      } else if (sim->pending_count < RECOMP_SIM_PENDING) {
         sim->pending[sim->pending_count].target = target_pc;
         sim->pending[sim->pending_count].slot = slot;
         sim->pending_count++;
      }
   }
   sim_drop_pending(sim, pc, entry);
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
   host->gpr[30] = SIM_SAVED;
   host->lr = SIM_EXIT;
   for (unsigned r = 19; r < 30; r++) {
      host->gpr[r] = SIM_SAVED + r;
   }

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
      sim->host_steps++;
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
   for (unsigned r = 19; r < 30; r++) {
      if (host->gpr[r] != SIM_SAVED + r) {
         fprintf(stderr, "recomp sim: block %08X left r%u=%08X\n", entry->pc,
                 r, host->gpr[r]);
         return false;
      }
   }
   if (host->gpr[1] != SIM_STACK || host->gpr[30] != SIM_SAVED) {
      fprintf(stderr, "recomp sim: block %08X left r1=%08X r30=%08X\n",
              entry->pc, host->gpr[1], host->gpr[30]);
      return false;
   }
   return true;
}

/* As vm_recomp's compile and check_code: what a block was made from. */
static void
sim_note_source(recomp_sim *sim, recomp_sim_entry *entry)
{
   const unsigned span = entry->instructions + WII_CODE_MAP_LOOKAHEAD;

   entry->source = wii_recomp_code_hash(sim->guest, entry->pc, span);
   wii_code_map_add(&sim->code_map, entry->pc, span);
}

static void
sim_check_code(recomp_sim *sim)
{
   for (unsigned i = 0; i < RECOMP_SIM_HASH; i++) {
      const recomp_sim_entry *entry = &sim->entries[i];
      const unsigned span = entry->instructions + WII_CODE_MAP_LOOKAHEAD;

      if (entry->compiled && wii_code_map_is_stale(&sim->code_map, entry->pc, span) &&
          wii_recomp_code_hash(sim->guest, entry->pc, span) != entry->source) {
         /* Drop every block. New code goes after the old, so the counts
          * printed at the end cover the blocks since the last change. */
         memset(sim->entries, 0, sizeof(sim->entries));
         sim->pending_count = 0;
         for (uint32_t slot = 0; slot < WII_RECOMP_JUMP_SLOTS; slot++) {
            (void) wii_mem_write(&sim->memory, SIM_JUMPS + slot * 8u, 4,
                                 WII_RECOMP_JUMP_EMPTY);
         }
         wii_code_map_clear(&sim->code_map);
         sim->code_changes++;
         return;
      }
   }
   sim->code_map.stale = false;
}

bool
recomp_sim_step(recomp_sim *sim)
{
   wii_cpu *cpu = sim->guest;
   recomp_sim_entry *entry;
   bool found;
   int32_t budget;
   uint32_t executed;

   if (sim->failed) {
      return false;
   }
   if ((cpu->fpscr & WII_RECOMP_FPSCR_ENABLES) != 0) {
      /* Native arithmetic cannot trap; the Wii U build recompiles without. */
      wii_cpu_step(cpu);
      sim->interp_steps++;
      return true;
   }
   if (sim->code_map.stale) {
      sim_check_code(sim);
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
      sim_note_source(sim, entry);
   }
   if (entry->code == 0) {
      sim->interp_steps += wii_cpu_step_unblocked(cpu);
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

   budget = 1024; /* VM_RECOMP_CHAIN_BUDGET */
   if (wii_cpu_instructions_to_decrementer(cpu) < (uint32_t) budget) {
      budget = (int32_t) wii_cpu_instructions_to_decrementer(cpu);
   }
   cpu->recomp_budget = budget;
   {
      const uint32_t slot = SIM_JUMPS + wii_recomp_jump_slot(entry->pc) * 8u;

      (void) wii_mem_write(&sim->memory, slot, 4, entry->pc);
      (void) wii_mem_write(&sim->memory, slot + 4u, 4, entry->chain);
   }
   if (!sim_run_block(sim, entry)) {
      sim->failed = true;
      return false;
   }
   executed = (uint32_t) (budget - cpu->recomp_budget);
   sim->dispatches++;
   sim->block_instructions += executed;
   cpu->instructions += executed;
   wii_cpu_advance(cpu, executed);
   return true;
}

void
recomp_sim_print(const recomp_sim *sim)
{
   uint64_t native = 0;
   uint64_t helper = 0;
   uint64_t runs_total = 0;
   uint64_t total;
   uint64_t static_words = 0;
   uint64_t static_guest = 0;
   uint64_t weighted_words = 0;
   uint64_t weighted_guest = 0;

   for (unsigned i = 0; i < RECOMP_SIM_HASH; i++) {
      const recomp_sim_entry *entry = &sim->entries[i];
      uint32_t runs = 0;

      if (!entry->compiled || entry->code == 0) {
         continue;
      }
      (void) wii_mem_read((wii_memory *) &sim->memory, entry->counter, 4, &runs);
      native += (uint64_t) runs * entry->native;
      helper += (uint64_t) runs * (uint32_t) (entry->instructions - entry->native);
      runs_total += runs;
      static_words += entry->words;
      static_guest += entry->instructions;
      weighted_words += (uint64_t) runs * entry->words;
      weighted_guest += (uint64_t) runs * entry->instructions;
   }
   total = native + helper + sim->interp_steps;
   printf("recomp sim: dispatches=%llu block_runs=%llu chain=%.1f links=%llu "
          "compiled=%llu native=%llu (%.2f%%) helper=%llu interpreted=%llu "
          "helper_calls=%llu code_kb=%u code_changes=%llu%s\n",
          (unsigned long long) sim->dispatches,
          (unsigned long long) runs_total,
          sim->dispatches ? (double) runs_total / (double) sim->dispatches : 0.0,
          (unsigned long long) sim->links,
          (unsigned long long) sim->blocks_compiled,
          (unsigned long long) native,
          total ? 100.0 * (double) native / (double) total : 0.0,
          (unsigned long long) helper,
          (unsigned long long) sim->interp_steps,
          (unsigned long long) sim->helper_calls,
          (unsigned) ((sim->code_next - SIM_CODE) / 1024u),
          (unsigned long long) sim->code_changes,
          sim->failed ? " FAILED" : "");
   /* Host words emitted per guest instruction (all blocks, then weighted by
    * runs, as the console profile does) and host instructions executed per
    * guest instruction, helper bodies not counted. */
   printf("recomp sim host: words_per_guest=%.2f weighted=%.2f "
          "executed_per_guest=%.2f\n",
          static_guest ? (double) static_words / (double) static_guest : 0.0,
          weighted_guest ? (double) weighted_words / (double) weighted_guest
                         : 0.0,
          sim->block_instructions
             ? (double) sim->host_steps / (double) sim->block_instructions
             : 0.0);
}
