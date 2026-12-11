#pragma once

#include "wii/memory.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum wii_halt_reason
{
   WII_HALT_NONE = 0,
   WII_HALT_SC,
   WII_HALT_TRAP,
   WII_HALT_UNIMPLEMENTED,
   WII_HALT_MEMORY_FAULT,
   WII_HALT_STEP_LIMIT,
   WII_HALT_INVALID_INSTRUCTION,
} wii_halt_reason;

typedef struct wii_cpu
{
   wii_memory *memory;

   uint32_t gpr[32];
   uint32_t pc;
   uint32_t lr;
   uint32_t ctr;
   uint32_t cr;
   uint32_t xer;

   uint64_t instructions;
   uint32_t last_instruction;
   wii_halt_reason halt;
} wii_cpu;

void
wii_cpu_init(wii_cpu *cpu, wii_memory *memory, uint32_t entry);

/* Execute exactly one instruction. Returns the current halt state. */
wii_halt_reason
wii_cpu_step(wii_cpu *cpu);

/* Execute until halt or the step budget is exhausted. */
wii_halt_reason
wii_cpu_run(wii_cpu *cpu, uint64_t max_steps);

const char *
wii_halt_reason_name(wii_halt_reason reason);

#ifdef __cplusplus
}
#endif
