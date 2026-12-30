/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file recomp.c
 * @brief Guest basic-block discovery for the same-ISA recompiler.
 *
 * A word this file does not recognise ends the block instead of being
 * guessed at; the interpreter, which is the reference, executes it one step
 * at a time. Every recognised word can sit in a block: the emitter writes
 * the ones it knows natively and calls the interpreter for the rest.
 */

#include "wii/recomp.h"

#include "wii/cpu.h"

#include <string.h>

/** @brief Sign-extend the 16-bit field in the low half of @p value. */
static uint32_t
sign_extend16(uint32_t value)
{
   return (uint32_t) (int32_t) (int16_t) (value & 0xFFFFu);
}

/** @brief Sign-extend a 26-bit branch displacement (low two bits are zero). */
static uint32_t
sign_extend26(uint32_t value)
{
   value &= 0x03FFFFFCu;
   if ((value & 0x02000000u) != 0) {
      value |= 0xFC000000u;
   }
   return value;
}

/** @brief Classify an opcode-19 (XL/XO form) instruction. */
static wii_recomp_kind
classify_opcode19(uint32_t instruction)
{
   const unsigned xo = (instruction >> 1) & 0x3FFu;

   switch (xo) {
   case 16:    /* bclr */
   case 528:   /* bcctr */
      return WII_RECOMP_KIND_BRANCH;
   case 0:     /* mcrf */
   case 33:    /* crnor */
   case 129:   /* crandc */
   case 193:   /* crxor */
   case 225:   /* crnand */
   case 257:   /* crand */
   case 289:   /* creqv */
   case 417:   /* crorc */
   case 449:   /* cror */
      return WII_RECOMP_KIND_COMPARE;
   case 50:    /* rfi */
   case 150:   /* isync */
      return WII_RECOMP_KIND_SYSTEM;
   default:
      /* mcrxr, mtsr/mfsr aliases and the remaining system forms. */
      return WII_RECOMP_KIND_SYSTEM;
   }
}

/** @brief Classify an opcode-31 (X-form) instruction. */
static wii_recomp_kind
classify_opcode31(uint32_t instruction)
{
   const unsigned xo = (instruction >> 1) & 0x3FFu;

   switch (xo) {
   /* Integer arithmetic, logical, shifts and rotates. */
   case 8:     /* subfc */
   case 10:    /* addc */
   case 11:    /* mulhwu */
   case 24:    /* slw */
   case 26:    /* cntlzw */
   case 28:    /* and */
   case 40:    /* subf */
   case 60:    /* andc */
   case 75:    /* mulhw */
   case 104:   /* neg */
   case 124:   /* nor */
   case 136:   /* subfe */
   case 138:   /* adde */
   case 200:   /* subfze */
   case 202:   /* addze */
   case 232:   /* subfme */
   case 234:   /* addme */
   case 235:   /* mullw */
   case 266:   /* add */
   case 284:   /* eqv */
   case 316:   /* xor */
   case 412:   /* orc */
   case 444:   /* or */
   case 459:   /* divwu */
   case 476:   /* nand */
   case 491:   /* divw */
   case 536:   /* srw */
   case 792:   /* sraw */
   case 824:   /* srawi */
   case 922:   /* extsh */
   case 954:   /* extsb */
      return WII_RECOMP_KIND_INT;
   /* Compare and condition-register access. */
   case 0:     /* cmp */
   case 19:    /* mfcr */
   case 32:    /* cmpl */
   case 144:   /* mtcrf */
      return WII_RECOMP_KIND_COMPARE;
   /* Integer memory access, string moves and cache-block operations. */
   case 20:    /* lwarx */
   case 23:    /* lwzx */
   case 55:    /* lwzux */
   case 87:    /* lbzx */
   case 119:   /* lbzux */
   case 150:   /* stwcx. */
   case 151:   /* stwx */
   case 183:   /* stwux */
   case 215:   /* stbx */
   case 247:   /* stbux */
   case 279:   /* lhzx */
   case 311:   /* lhzux */
   case 343:   /* lhax */
   case 375:   /* lhaux */
   case 407:   /* sthx */
   case 439:   /* sthux */
   case 533:   /* lswx */
   case 534:   /* lwbrx */
   case 597:   /* lswi */
   case 661:   /* stswx */
   case 662:   /* stwbrx */
   case 725:   /* stswi */
   case 790:   /* lhbrx */
   case 918:   /* sthbrx */
   case 1014:  /* dcbz */
      return WII_RECOMP_KIND_MEMORY;
   /* Supervisor state, cache maintenance and ordering. */
   case 4:     /* tw */
   case 54:    /* dcbst */
   case 83:    /* mfmsr */
   case 86:    /* dcbf */
   case 146:   /* mtmsr */
   case 210:   /* mtsr */
   case 246:   /* dcbtst */
   case 278:   /* dcbt */
   case 339:   /* mfspr (mflr, mfctr, mftb, ...) */
   case 371:   /* mftb */
   case 467:   /* mtspr (mtlr, mtctr, ...) */
   case 470:   /* dcbi */
   case 595:   /* mfsr */
   case 598:   /* sync */
   case 854:   /* eieio */
   case 982:   /* icbi */
      return WII_RECOMP_KIND_SYSTEM;
   /* Floating-point indexed accesses; the integer slice never sees these. */
   case 535:   /* lfsx */
   case 567:   /* lfsux */
   case 599:   /* lfdx */
   case 631:   /* lfdux */
   case 663:   /* stfsx */
   case 695:   /* stfsux */
   case 727:   /* stfdx */
   case 759:   /* stfdux */
   case 983:   /* stfiwx */
      return WII_RECOMP_KIND_FLOAT;
   default:
      return WII_RECOMP_KIND_UNKNOWN;
   }
}

