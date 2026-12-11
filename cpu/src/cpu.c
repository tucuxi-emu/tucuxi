#include "wii/cpu.h"

#include <string.h>

#define SPR_LR  8u
#define SPR_CTR 9u

/* PowerPC exception vectors begin at 0x80000000; the first entry (reset)
 * starts at offset 0x100. */
#define WII_VECTOR_BASE 0x80000000u

#define VECTOR_DSI         0x300u
#define VECTOR_ISI         0x400u
#define VECTOR_EXTERNAL    0x500u
#define VECTOR_ALIGNMENT   0x600u
#define VECTOR_PROGRAM     0x700u
#define VECTOR_FP          0x800u
#define VECTOR_DECREMENTER 0x900u
#define VECTOR_SYSCALL     0xC00u

#define SPR_DSISR 18u
#define SPR_DAR   19u
#define SPR_DEC   22u
#define SPR_SRR0  26u
#define SPR_SRR1  27u
#define SPR_TBL   268u
#define SPR_TBU   269u
#define SPR_TBL_WRITE 284u
#define SPR_TBU_WRITE 285u
#define SPR_PVR   287u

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
cr_set_bit(wii_cpu *cpu, unsigned bit, bool value)
{
   const uint32_t mask = 1u << (31u - bit);
   if (value) {
      cpu->cr |= mask;
   } else {
      cpu->cr &= ~mask;
   }
}

static void
cr_set_field(wii_cpu *cpu, unsigned field, uint32_t value)
{
   const unsigned shift = 28u - field * 4u;
   const uint32_t mask = 0xFu << shift;
   cpu->cr = (cpu->cr & ~mask) | ((value & 0xFu) << shift);
}

