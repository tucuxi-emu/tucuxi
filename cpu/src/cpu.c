#include "wii/cpu.h"

#include <string.h>

#define SPR_LR  8u
#define SPR_CTR 9u

static uint32_t
sign_extend16(uint32_t value)
{
   return (uint32_t) (int32_t) (int16_t) (value & 0xFFFFu);
}

static uint32_t
sign_extend26(uint32_t value)
{
   value &= 0x03FFFFFCu;
   if (value & 0x02000000u) {
      value |= 0xFC000000u;
   }
   return value;
}

static uint32_t
rotate_left(uint32_t value, unsigned count)
{
   count &= 31u;
   if (count == 0) {
      return value;
   }
   return (value << count) | (value >> (32u - count));
}

/* Bits are numbered 0 (MSB) to 31 (LSB), as in the PowerPC manuals. */
static uint32_t
mask_mb_me(unsigned mb, unsigned me)
{
   uint32_t mask = 0;

   for (unsigned bit = 0; bit < 32; bit++) {
      const bool selected = (mb <= me) ? (bit >= mb && bit <= me)
                                       : (bit >= mb || bit <= me);
      if (selected) {
         mask |= 1u << (31u - bit);
      }
   }
   return mask;
}

static int
cr_get(const wii_cpu *cpu, unsigned bit)
{
   return (int) ((cpu->cr >> (31u - bit)) & 1u);
}

static void
cr_set_field(wii_cpu *cpu, unsigned field, uint32_t value)
{
   const unsigned shift = 28u - field * 4u;
   const uint32_t mask = 0xFu << shift;
   cpu->cr = (cpu->cr & ~mask) | ((value & 0xFu) << shift);
}

static void
cr_set0(wii_cpu *cpu, bool less, bool greater, bool equal)
{
   const uint32_t so = (cpu->xer >> 31) & 1u;
   const uint32_t value = (less ? 8u : 0u) | (greater ? 4u : 0u) |
                          (equal ? 2u : 0u) | so;
   cr_set_field(cpu, 0, value);
}

static void
set_xer_ca(wii_cpu *cpu, bool carry)
{
   const uint32_t mask = 1u << 29;
   if (carry) {
      cpu->xer |= mask;
   } else {
      cpu->xer &= ~mask;
   }
}

static uint32_t
effective_address(const wii_cpu *cpu, unsigned ra, uint32_t displacement)
{
   return (ra ? cpu->gpr[ra] : 0u) + displacement;
}

static bool
branch_condition(wii_cpu *cpu, unsigned bo, unsigned bi, bool *taken)
{
   switch (bo) {
   case 16: /* bdnz */
      cpu->ctr--;
      *taken = cpu->ctr != 0;
      return true;
   case 18: /* bdz */
      cpu->ctr--;
      *taken = cpu->ctr == 0;
      return true;
   case 12: /* beq / bt */
      *taken = cr_get(cpu, bi) != 0;
      return true;
   case 4: /* bne / bf */
      *taken = cr_get(cpu, bi) == 0;
      return true;
   case 20: /* unconditional */
      *taken = true;
      return true;
   default:
      return false;
   }
}

void
wii_cpu_init(wii_cpu *cpu, wii_memory *memory, uint32_t entry)
{
   memset(cpu, 0, sizeof(*cpu));
   cpu->memory = memory;
   cpu->pc = entry;
   cpu->halt = WII_HALT_NONE;
}