wii_recomp_kind
wii_recomp_classify(uint32_t instruction)
{
   const unsigned opcode = instruction >> 26;

   switch (opcode) {
   case 3:     /* twi */
   case 17:    /* sc */
      return WII_RECOMP_KIND_SYSTEM;
   case 4:     /* paired-single ALU and indexed quantized accesses */
      return WII_RECOMP_KIND_FLOAT;
   case 7:     /* mulli */
   case 8:     /* subfic */
   case 12:    /* addic */
   case 13:    /* addic. */
   case 14:    /* addi / li */
   case 15:    /* addis / lis */
   case 20:    /* rlwimi */
   case 21:    /* rlwinm */
   case 23:    /* rlwnm */
   case 24:    /* ori */
   case 25:    /* oris */
   case 26:    /* xori */
   case 27:    /* xoris */
   case 28:    /* andi. */
   case 29:    /* andis. */
      return WII_RECOMP_KIND_INT;
   case 10:    /* cmpli */
   case 11:    /* cmpi */
      return WII_RECOMP_KIND_COMPARE;
   case 16:    /* bc */
   case 18:    /* b */
      return WII_RECOMP_KIND_BRANCH;
   case 19:
      return classify_opcode19(instruction);
   case 31:
      return classify_opcode31(instruction);
   case 32:    /* lwz */
   case 33:    /* lwzu */
   case 34:    /* lbz */
   case 35:    /* lbzu */
   case 36:    /* stw */
   case 37:    /* stwu */
   case 38:    /* stb */
   case 39:    /* stbu */
   case 40:    /* lhz */
   case 41:    /* lhzu */
   case 42:    /* lha */
   case 43:    /* lhau */
   case 44:    /* sth */
   case 45:    /* sthu */
   case 46:    /* lmw */
   case 47:    /* stmw */
      return WII_RECOMP_KIND_MEMORY;
   case 48:    /* lfs */
   case 49:    /* lfsu */
   case 50:    /* lfd */
   case 51:    /* lfdu */
   case 52:    /* stfs */
   case 53:    /* stfsu */
   case 54:    /* stfd */
   case 55:    /* stfdu */
   case 56:    /* psq_l */
   case 57:    /* psq_lu */
   case 59:    /* single-precision floating point */
   case 60:    /* psq_st */
   case 61:    /* psq_stu */
   case 63:    /* double-precision floating point */
      return WII_RECOMP_KIND_FLOAT;
   default:
      return WII_RECOMP_KIND_UNKNOWN;
   }
}

