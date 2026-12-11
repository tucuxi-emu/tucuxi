/**
 * @file cpu.h
 * @brief Guest PowerPC interpreter.
 *
 * @defgroup wii_cpu CPU
 * @{
 *
 * Phase 1 implements the integer subset needed to bring up the memory model
 * and loaders. Floating point, exceptions and the virtual supervisor arrive in
 * Phase 2; unsupported opcodes halt with @ref WII_HALT_UNIMPLEMENTED instead of
 * executing something undefined.
 */

#pragma once

#include "wii/memory.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Why the interpreter stopped. */
typedef enum wii_halt_reason
{
   /** Still running. */
   WII_HALT_NONE = 0,
   /** Guest executed `sc`; Phase 1 treats this as exit. */
   WII_HALT_SC,
   /** Guest executed a trap instruction. */
   WII_HALT_TRAP,
   /** Opcode not implemented yet; see ::wii_cpu.last_instruction. */
   WII_HALT_UNIMPLEMENTED,
   /** Load, store or fetch hit an unmapped address. */
   WII_HALT_MEMORY_FAULT,
   /** ::wii_cpu_run exhausted its step budget. */
   WII_HALT_STEP_LIMIT,
   /** Invalid operation such as division by zero or a bad entry point. */
   WII_HALT_INVALID_INSTRUCTION,
} wii_halt_reason;

/** @brief Guest CPU state. */
typedef struct wii_cpu
{
   /** Guest address space; not owned. */
   wii_memory *memory;
   /** General-purpose registers r0..r31. */
   uint32_t gpr[32];
   /** Program counter. */
   uint32_t pc;
   /** Link register. */
   uint32_t lr;
   /** Count register. */
   uint32_t ctr;
   /** Condition register. */
   uint32_t cr;
   /** Fixed-point exception register; only CA/SO are used in Phase 1. */
   uint32_t xer;
   /** Instructions executed since initialisation. */
   uint64_t instructions;
   /** Last fetched instruction, for diagnostics. */
   uint32_t last_instruction;
   /** Current halt state. */
   wii_halt_reason halt;
} wii_cpu;

/**
 * @brief Initialise a CPU at a guest entry point.
 *
 * @param cpu    CPU object to initialise.
 * @param memory Guest address space; must outlive the CPU.
 * @param entry  Guest entry point.
 */
void
wii_cpu_init(wii_cpu *cpu, wii_memory *memory, uint32_t entry);

/**
 * @brief Execute exactly one instruction.
 *
 * @param cpu CPU to step.
 *
 * @return The current halt state; ::WII_HALT_NONE if still running.
 */
wii_halt_reason
wii_cpu_step(wii_cpu *cpu);

/**
 * @brief Execute until a halt condition or the step budget is exhausted.
 *
 * @param cpu       CPU to run.
 * @param max_steps Maximum instructions to execute.
 *
 * @return The halt reason; ::WII_HALT_STEP_LIMIT if the budget ran out.
 */
wii_halt_reason
wii_cpu_run(wii_cpu *cpu, uint64_t max_steps);

/**
 * @brief Human-readable name for a halt reason.
 *
 * @param reason Halt reason.
 *
 * @return Static string; never NULL.
 */
const char *
wii_halt_reason_name(wii_halt_reason reason);

#ifdef __cplusplus
}
#endif

/** @} */