wii_halt_reason
wii_cpu_step(wii_cpu *cpu)
{
   uint32_t instruction;
   uint32_t next_pc;
   unsigned opcode;
   unsigned rd;
   unsigned ra;
   unsigned rb;
   uint32_t simm;
   uint32_t uimm;

   if (!cpu || !cpu->memory) {
      return WII_HALT_MEMORY_FAULT;
   }
   if (cpu->halt != WII_HALT_NONE) {
      return cpu->halt;
   }

   if (!wii_mem_read(cpu->memory, cpu->pc, 4, &instruction)) {
      cpu->halt = WII_HALT_MEMORY_FAULT;
      return cpu->halt;
   }

   cpu->last_instruction = instruction;
   cpu->instructions++;

   opcode = instruction >> 26;
   rd = (instruction >> 21) & 0x1F;
   ra = (instruction >> 16) & 0x1F;
   rb = (instruction >> 11) & 0x1F;
   simm = sign_extend16(instruction);
   uimm = instruction & 0xFFFFu;
   next_pc = cpu->pc + 4;

   switch (opcode) {
   case 14: /* addi / li */
      cpu->gpr[rd] = (ra ? cpu->gpr[ra] : 0u) + simm;
      break;

   case 15: /* addis / lis */
      cpu->gpr[rd] = (ra ? cpu->gpr[ra] : 0u) + (simm << 16);
      break;

   case 12: { /* addic */
      const uint64_t sum = (uint64_t) (ra ? cpu->gpr[ra] : 0u) +
                           (uint32_t) (int32_t) (int16_t) (instruction & 0xFFFFu);
      cpu->gpr[rd] = (uint32_t) sum;
      set_xer_ca(cpu, (sum >> 32) != 0);
      break;
   }

   case 7: /* mulli */
      cpu->gpr[rd] = (uint32_t) ((int32_t) cpu->gpr[ra] * (int32_t) simm);
      break;

   case 11: { /* cmpi / cmpwi */
      const unsigned crfd = (instruction >> 23) & 7;
      const int32_t a = (int32_t) cpu->gpr[ra];
      const int32_t b = (int32_t) (int16_t) (instruction & 0xFFFFu);
      cr_set_field(cpu, crfd,
                   ((a < b) ? 8u : 0u) | ((a > b) ? 4u : 0u) |
                   ((a == b) ? 2u : 0u) | ((cpu->xer >> 31) & 1u));
      break;
   }

   case 10: { /* cmpli / cmplwi */
      const unsigned crfd = (instruction >> 23) & 7;
      const uint32_t a = cpu->gpr[ra];
      const uint32_t b = instruction & 0xFFFFu;
      cr_set_field(cpu, crfd,
                   ((a < b) ? 8u : 0u) | ((a > b) ? 4u : 0u) |
                   ((a == b) ? 2u : 0u) | ((cpu->xer >> 31) & 1u));
      break;
   }

   case 24: /* ori */
      cpu->gpr[ra] = cpu->gpr[rd] | uimm;
      break;
   case 25: /* oris */
      cpu->gpr[ra] = cpu->gpr[rd] | (uimm << 16);
      break;
   case 26: /* xori */
      cpu->gpr[ra] = cpu->gpr[rd] ^ uimm;
      break;
   case 27: /* xoris */
      cpu->gpr[ra] = cpu->gpr[rd] ^ (uimm << 16);
      break;
   case 28: /* andi. */
      cpu->gpr[ra] = cpu->gpr[rd] & uimm;
      cr_set0(cpu, false, cpu->gpr[ra] != 0, cpu->gpr[ra] == 0);
      break;
   case 29: /* andis. */
      cpu->gpr[ra] = cpu->gpr[rd] & (uimm << 16);
      cr_set0(cpu, false, cpu->gpr[ra] != 0, cpu->gpr[ra] == 0);
      break;

   case 32: /* lwz */
   case 33: /* lwzu */
   case 34: /* lbz */
   case 35: /* lbzu */
   case 40: /* lhz */
   case 41: /* lhzu */
   case 42: /* lha */
   case 43: /* lhau */ {
      const uint32_t address = effective_address(cpu, ra, simm);
      const unsigned size = (opcode == 32 || opcode == 33) ? 4 :
                            (opcode == 34 || opcode == 35) ? 1 :
                            (opcode == 40 || opcode == 41) ? 2 : 2;
      uint32_t value;

      if (!wii_mem_read(cpu->memory, address, size, &value)) {
         cpu->halt = WII_HALT_MEMORY_FAULT;
         return cpu->halt;
      }
      if (size == 1) {
         value &= 0xFFu;
      } else if (size == 2 && (opcode == 42 || opcode == 43)) {
         value = (uint32_t) (int32_t) (int16_t) (value & 0xFFFFu);
      } else if (size == 2) {
         value &= 0xFFFFu;
      }
      cpu->gpr[rd] = value;
      if (opcode == 33 || opcode == 35 || opcode == 41 || opcode == 43) {
         cpu->gpr[ra] = address;
      }
      break;
   }

   case 36: /* stw */
   case 37: /* stwu */
   case 38: /* stb */
   case 39: /* stbu */
   case 44: /* sth */
   case 45: /* sthu */ {
      const uint32_t address = effective_address(cpu, ra, simm);
      const unsigned size = (opcode == 36 || opcode == 37) ? 4 :
                            (opcode == 38 || opcode == 39) ? 1 : 2;
      if (!wii_mem_write(cpu->memory, address, size, cpu->gpr[rd])) {
         cpu->halt = WII_HALT_MEMORY_FAULT;
         return cpu->halt;
      }
      if (opcode == 37 || opcode == 39 || opcode == 45) {
         cpu->gpr[ra] = address;
      }
      break;
   }

   case 46: { /* lmw */
      const uint32_t address = effective_address(cpu, ra, simm);
      for (unsigned i = rd; i < 32; i++) {
         uint32_t value;
         if (!wii_mem_read(cpu->memory, address + (i - rd) * 4, 4, &value)) {
            cpu->halt = WII_HALT_MEMORY_FAULT;
            return cpu->halt;
         }
         cpu->gpr[i] = value;
      }
      break;
   }

   case 47: { /* stmw */
      const uint32_t address = effective_address(cpu, ra, simm);
      for (unsigned i = rd; i < 32; i++) {
         if (!wii_mem_write(cpu->memory, address + (i - rd) * 4, 4, cpu->gpr[i])) {
            cpu->halt = WII_HALT_MEMORY_FAULT;
            return cpu->halt;
         }
      }
      break;
   }

   case 18: { /* b / bl */
      const uint32_t li = sign_extend26(instruction);
      const bool absolute = (instruction & 2u) != 0;
      const bool link = (instruction & 1u) != 0;
      if (link) {
         cpu->lr = next_pc;
      }
      cpu->pc = (absolute ? 0u : cpu->pc) + li;
      return cpu->halt;
   }

   case 16: { /* bc */
      const unsigned bo = (instruction >> 21) & 0x1F;
      const unsigned bi = (instruction >> 16) & 0x1F;
      const uint32_t bd = sign_extend16(instruction & 0xFFFCu);
      const bool absolute = (instruction & 2u) != 0;
      const bool link = (instruction & 1u) != 0;
      bool taken;

      if (!branch_condition(cpu, bo, bi, &taken)) {
         cpu->halt = WII_HALT_UNIMPLEMENTED;
         return cpu->halt;
      }
      if (link) {
         cpu->lr = next_pc;
      }
      if (taken) {
         next_pc = (absolute ? 0u : cpu->pc) + bd;
      }
      break;
   }

   case 17: /* sc */
      cpu->pc = next_pc;
      cpu->halt = WII_HALT_SC;
      return cpu->halt;

   case 19: { /* bclr / bcctr / mfcr / mtcrf */
      const unsigned xo = (instruction >> 1) & 0x3FFu;
      if (xo == 16 || xo == 528) { /* bclr / bcctr */
         const unsigned bo = (instruction >> 21) & 0x1F;
         const unsigned bi = (instruction >> 16) & 0x1F;
         const bool link = (instruction & 1u) != 0;
         bool taken;

         if (!branch_condition(cpu, bo, bi, &taken)) {
            cpu->halt = WII_HALT_UNIMPLEMENTED;
            return cpu->halt;
         }
         if (link) {
            cpu->lr = next_pc;
         }
         if (taken) {
            next_pc = (xo == 16) ? cpu->lr : cpu->ctr;
         }
         break;
      }
      if (xo == 19) { /* mfcr */
         cpu->gpr[rd] = cpu->cr;
         break;
      }
      cpu->halt = WII_HALT_UNIMPLEMENTED;
      return cpu->halt;
   }

   case 20: { /* rlwimi */
      const unsigned sh = (instruction >> 11) & 0x1F;
      const unsigned mb = (instruction >> 6) & 0x1F;
      const unsigned me = (instruction >> 1) & 0x1F;
      const uint32_t mask = mask_mb_me(mb, me);
      const uint32_t rotated = rotate_left(cpu->gpr[rd], sh);
      cpu->gpr[ra] = (cpu->gpr[ra] & ~mask) | (rotated & mask);
      break;
   }

   case 21: { /* rlwinm */
      const unsigned sh = (instruction >> 11) & 0x1F;
      const unsigned mb = (instruction >> 6) & 0x1F;
      const unsigned me = (instruction >> 1) & 0x1F;
      const uint32_t mask = mask_mb_me(mb, me);
      uint32_t value = rotate_left(cpu->gpr[rd], sh) & mask;
      if (instruction & 1u) {
         cr_set0(cpu, (int32_t) value < 0, value != 0, value == 0);
      }
      cpu->gpr[ra] = value;
      break;
   }

   case 23: { /* rlwnm */
      const unsigned mb = (instruction >> 6) & 0x1F;
      const unsigned me = (instruction >> 1) & 0x1F;
      const uint32_t mask = mask_mb_me(mb, me);
      uint32_t value = rotate_left(cpu->gpr[rd], cpu->gpr[rb]) & mask;
      if (instruction & 1u) {
         cr_set0(cpu, (int32_t) value < 0, value != 0, value == 0);
      }
      cpu->gpr[ra] = value;
      break;
   }

   case 31: { /* extended opcodes */
      const unsigned xo = (instruction >> 1) & 0x3FFu;
      switch (xo) {
      case 0: { /* cmp */
         const unsigned crfd = (instruction >> 23) & 7;
         const int32_t a = (int32_t) cpu->gpr[ra];
         const int32_t b = (int32_t) cpu->gpr[rb];
         cr_set_field(cpu, crfd,
                      ((a < b) ? 8u : 0u) | ((a > b) ? 4u : 0u) |
                      ((a == b) ? 2u : 0u) | ((cpu->xer >> 31) & 1u));
         break;
      }
      case 32: { /* cmpl */
         const unsigned crfd = (instruction >> 23) & 7;
         const uint32_t a = cpu->gpr[ra];
         const uint32_t b = cpu->gpr[rb];
         cr_set_field(cpu, crfd,
                      ((a < b) ? 8u : 0u) | ((a > b) ? 4u : 0u) |
                      ((a == b) ? 2u : 0u) | ((cpu->xer >> 31) & 1u));
         break;
      }
      case 4: /* tw */
         cpu->halt = WII_HALT_TRAP;
         return cpu->halt;

      case 10: { /* addc */
         const uint64_t sum = (uint64_t) cpu->gpr[ra] + cpu->gpr[rb];
         cpu->gpr[rd] = (uint32_t) sum;
         set_xer_ca(cpu, (sum >> 32) != 0);
         break;
      }
      case 40: /* subf */
         cpu->gpr[rd] = cpu->gpr[rb] - cpu->gpr[ra];
         break;
      case 104: /* neg */
         cpu->gpr[rd] = 0u - cpu->gpr[ra];
         break;
      case 235: /* mullw */
         cpu->gpr[rd] = (uint32_t) ((int32_t) cpu->gpr[ra] *
                                    (int32_t) cpu->gpr[rb]);
         break;
      case 491: /* divw */
         if (cpu->gpr[rb] == 0) {
            cpu->halt = WII_HALT_INVALID_INSTRUCTION;
            return cpu->halt;
         }
         cpu->gpr[rd] = (uint32_t) ((int32_t) cpu->gpr[ra] /
                                    (int32_t) cpu->gpr[rb]);
         break;
      case 266: /* add */
         cpu->gpr[rd] = cpu->gpr[ra] + cpu->gpr[rb];
         break;
      case 28: /* and */
         cpu->gpr[ra] = cpu->gpr[rd] & cpu->gpr[rb];
         break;
      case 60: /* andc */
         cpu->gpr[ra] = cpu->gpr[rd] & ~cpu->gpr[rb];
         break;
      case 444: /* or */
         cpu->gpr[ra] = cpu->gpr[rd] | cpu->gpr[rb];
         break;
      case 316: /* xor */
         cpu->gpr[ra] = cpu->gpr[rd] ^ cpu->gpr[rb];
         break;
      case 124: /* nor */
         cpu->gpr[ra] = ~(cpu->gpr[rd] | cpu->gpr[rb]);
         break;
      case 24: /* slw */
         cpu->gpr[ra] = cpu->gpr[rd] << (cpu->gpr[rb] & 0x1Fu);
         break;
      case 536: /* srw */
         cpu->gpr[ra] = cpu->gpr[rd] >> (cpu->gpr[rb] & 0x1Fu);
         break;
      case 792: /* sraw */
         cpu->gpr[ra] = (uint32_t) ((int32_t) cpu->gpr[rd] >>
                                    (cpu->gpr[rb] & 0x1Fu));
         break;
      case 824: { /* srawi */
         const unsigned sh = (instruction >> 11) & 0x1F;
         cpu->gpr[ra] = (uint32_t) ((int32_t) cpu->gpr[rd] >> sh);
         break;
      }
      case 339: { /* mfspr */
         unsigned spr = ((instruction >> 11) & 0x1F) << 5;
         spr |= (instruction >> 16) & 0x1F;
         if (spr == SPR_LR) {
            cpu->gpr[rd] = cpu->lr;
         } else if (spr == SPR_CTR) {
            cpu->gpr[rd] = cpu->ctr;
         } else {
            cpu->halt = WII_HALT_UNIMPLEMENTED;
            return cpu->halt;
         }
         break;
      }
      case 467: { /* mtspr */
         unsigned spr = ((instruction >> 11) & 0x1F) << 5;
         spr |= (instruction >> 16) & 0x1F;
         if (spr == SPR_LR) {
            cpu->lr = cpu->gpr[rd];
         } else if (spr == SPR_CTR) {
            cpu->ctr = cpu->gpr[rd];
         } else {
            cpu->halt = WII_HALT_UNIMPLEMENTED;
            return cpu->halt;
         }
         break;
      }
      case 86:  /* dcbf */
      case 470: /* dcbi */
      case 598: /* sync */
      case 854: /* eieio */
         break;
      default:
         cpu->halt = WII_HALT_UNIMPLEMENTED;
         return cpu->halt;
      }
      break;
   }

   default:
      cpu->halt = WII_HALT_UNIMPLEMENTED;
      return cpu->halt;
   }

   cpu->pc = next_pc;
   return cpu->halt;
}

wii_halt_reason
wii_cpu_run(wii_cpu *cpu, uint64_t max_steps)
{
   uint64_t executed = 0;

   while (cpu->halt == WII_HALT_NONE) {
      if (executed >= max_steps) {
         cpu->halt = WII_HALT_STEP_LIMIT;
         break;
      }
      wii_cpu_step(cpu);
      executed++;
   }
   return cpu->halt;
}

const char *
wii_halt_reason_name(wii_halt_reason reason)
{
   switch (reason) {
   case WII_HALT_NONE:
      return "running";
   case WII_HALT_SC:
      return "sc";
   case WII_HALT_TRAP:
      return "trap";
   case WII_HALT_UNIMPLEMENTED:
      return "unimplemented";
   case WII_HALT_MEMORY_FAULT:
      return "memory-fault";
   case WII_HALT_STEP_LIMIT:
      return "step-limit";
   case WII_HALT_INVALID_INSTRUCTION:
      return "invalid-instruction";
   }
   return "unknown";
}