bool
wii_recomp_branch_target(uint32_t instruction, uint32_t pc, uint32_t *target)
{
   const unsigned opcode = instruction >> 26;

   if (!target) {
      return false;
   }

   if (opcode == 18) {
      const uint32_t displacement = sign_extend26(instruction & 0x03FFFFFCu);
      *target = (instruction & 2u) ? displacement : pc + displacement;
      return true;
   }

   if (opcode == 16) {
      const uint32_t displacement = sign_extend16(instruction & 0xFFFCu);
      *target = (instruction & 2u) ? displacement : pc + displacement;
      return true;
   }

   return false;
}

/** @brief SPR number of an mfspr/mtspr word (the halves are swapped). */
static unsigned
spr_number(uint32_t instruction)
{
   return ((instruction >> 16) & 0x1Fu) | (((instruction >> 11) & 0x1Fu) << 5);
}

bool
wii_recomp_ends_block(uint32_t instruction)
{
   const unsigned opcode = instruction >> 26;

   if (opcode == 19) {
      /* isync only orders; rfi and the rest transfer control or state. */
      return ((instruction >> 1) & 0x3FFu) != 150u;
   }
   if (opcode != 31) {
      return true; /* sc, twi */
   }

   switch ((instruction >> 1) & 0x3FFu) {
   case 54:    /* dcbst */
   case 83:    /* mfmsr */
   case 86:    /* dcbf */
   case 246:   /* dcbtst */
   case 278:   /* dcbt */
   case 339:   /* mfspr */
   case 371:   /* mftb */
   case 470:   /* dcbi: there is no data cache to lose lines from */
   case 595:   /* mfsr */
   case 598:   /* sync */
   case 854:   /* eieio */
      return false;
   case 467: { /* mtspr */
      const unsigned spr = spr_number(instruction);
      /* XER, LR, CTR and the GQRs are plain registers to the interpreter;
       * DEC, HID, BATs, SRRs and the rest can change timing or translation. */
      return !(spr == 1u || spr == 8u || spr == 9u ||
               (spr >= 912u && spr <= 919u));
   }
   default:
      /* tw, mtmsr, mtsr, icbi. */
      return true;
   }
}

/** @brief End reason for a branch instruction that terminates a block. */
static wii_recomp_end
branch_end(uint32_t instruction)
{
   const unsigned opcode = instruction >> 26;

   if (opcode == 16) {
      return WII_RECOMP_END_CONDITIONAL;
   }
   if (opcode == 18) {
      return WII_RECOMP_END_BRANCH;
   }

   /* Opcode 19: bclr and bcctr. `blr` is bclr 20,0,0,0. */
   {
      const unsigned xo = (instruction >> 1) & 0x3FFu;
      const unsigned bo = (instruction >> 21) & 0x1Fu;
      const unsigned bh = (instruction >> 11) & 0x7u;

      if (xo == 16 && bo == 20 && bh == 0 && (instruction & 1u) == 0) {
         return WII_RECOMP_END_RETURN;
      }
   }
   return WII_RECOMP_END_INDIRECT;
}

/* Reads one instruction for discovery; false if there is none. */
typedef bool (*read_fn)(void *ctx, uint32_t pc, uint32_t *instruction);

static bool
read_memory(void *ctx, uint32_t pc, uint32_t *instruction)
{
   return wii_mem_read(ctx, pc, 4, instruction);
}

static bool
read_cpu(void *ctx, uint32_t pc, uint32_t *instruction)
{
   return wii_cpu_peek_instruction(ctx, pc, instruction);
}