static void
cr_set0(wii_cpu *cpu, uint32_t result)
{
   const int32_t signed_result = (int32_t) result;
   const uint32_t so = (cpu->xer >> 31) & 1u;
   const uint32_t value = ((signed_result < 0) ? 8u : 0u) |
                          ((signed_result > 0) ? 4u : 0u) |
                          ((signed_result == 0) ? 2u : 0u) | so;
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

static uint32_t
arithmetic_shift_right(wii_cpu *cpu, uint32_t value, unsigned shift)
{
   const bool negative = (value & 0x80000000u) != 0;
   uint32_t result;
   bool discarded_one;

   if (shift >= 32) {
      result = negative ? UINT32_MAX : 0u;
      discarded_one = negative;
   } else {
      result = value >> shift;
      if (negative && shift != 0) {
         result |= UINT32_MAX << (32u - shift);
      }
      discarded_one = negative && (value & ((1u << shift) - 1u)) != 0;
   }

   set_xer_ca(cpu, discarded_one);
   return result;
}

static void
enter_exception(wii_cpu *cpu, uint32_t vector, uint32_t srr0, uint32_t srr1)
{
   if (cpu->exception_count == 0) {
      cpu->first_exception_pc = srr0;
      cpu->first_exception_vector = vector;
   }
   cpu->exception_count++;
   cpu->srr0 = srr0;
   cpu->srr1 = srr1;
   cpu->msr &= ~(WII_MSR_EE | WII_MSR_RI);
   cpu->pc = WII_VECTOR_BASE + vector;
}

static void
raise_dsi(wii_cpu *cpu, uint32_t address, bool store, uint32_t pc)
{
   cpu->dar = address;
   cpu->dsisr = WII_DSISR_NOT_FOUND | (store ? WII_DSISR_STORE : 0u);
   enter_exception(cpu, VECTOR_DSI, pc, cpu->msr);
}

static bool
cpu_mem_read(wii_cpu *cpu, uint32_t address, unsigned size, uint32_t *value)
{
   if (wii_mem_read(cpu->memory, address, size, value)) {
      return true;
   }

   if (cpu->guest_mode) {
      raise_dsi(cpu, address, false, cpu->pc);
      return false;
   }

   cpu->halt = WII_HALT_MEMORY_FAULT;
   return false;
}

static bool
cpu_mem_write(wii_cpu *cpu, uint32_t address, unsigned size, uint32_t value)
{
   if (wii_mem_write(cpu->memory, address, size, value)) {
      return true;
   }

   if (cpu->guest_mode) {
      raise_dsi(cpu, address, true, cpu->pc);
      return false;
   }

   cpu->halt = WII_HALT_MEMORY_FAULT;
   return false;
}

static bool
cpu_mem_read64(wii_cpu *cpu, uint32_t address, uint64_t *value)
{
   uint32_t high;
   uint32_t low;
   if (!cpu_mem_read(cpu, address, 4, &high) ||
       !cpu_mem_read(cpu, address + 4u, 4, &low)) {
      return false;
   }
   *value = ((uint64_t) high << 32) | low;
   return true;
}

static bool
cpu_mem_write64(wii_cpu *cpu, uint32_t address, uint64_t value)
{
   return cpu_mem_write(cpu, address, 4, (uint32_t) (value >> 32)) &&
          cpu_mem_write(cpu, address + 4u, 4, (uint32_t) value);
}

static wii_halt_reason
unsupported(wii_cpu *cpu)
{
   if (cpu->guest_mode) {
      enter_exception(cpu, VECTOR_PROGRAM, cpu->pc, cpu->msr);
      return cpu->halt;
   }

   cpu->halt = WII_HALT_UNIMPLEMENTED;
   return cpu->halt;
}

static uint32_t *
high_spr_slot(wii_cpu *cpu, unsigned spr)
{
   if (spr >= 0x390u && spr <= 0x3BFu) {
      return &cpu->spr_high[spr - 0x390u];
   }
   if (spr >= 0x3F0u && spr <= 0x3FFu) {
      return &cpu->spr_high[0x30u + (spr - 0x3F0u)];
   }
   return NULL;
}

static uint32_t *
bat_slot(wii_cpu *cpu, unsigned spr)
{
   if (spr >= 0x210u && spr <= 0x217u) {
      const unsigned index = spr - 0x210u;
      return &cpu->ibat[index / 2][index % 2];
   }
   if (spr >= 0x230u && spr <= 0x237u) {
      const unsigned index = spr - 0x230u;
      return &cpu->ibat[4 + index / 2][index % 2];
   }
   if (spr >= 0x218u && spr <= 0x21Fu) {
      const unsigned index = spr - 0x218u;
      return &cpu->dbat[index / 2][index % 2];
   }
   if (spr >= 0x238u && spr <= 0x23Fu) {
      const unsigned index = spr - 0x238u;
      return &cpu->dbat[4 + index / 2][index % 2];
   }
   return NULL;
}

static bool
branch_condition(wii_cpu *cpu, unsigned bo, unsigned bi, bool *taken)
{
   /* Bit 0 is the branch-prediction hint, not part of the condition. */
   bo &= ~1u;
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
   cpu->sc_halts = true;
}

void
wii_cpu_set_guest_mode(wii_cpu *cpu, bool guest)
{
   if (cpu) {
      cpu->guest_mode = guest;
      cpu->sc_halts = !guest;
   }
}

void
wii_cpu_set_sc_halt(wii_cpu *cpu, bool halt)
{
   if (cpu) {
      cpu->sc_halts = halt;
   }
}

void
wii_cpu_attach_irq(wii_cpu *cpu, wii_irq *irq)
{
   if (cpu) {
      cpu->irq = irq;
   }
}

void
wii_cpu_set_tick(wii_cpu *cpu, void (*tick)(void *ctx), void *ctx)
{
   if (cpu) {
      cpu->tick = tick;
      cpu->tick_ctx = ctx;
   }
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

   if (cpu->tick) {
      cpu->tick(cpu->tick_ctx);
   }

   if (cpu->guest_mode && !cpu->in_irq && cpu->irq &&
       (cpu->msr & WII_MSR_EE) && wii_irq_pending(cpu->irq)) {
      cpu->in_irq = true;
      enter_exception(cpu, VECTOR_EXTERNAL, cpu->pc, cpu->msr);
      return cpu->halt;
   }

   cpu->tb++;

   if (cpu->guest_mode) {
      if (cpu->dec > 0) {
         cpu->dec--;
         if (cpu->dec == 0) {
            cpu->dec_pending = true;
         }
      }
      if (cpu->dec_pending && (cpu->msr & WII_MSR_EE)) {
         cpu->dec_pending = false;
         enter_exception(cpu, VECTOR_DECREMENTER, cpu->pc, cpu->msr);
         return cpu->halt;
      }
   }

   if (!wii_mem_read(cpu->memory, cpu->pc, 4, &instruction)) {
      if (cpu->guest_mode) {
         enter_exception(cpu, VECTOR_ISI, cpu->pc, cpu->msr);
         return cpu->halt;
      }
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

   case 13: { /* addic. */
      const uint64_t sum = (uint64_t) cpu->gpr[ra] +
                           (uint32_t) (int32_t) (int16_t) (instruction & 0xFFFFu);
      cpu->gpr[rd] = (uint32_t) sum;
      set_xer_ca(cpu, (sum >> 32) != 0);
      cr_set0(cpu, cpu->gpr[rd]);
      break;
   }

   case 8: { /* subfic */
      const uint64_t sum = (uint64_t) (uint32_t) (int32_t) (int16_t) (instruction & 0xFFFFu) +
                           (uint32_t) ~cpu->gpr[ra] + 1u;
      cpu->gpr[rd] = (uint32_t) sum;
      set_xer_ca(cpu, (sum >> 32) != 0);
      break;
   }

   case 7: /* mulli */
      cpu->gpr[rd] = cpu->gpr[ra] * simm;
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
      cr_set0(cpu, cpu->gpr[ra]);
      break;
   case 29: /* andis. */
      cpu->gpr[ra] = cpu->gpr[rd] & (uimm << 16);
      cr_set0(cpu, cpu->gpr[ra]);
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

      if (!cpu_mem_read(cpu, address, size, &value)) {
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
      if (!cpu_mem_write(cpu, address, size, cpu->gpr[rd])) {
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
         if (!cpu_mem_read(cpu, address + (i - rd) * 4, 4, &value)) {
            return cpu->halt;
         }
         cpu->gpr[i] = value;
      }
      break;
   }

   case 47: { /* stmw */
      const uint32_t address = effective_address(cpu, ra, simm);
      for (unsigned i = rd; i < 32; i++) {
         if (!cpu_mem_write(cpu, address + (i - rd) * 4, 4, cpu->gpr[i])) {
            return cpu->halt;
         }
      }
      break;
   }

   case 48: { /* lfs */
      const uint32_t address = effective_address(cpu, ra, simm);
      uint32_t bits = 0;
      if (!cpu_mem_read(cpu, address, 4, &bits)) {
         return cpu->halt;
      }
      float value;
      memcpy(&value, &bits, sizeof(value));
      cpu->fpr[rd] = (double) value;
      break;
   }

   case 50: { /* lfd */
      const uint32_t address = effective_address(cpu, ra, simm);
      uint64_t bits = 0;
      if (!cpu_mem_read64(cpu, address, &bits)) {
         return cpu->halt;
      }
      memcpy(&cpu->fpr[rd], &bits, sizeof(bits));
      break;
   }

   case 52: { /* stfs */
      const uint32_t address = effective_address(cpu, ra, simm);
      const float value = (float) cpu->fpr[rd];
      uint32_t bits = 0;
      memcpy(&bits, &value, sizeof(bits));
      if (!cpu_mem_write(cpu, address, 4, bits)) {
         return cpu->halt;
      }
      break;
   }

   case 54: { /* stfd */
      const uint32_t address = effective_address(cpu, ra, simm);
      uint64_t bits = 0;
      memcpy(&bits, &cpu->fpr[rd], sizeof(bits));
      if (!cpu_mem_write64(cpu, address, bits)) {
         return cpu->halt;
      }
      break;
   }

   case 63: { /* FPU control */
      const unsigned xo = (instruction >> 1) & 0x3FFu;
      if (xo == 711) { /* mtfsf */
         uint64_t raw = 0;
         memcpy(&raw, &cpu->fpr[(instruction >> 11) & 0x1Fu], sizeof(raw));
         const uint32_t value = (uint32_t) raw;
         const unsigned field_mask = (instruction >> 17) & 0xFFu;
         for (unsigned field = 0; field < 8; field++) {
            if (field_mask & (0x80u >> field)) {
               const unsigned shift = 28u - field * 4u;
               const uint32_t mask = 0xFu << shift;
               cpu->fpscr = (cpu->fpscr & ~mask) | (value & mask);
            }
         }
      } else if (xo == 38) { /* mtfsb1 */
         /* Control-bit updates are not modelled yet. */
      } else if (xo == 583) { /* mffs */
         /* mffs transfers raw FPSCR bits into the low word; it is not a
          * floating-point numeric conversion. The high word is zero. */
         const uint64_t raw = cpu->fpscr;
         memcpy(&cpu->fpr[rd], &raw, sizeof(raw));
      } else {
         return unsupported(cpu);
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
         return unsupported(cpu);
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
      if (cpu->guest_mode && !cpu->sc_halts) {
         enter_exception(cpu, VECTOR_SYSCALL, next_pc, cpu->msr);
         return cpu->halt;
      }
      cpu->pc = next_pc;
      cpu->halt = WII_HALT_SC;
      return cpu->halt;

   case 19: { /* bclr / bcctr / mfcr / mtcrf */
      const unsigned xo = (instruction >> 1) & 0x3FFu;
      if (xo == 33 || xo == 129 || xo == 193 || xo == 225 ||
          xo == 257 || xo == 289 || xo == 417 || xo == 449) {
         /* crnor/crandc/crxor/crnand/crand/creqv/corc/cror */
         const unsigned crb_d = (instruction >> 21) & 0x1Fu;
         const unsigned crb_a = (instruction >> 16) & 0x1Fu;
         const unsigned crb_b = (instruction >> 11) & 0x1Fu;
         const unsigned a = (unsigned) cr_get(cpu, crb_a);
         const unsigned b = (unsigned) cr_get(cpu, crb_b);
         unsigned result;
         switch (xo) {
         case 33:  result = !(a | b); break;
         case 129: result = a & !b; break;
         case 193: result = a ^ b; break;
         case 225: result = !(a & b); break;
         case 257: result = a & b; break;
         case 289: result = !(a ^ b); break;
         case 417: result = a | !b; break;
         default:  result = a | b; break;
         }
         cr_set_bit(cpu, crb_d, result != 0);
         break;
      }
      if (xo == 16 || xo == 528) { /* bclr / bcctr */
         const unsigned bo = (instruction >> 21) & 0x1F;
         const unsigned bi = (instruction >> 16) & 0x1F;
         const bool link = (instruction & 1u) != 0;
         bool taken;

         if (!branch_condition(cpu, bo, bi, &taken)) {
            return unsupported(cpu);
         }
         const uint32_t target = (xo == 16) ? cpu->lr : cpu->ctr;
         if (link) {
            cpu->lr = next_pc;
         }
         if (taken) {
            next_pc = target & ~3u;
         }
         break;
      }
      if (xo == 19) { /* mfcr */
         cpu->gpr[rd] = cpu->cr;
         break;
      }
      if (xo == 33 || xo == 129 || xo == 193 || xo == 225 ||
          xo == 257 || xo == 289 || xo == 417 || xo == 449) {
         break;
      }
      if (xo == 150) { /* isync */
         break;
      }
      if (xo == 50) { /* rfi */
         cpu->pc = cpu->srr0;
         cpu->msr = cpu->srr1;
         cpu->in_irq = false;
         return cpu->halt;
      }
      return unsupported(cpu);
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
         cr_set0(cpu, value);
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
         cr_set0(cpu, value);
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
      case 20: { /* lwarx */
         const uint32_t address = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
         uint32_t value;
         if (!cpu_mem_read(cpu, address, 4, &value)) {
            return cpu->halt;
         }
         cpu->gpr[rd] = value;
         cpu->reservation = true;
         cpu->reservation_address = address;
         break;
      }
      case 150: { /* stwcx. */
         const uint32_t address = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
         const bool stored = cpu->reservation && cpu->reservation_address == address;
         cpu->reservation = false;
         if (stored && !cpu_mem_write(cpu, address, 4, cpu->gpr[rd])) {
            return cpu->halt;
         }
         cr_set_field(cpu, 0, (stored ? 0x2u : 0u) | ((cpu->xer >> 31) & 1u));
         break;
      }
      case 19: /* mfcr */
         cpu->gpr[rd] = cpu->cr;
         break;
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
         if (cpu->guest_mode) {
            enter_exception(cpu, VECTOR_PROGRAM, cpu->pc, cpu->msr);
            return cpu->halt;
         }
         cpu->halt = WII_HALT_TRAP;
         return cpu->halt;

      case 8: { /* subfc */
         const uint64_t sum = (uint64_t) cpu->gpr[rb] +
                              (uint32_t) ~cpu->gpr[ra] + 1u;
         cpu->gpr[rd] = (uint32_t) sum;
         set_xer_ca(cpu, (sum >> 32) != 0);
         break;
      }
      case 10: { /* addc */
         const uint64_t sum = (uint64_t) cpu->gpr[ra] + cpu->gpr[rb];
         cpu->gpr[rd] = (uint32_t) sum;
         set_xer_ca(cpu, (sum >> 32) != 0);
         break;
      }
      case 138: { /* adde */
         const uint64_t sum = (uint64_t) cpu->gpr[ra] + cpu->gpr[rb] +
                              ((cpu->xer >> 29) & 1u);
         cpu->gpr[rd] = (uint32_t) sum;
         set_xer_ca(cpu, (sum >> 32) != 0);
         break;
      }
      case 40: /* subf */
         cpu->gpr[rd] = cpu->gpr[rb] - cpu->gpr[ra];
         break;
      case 136: { /* subfe */
         const uint64_t sum = (uint64_t) cpu->gpr[rb] +
                              (uint32_t) ~cpu->gpr[ra] +
                              ((cpu->xer >> 29) & 1u);
         cpu->gpr[rd] = (uint32_t) sum;
         set_xer_ca(cpu, (sum >> 32) != 0);
         break;
      }
      case 104: /* neg */
         cpu->gpr[rd] = 0u - cpu->gpr[ra];
         break;
      case 235: /* mullw */
         cpu->gpr[rd] = cpu->gpr[ra] * cpu->gpr[rb];
         break;
      case 11: { /* mulhwu */
         const uint64_t product = (uint64_t) cpu->gpr[ra] * cpu->gpr[rb];
         cpu->gpr[rd] = (uint32_t) (product >> 32);
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[rd]);
         break;
      }
      case 75: { /* mulhw */
         const int64_t product = (int64_t) (int32_t) cpu->gpr[ra] *
                                 (int32_t) cpu->gpr[rb];
         cpu->gpr[rd] = (uint32_t) ((uint64_t) product >> 32);
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[rd]);
         break;
      }
      case 26: { /* cntlzw */
         uint32_t value = cpu->gpr[rd];
         uint32_t count = 0;
         while (count < 32u && !(value & 0x80000000u)) {
            value <<= 1;
            count++;
         }
         cpu->gpr[ra] = count;
         if (instruction & 1u) cr_set0(cpu, count);
         break;
      }
      case 23: { /* lwzx */
         const uint32_t address = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
         uint32_t value;
         if (!cpu_mem_read(cpu, address, 4, &value)) {
            return cpu->halt;
         }
         cpu->gpr[rd] = value;
         break;
      }
      case 87: { /* lbzx */
         const uint32_t address = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
         uint32_t value;
         if (!cpu_mem_read(cpu, address, 1, &value)) {
            return cpu->halt;
         }
         cpu->gpr[rd] = value;
         break;
      }
      case 279: { /* lhzx */
         const uint32_t address = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
         uint32_t value;
         if (!cpu_mem_read(cpu, address, 2, &value)) {
            return cpu->halt;
         }
         cpu->gpr[rd] = value;
         break;
      }
      case 343: { /* lhax */
         const uint32_t address = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
         uint32_t value;
         if (!cpu_mem_read(cpu, address, 2, &value)) {
            return cpu->halt;
         }
         cpu->gpr[rd] = (uint32_t) (int32_t) (int16_t) value;
         break;
      }
      case 151: { /* stwx */
         const uint32_t address = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
         if (!cpu_mem_write(cpu, address, 4, cpu->gpr[rd])) {
            return cpu->halt;
         }
         break;
      }
      case 215: { /* stbx */
         const uint32_t address = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
         if (!cpu_mem_write(cpu, address, 1, cpu->gpr[rd])) {
            return cpu->halt;
         }
         break;
      }
      case 407: { /* sthx */
         const uint32_t address = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
         if (!cpu_mem_write(cpu, address, 2, cpu->gpr[rd])) {
            return cpu->halt;
         }
         break;
      }
      case 459: /* divwu */
         if (cpu->gpr[rb] == 0) {
            cpu->halt = WII_HALT_INVALID_INSTRUCTION;
            return cpu->halt;
         }
         cpu->gpr[rd] = cpu->gpr[ra] / cpu->gpr[rb];
         break;
      case 491: /* divw */
         if (cpu->gpr[rb] == 0) {
            cpu->halt = WII_HALT_INVALID_INSTRUCTION;
            return cpu->halt;
         }
         cpu->gpr[rd] = (uint32_t) ((int64_t) (int32_t) cpu->gpr[ra] /
                                    (int32_t) cpu->gpr[rb]);
         break;
      case 266: /* add */
         cpu->gpr[rd] = cpu->gpr[ra] + cpu->gpr[rb];
         break;
      case 28: /* and */
         cpu->gpr[ra] = cpu->gpr[rd] & cpu->gpr[rb];
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[ra]);
         break;
      case 60: /* andc */
         cpu->gpr[ra] = cpu->gpr[rd] & ~cpu->gpr[rb];
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[ra]);
         break;
      case 444: /* or */
         cpu->gpr[ra] = cpu->gpr[rd] | cpu->gpr[rb];
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[ra]);
         break;
      case 316: /* xor */
         cpu->gpr[ra] = cpu->gpr[rd] ^ cpu->gpr[rb];
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[ra]);
         break;
      case 124: /* nor */
         cpu->gpr[ra] = ~(cpu->gpr[rd] | cpu->gpr[rb]);
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[ra]);
         break;
      case 476: /* nand */
         cpu->gpr[ra] = ~(cpu->gpr[rd] & cpu->gpr[rb]);
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[ra]);
         break;
      case 24: /* slw */
         cpu->gpr[ra] = (cpu->gpr[rb] & 0x20u)
            ? 0u : cpu->gpr[rd] << (cpu->gpr[rb] & 0x1Fu);
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[ra]);
         break;
      case 536: /* srw */
         cpu->gpr[ra] = (cpu->gpr[rb] & 0x20u)
            ? 0u : cpu->gpr[rd] >> (cpu->gpr[rb] & 0x1Fu);
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[ra]);
         break;
      case 792: /* sraw */
         cpu->gpr[ra] = arithmetic_shift_right(cpu, cpu->gpr[rd],
                                               cpu->gpr[rb] & 0x3Fu);
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[ra]);
         break;
      case 824: { /* srawi */
         const unsigned sh = (instruction >> 11) & 0x1F;
         cpu->gpr[ra] = arithmetic_shift_right(cpu, cpu->gpr[rd], sh);
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[ra]);
         break;
      }
      case 210: /* mtsr */
         cpu->sr[(instruction >> 16) & 0xFu] = cpu->gpr[rd];
         break;
      case 595: /* mfsr */
         cpu->gpr[rd] = cpu->sr[(instruction >> 16) & 0xFu];
         break;
      case 83: /* mfmsr */
         cpu->gpr[rd] = cpu->msr;
         break;
      case 146: /* mtmsr */
         cpu->msr = cpu->gpr[rd];
         break;
      case 144: { /* mtcrf */
         const uint32_t mask = (instruction >> 12) & 0xFFu;
         for (unsigned field = 0; field < 8; field++) {
            if (mask & (0x80u >> field)) {
               cr_set_field(cpu, field,
                            (cpu->gpr[rd] >> (28u - field * 4u)) & 0xFu);
            }
         }
         break;
      }
      case 371: { /* mftb */
         unsigned tbr = ((instruction >> 11) & 0x1F) << 5;
         tbr |= (instruction >> 16) & 0x1F;
         if (tbr == 268) {
            cpu->gpr[rd] = (uint32_t) cpu->tb;
         } else if (tbr == 269) {
            cpu->gpr[rd] = (uint32_t) (cpu->tb >> 32);
         } else {
            return unsupported(cpu);
         }
         break;
      }
      case 339: { /* mfspr */
         unsigned spr = ((instruction >> 11) & 0x1F) << 5;
         uint32_t *slot;
         spr |= (instruction >> 16) & 0x1F;
         if (spr == 1u) { /* XER */
            cpu->gpr[rd] = cpu->xer;
         } else if (spr == SPR_LR) {
            cpu->gpr[rd] = cpu->lr;
         } else if (spr == SPR_CTR) {
            cpu->gpr[rd] = cpu->ctr;
         } else if (spr == SPR_DSISR) {
            cpu->gpr[rd] = cpu->dsisr;
         } else if (spr == SPR_DAR) {
            cpu->gpr[rd] = cpu->dar;
         } else if (spr == SPR_DEC) {
            cpu->gpr[rd] = cpu->dec;
         } else if (spr == SPR_SRR0) {
            cpu->gpr[rd] = cpu->srr0;
         } else if (spr == SPR_SRR1) {
            cpu->gpr[rd] = cpu->srr1;
         } else if (spr == SPR_TBL) {
            cpu->gpr[rd] = (uint32_t) cpu->tb;
         } else if (spr == SPR_TBU) {
            cpu->gpr[rd] = (uint32_t) (cpu->tb >> 32);
         } else if (spr == SPR_PVR) {
            cpu->gpr[rd] = 0x00083214u;
         } else if (spr >= 272u && spr <= 275u) {
            cpu->gpr[rd] = cpu->sprg[spr - 272u];
         } else if ((slot = high_spr_slot(cpu, spr)) != NULL) {
            cpu->gpr[rd] = *slot;
         } else if ((slot = bat_slot(cpu, spr)) != NULL) {
            cpu->gpr[rd] = *slot;
         } else {
            return unsupported(cpu);
         }
         break;
      }
      case 467: { /* mtspr */
         unsigned spr = ((instruction >> 11) & 0x1F) << 5;
         uint32_t *slot;
         spr |= (instruction >> 16) & 0x1F;
         if (spr == 1u) { /* XER */
            cpu->xer = cpu->gpr[rd];
         } else if (spr == SPR_LR) {
            cpu->lr = cpu->gpr[rd];
         } else if (spr == SPR_CTR) {
            cpu->ctr = cpu->gpr[rd];
         } else if (spr == SPR_DSISR) {
            cpu->dsisr = cpu->gpr[rd];
         } else if (spr == SPR_DAR) {
            cpu->dar = cpu->gpr[rd];
         } else if (spr == SPR_DEC) {
            cpu->dec = cpu->gpr[rd];
            cpu->dec_pending = false;
         } else if (spr == SPR_TBL_WRITE) {
            cpu->tb = (cpu->tb & 0xFFFFFFFF00000000ULL) | cpu->gpr[rd];
         } else if (spr == SPR_TBU_WRITE) {
            cpu->tb = (cpu->tb & 0xFFFFFFFFu) | ((uint64_t) cpu->gpr[rd] << 32);
         } else if (spr == SPR_SRR0) {
            cpu->srr0 = cpu->gpr[rd];
         } else if (spr == SPR_SRR1) {
            cpu->srr1 = cpu->gpr[rd];
         } else if (spr >= 272u && spr <= 275u) {
            cpu->sprg[spr - 272u] = cpu->gpr[rd];
         } else if ((slot = high_spr_slot(cpu, spr)) != NULL) {
            *slot = cpu->gpr[rd];
         } else if ((slot = bat_slot(cpu, spr)) != NULL) {
            *slot = cpu->gpr[rd];
         } else {
            return unsupported(cpu);
         }
         break;
      }
      case 86:   /* dcbf */
      case 470:  /* dcbi */
      case 982:  /* icbi */
      case 278:  /* dcbt */
      case 246:  /* dcbtst */
      case 598:  /* sync */
      case 854:  /* eieio */
         break;
      case 1014: { /* dcbz */
         const uint32_t address = ((ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb]) & ~31u;
         for (unsigned offset = 0; offset < 32; offset += 4) {
            if (!cpu_mem_write(cpu, address + offset, 4, 0)) {
               return cpu->halt;
            }
         }
         break;
      }
      default:
         return unsupported(cpu);
      }
      break;
   }

   default:
      return unsupported(cpu);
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
