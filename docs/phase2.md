# Phase 2 — virtual supervisor and Wii U VM host

Status: complete; 2B verified on hardware (2026-12-11). The text below describes
the phase as it was; notes say where later work changed it.
Parent: `docs/cpu-side.md`, follows `docs/phase1.md`

## Goal

Turn the Phase 1 interpreter into something that can run supervisor-level Wii
code, and put the VM on Wii U hardware.

Phase 2 is split so the hard logic can be tested on the host before it depends
on a console:

- **2A — virtual supervisor (host).** MSR, SPRs, BATs, guest exception vectors,
  `rfi`, `sc`, decrementer, DSI/ISI/program exceptions, and tests where guest
  handlers catch faults and resume.
- **2B — Wii U VM host.** The same CPU core running in a wut app, with guest RAM
  mapped through `OSAllocVirtAddr`/`OSMapMemory` and a small DOL loader.

Exit criteria:

1. Host tests prove a guest DSI handler catches a bad load, fixes SRR0 and
   resumes; `sc` reaches a guest syscall vector; the decrementer reaches its
   vector.
2. The Wii U app builds in the pinned container and CI.
3. On hardware, the app loads a test DOL, runs it, and prints the result.

## Hardware result (2026-12-11)

`vm_test` ran on a retail Wii U with the guest fixture:

```
memory=mapped
program=dol
halt=sc
pc=8000311C
r3=0000002A
mem80001000=0000002A
```

MEM1/MEM2 mapped through `OSMapMemory`, the DOL loaded from SD, and the
interpreter returned the expected value. Phase 2 exit criteria are met.

## Virtual supervisor model

The guest owns supervisor state; the interpreter owns the host process. A guest
exception must never crash the host.

| Exception | Vector (guest base 0x80000000) | State |
|---|---|---|
| DSI | +0x300 | DAR, DSISR, SRR0, SRR1 |
| ISI | +0x400 | SRR0, SRR1 |
| External | +0x500 | SRR0, SRR1 (delivered since phase 3) |
| Alignment | +0x600 | DAR, DSISR |
| Program | +0x700 | SRR0, SRR1 |
| FP unavailable | +0x800 | SRR0, SRR1 |
| Decrementer | +0x900 | SRR0, SRR1 |
| System call | +0xC00 | SRR0 = pc + 4, SRR1 |

On entry: `SRR0` = faulting or return address, `SRR1` = old MSR, and
`MSR[EE]`, `MSR[PR]`, `MSR[FP]`, `MSR[FE0]`, `MSR[FE1]` and `MSR[RI]` are
cleared before `PC` moves to the vector. Clearing
RI is required by libogc's `PPCIsInExcpt()` and exception-safe scheduler path.
`rfi` restores `PC = SRR0`, `MSR = SRR1`.

The guest base is 0x80000000; the first vector (reset) begins at +0x100.
This matches the Wii exception-handler area, not a separate 750 low-memory
table. Wii software installs its handlers there.

Every instruction that uses an FPR or the FPSCR takes the FP unavailable
exception while `MSR[FP]` is clear, before it changes anything. libogc
switches threads with floating point off and loads a thread's
FPRs in this exception, when the thread first needs them. Without it, threads
overwrite each other's floating-point values. MSR cannot change inside a
recompiled block, so a block checks once, before its first such instruction.

### MSR and SPRs

- `MSR[EE]` (bit 15) gates decrementer delivery.
- `SRR0/1`, `DSISR`, `DAR`, `DEC`, `TBL/TBU` are implemented.
- BAT SPRs (IBAT0-7, DBAT0-7) are stored/returned; Phase 2 does not translate
  through them yet. They exist so guest setup code does not fault.
- Unknown SPR access in guest mode raises a program exception.

### Decrementer

Guest `DEC` decrements regardless of `MSR[EE]`: once per instruction in this
phase, and since 0.2.0 once per 8 (`WII_CPU_INSTRUCTIONS_PER_TICK`).
When it reaches zero, an exception is pending until `MSR[EE]` allows delivery to
the decrementer vector. This is a testable model, not cycle-accurate time.

## API changes

`wii_cpu` gains:

```c
uint32_t msr, srr0, srr1, dsisr, dar;
uint32_t dec;
uint64_t tb;
uint32_t ibat[8][2], dbat[8][2];
bool guest_mode;   // deliver exceptions instead of halting
```

- `wii_cpu_init` keeps Phase 1 behaviour: `guest_mode = false`, `sc` halts.
- `wii_cpu_set_guest_mode(cpu, true)` enables exception delivery and makes `sc`
  a guest syscall.
- Memory faults, traps and unimplemented opcodes become guest exceptions in
  guest mode; otherwise they halt as before.

## 2B — Wii U host

`tools/wiiuprogs/vm_test`:

- allocates guest MEM1 (24 MiB) and MEM2 (64 MiB) from the app heap in 128 KiB
  pages;
- maps them at `0xA0000000` and `0xA2000000` with `OSAllocVirtAddr` +
  `OSMapMemory`;
- points `wii_memory` at the mapped bases and uses the segment-table translation
  from `docs/cpu-side.md`;
- loads a DOL from `sd:/wiiu/vm/test.dol` (or an embedded fallback), runs it with
  the interpreter, and prints registers/result on the console;
- writes a short result file to SD so a hardware run leaves evidence.

The host memory implementation stays flat; the Wii U backend is a separate
`wii_memory` constructor so the CPU core does not grow platform `#ifdef`s.

Not in Phase 2B: IOS services, GX, threads, FPU. The test DOL only exercised the
supervisor and memory path. `vm_test` has since become the host that runs every
program ([its README](../tools/wiiuprogs/vm_test/README.md)).

## Tests

Host tests added in `cpu/tests/test_supervisor.c`:

- DSI handler catches a load from 0, edits SRR0, `rfi`, main continues;
- `sc` reaches the syscall vector and returns after it;
- decrementer reaches its vector and can be rearmed by the handler;
- unknown SPR raises a program exception in guest mode;
- `rfi` restores MSR.

Wii U smoke test: `vm_test` runs a small DOL that installs a DSI handler,
faults, resumes, and writes a known word.

## Risks

- Vector base and SRR semantics are easy to get subtly wrong; tests pin them.
- A decrementer driven by instruction counts is not real time; do not build game
  timing on it.
- BATs are stored but not applied; any guest code that relies on BAT translation
  will still see the flat guest map.
- The Wii U mapping assumes `OSMapMemory` accepts our page layout. The hardware
  run above confirmed it.