static bool
discover(read_fn read, void *ctx, uint32_t pc, wii_recomp_block *block)
{
   unsigned count = 0;

   if (!block) {
      return false;
   }

   memset(block, 0, sizeof(*block));
   block->start_pc = pc;
   block->next_pc = pc;
   block->end = WII_RECOMP_END_NONE;

   if (!ctx) {
      block->end = WII_RECOMP_END_UNREADABLE;
      return false;
   }
   if ((pc & 3u) != 0) {
      block->end = WII_RECOMP_END_UNALIGNED;
      return false;
   }

   while (count < WII_RECOMP_MAX_BLOCK) {
      uint32_t instruction = 0;
      wii_recomp_kind kind;

      if (!read(ctx, pc + count * 4u, &instruction)) {
         block->end = WII_RECOMP_END_UNREADABLE;
         break;
      }

      if (instruction == 0x48000000u) { /* b . */
         block->end = WII_RECOMP_END_IDLE;
         break;
      }
      /* mtmsr; isync; b -12: libogc's idle thread napping (MSR[POW]). */
      if ((instruction & 0xFC1FFFFFu) == 0x7C000124u) {
         uint32_t after[2] = {0, 0};
         if (read(ctx, pc + count * 4u + 4u, &after[0]) &&
             read(ctx, pc + count * 4u + 8u, &after[1]) &&
             after[0] == 0x4C00012Cu && after[1] == 0x4BFFFFF4u) {
            block->end = WII_RECOMP_END_IDLE;
            break;
         }
      }
      /* A polling idle loop (wii_cpu_idle_poll_loop) starts here. */
      const unsigned op = instruction >> 26;
      if (op == 32u || op == 34u || op == 40u) {
         uint32_t loop[3] = {instruction, 0, 0};
         if (read(ctx, pc + count * 4u + 4u, &loop[1]) &&
             read(ctx, pc + count * 4u + 8u, &loop[2]) &&
             wii_cpu_idle_poll_loop(loop)) {
            block->end = WII_RECOMP_END_IDLE;
            break;
         }
      }
      kind = wii_recomp_classify(instruction);
      if (kind == WII_RECOMP_KIND_UNKNOWN) {
         block->end = WII_RECOMP_END_EXTERNAL;
         break;
      }

      block->words[count] = instruction;
      block->kinds[count] = (uint8_t) kind;
      count++;

      if (kind == WII_RECOMP_KIND_SYSTEM && wii_recomp_ends_block(instruction)) {
         block->end = WII_RECOMP_END_SYSTEM;
         break;
      }

      if (kind == WII_RECOMP_KIND_BRANCH) {
         uint32_t target = 0;

         block->end = branch_end(instruction);
         if (wii_recomp_branch_target(instruction, pc + (count - 1u) * 4u,
                                      &target)) {
            block->target = target;
            block->target_known = true;
         }
         break;
      }
   }

   block->count = count;
   block->next_pc = pc + count * 4u;
   if (block->end == WII_RECOMP_END_NONE) {
      block->end = WII_RECOMP_END_LIMIT;
   }
   return count > 0;
}

bool
wii_recomp_discover(wii_memory *memory, uint32_t pc, wii_recomp_block *block)
{
   return discover(read_memory, memory, pc, block);
}

bool
wii_recomp_discover_cached(wii_cpu *cpu, uint32_t pc, wii_recomp_block *block)
{
   if (!discover(read_cpu, cpu, pc, block)) {
      return false;
   }
   wii_cpu_cache_instructions(cpu, pc, block->count);
   return true;
}

uint32_t
wii_recomp_code_hash(const wii_cpu *cpu, uint32_t pc, unsigned count)
{
   uint32_t hash = 2166136261u; /* FNV-1a, a word at a time */
   for (unsigned i = 0; i < count; i++) {
      uint32_t word = 0;
      (void) wii_cpu_peek_instruction(cpu, pc + i * 4u, &word);
      hash = (hash ^ word) * 16777619u;
      hash ^= hash >> 15; /* the product alone never moves bits down */
   }
   return hash;
}

const char *
wii_recomp_end_name(wii_recomp_end end)
{
   switch (end) {
   case WII_RECOMP_END_NONE:
      return "none";
   case WII_RECOMP_END_LIMIT:
      return "limit";
   case WII_RECOMP_END_BRANCH:
      return "branch";
   case WII_RECOMP_END_CONDITIONAL:
      return "conditional";
   case WII_RECOMP_END_RETURN:
      return "return";
   case WII_RECOMP_END_INDIRECT:
      return "indirect";
   case WII_RECOMP_END_EXTERNAL:
      return "external";
   case WII_RECOMP_END_SYSTEM:
      return "system";
   case WII_RECOMP_END_UNREADABLE:
      return "unreadable";
   case WII_RECOMP_END_UNALIGNED:
      return "unaligned";
   case WII_RECOMP_END_IDLE:
      return "idle";
   default:
      return "unknown";
   }
}
