# CPU side — research notes and plan

Status: the original proposal, 2026-12-11; most of it is built (see the next
section)
Scope: executing Wii PowerPC software in Wii U mode, before the GX/GX2 layer.

This document records what I found, why it matters, and the plan I recommend.
It is deliberately written to be read before the code exists; numbers and claims
that still need hardware confirmation are marked **probe**.

## What has changed since

The plan held up in outline. Where this document and the list below differ, the
list is right:

- **Execution.** The interpreter and a same-ISA block recompiler both exist
  ([ADR 0009](decisions/0009-same-isa-block-recompiler.md)).
- **Cores.** The guest runs on core 2 with the interpreter and on core 1 with the
  recompiler, because only core 1 can run generated code. GX2 stays on core 1
  ([ADR 0007](decisions/0007-guest-on-core-2.md)), and GX commands are decoded on
  core 0 ([ADR 0016](decisions/0016-gx-decoding-on-another-core.md)).
- **MMIO.** Guest accesses are dispatched by the interpreter and by helpers of
  the recompiled code, not by host faults.
- **IOS.** ES, FS, DI (raw images), SDIO, sockets, STM and the Bluetooth dongle
  are emulated. Wii Remotes go through the dongle
  ([ADR 0003](decisions/0003-wpad-bluetooth-emulation.md)), not an IOS service.
- **Not built.** The debug interface (§8.5), game patching by signature (§7.2)
  and guest MEM1 in the Wii U's own MEM1 (§3.1, layout B).

[`todos.md`](todos.md) has the current state.

## TL;DR

- The CPU instruction set is not the problem: Broadway (Wii) and Espresso (Wii U)
  are both PowerPC 750CL derivatives, so Wii machine code can run on Wii U
  silicon.
- Everything around the CPU *is* the problem. Wii software is a supervisor-mode
  program that owns the machine: it sets BATs, handles exceptions, drives
  hardware registers directly, and expects MEM1/MEM2 at fixed addresses. A Wii U
  RPX app is a Cafe OS process with a different address space and no such
  privileges.
- The Wii's memory cannot simply be mapped where the game expects it.
  `OSAllocVirtAddr`/`OSMapMemory` only allow mappings inside the app's virtual
  map window, confirmed on hardware as `0xA0000000 + 1 GB`, so 0x80000000 and
  0x90000000 are out. This is the central constraint.
- Therefore the CPU side is a small system virtual machine:
  - guest RAM packed into the mappable window behind a segment table,
  - a virtual supervisor (MSR/SPRs/BATs/exceptions/decrementer),
  - MMIO dispatch for 0xCC000000/0xCD000000,
  - IOS reimplemented as PPC services behind the IPC doorbell.
- Execution engine: interpreter first (bring-up and correctness oracle), then a
  PPC→PPC dynamic binary translator for speed. Static relocation is tempting but
  too brittle for retail binaries; keep it as a later optimisation experiment.
- "Nintendont-style signature patching" is real and useful, but it is a
  compatibility/performance tool, not the foundation. Nintendont can patch the
  real IOS ARM kernel because it runs on Wii/vWii hardware; in Wii U mode there
  is no Starlet IOS to patch. We patch the guest's hardware/reset/IOS-call
  routines by fingerprint, and we bypass signature checks in our emulated ES.

## 1. Goal and constraints

Goal: run unmodified Wii software on Wii U in Wii U mode, with native-adjacent
speed, then translate GX to GX2.

Constraints adopted:

1. Userland homebrew only. No IOSU exploit, no Cafe OS kernel exploit, no vWii
   switch. If the project needs an exploit to work, it is not a launcher.
2. Unmodified retail binaries. No per-game recompilation as the primary path.
3. Correctness before speed, but speed is a requirement: an interpreter will not
   run games.
4. Everything documented and reproducible; decisions recorded as ADRs.

## 2. What the hardware provides

### 2.1 Memory maps

Wii (from WiiBrew):

| Guest range | Size | Meaning |
|---|---|---|
| 0x80000000–0x817FFFFF | 24 MB | MEM1, cached |
| 0xC0000000–0xC17FFFFF | 24 MB | MEM1, uncached alias |
| 0x90000000–0x93FFFFFF | 64 MB | MEM2, cached |
| 0xD0000000–0xD3FFFFFF | 64 MB | MEM2, uncached alias |
| 0xCC000000–0xCC007FFF | 32 KB | Broadway hardware registers |
| 0xCD000000–0xCD007FFF | 32 KB | Hollywood registers (incl. IPC) |

Wii U (from WiiUBrew):

| Address | Size | Meaning |
|---|---|---|
| 0x00000000–0x01FFFFFF | 32 MB | MEM1 (1T-SRAM), used by Cafe OS apps |
| 0x08000000–0x0811FFFF | 1.1 MB | MEM0 / Cafe OS kernel image |
| 0x0C000000–0x0D1FFFFF | — | Wii U MMIO (PI, VI, DSP, AIP, AES, SD, USB…) |
| 0x10000000–0x13FFFFFF | 64 MB | IOSU/PRSH region |
| 0x14000000–0x1CFFFFFF | 144 MB | loader/PPC region |
| 0x1D000000–0x27FFFFFF | 176 MB | IOSU heaps/ramdisk |
| 0x28000000–0xCFFFFFFF | 2.6 GB | MEM2-B; per-process RAMPID windows |
| 0xFFF00000–0xFFFF0000 | — | C2W / IOS-KERNEL SRAM |

The number that matters for apps is the per-process window: a foreground app
gets a RAMPID window in MEM2-B, mapped at virtual 0x10000000.

### 2.2 What a Wii U app actually looks like

`wut`'s linker script (`share/wut.ld`) and our built `gx2_triangle.elf` agree:

| Region | Virtual range | Notes |
|---|---|---|
| code | 0x02000000 (+224 MB) | `.text`, entry `__rpx_start` |
| data | 0x10000000 (+800 MB) | `.rodata`, `.data`, `.bss`, heap |
| load/imports | 0xC0000000 (+128 MB) | `.fimport_*`, `.dimport_*`, RWX load area |

So the app's own code sits at 0x02000000, not 0x80000000, and 0xC0000000 is
already occupied by import tables — that rules out using it as a guest alias.

### 2.3 The mapping API and its window

`coreinit` exposes:

- `OSAllocVirtAddr(requested, size, align)` / `OSFreeVirtAddr`
- `OSMapMemory(virtual, physical, size, mode)` / `OSUnmapMemory`
- `OSGetMapVirtAddrRange(&start, &size)`
- `OSQueryVirtAddr`, `OSIsAddressValid`
- page size 128 KB (`OS_PAGE_SIZE`)

decaf-emu's model (`cafe_kernel_mmu.cpp`) sets the map window to
`0xA0000000 + overlayArena` with size `0x40000000 - overlayArena`, and rejects
allocations/mappings outside it. `pcsx_rearmed`'s Wii U backend
(`libpcsxcore/lightrec/mem_wiiu.c`) is a real-world consumer: it asks for the
range, allocates at `avail_va + n*0x200000`, and maps PSX RAM there with
`OSMapMemory`. That is the pattern we will use.

Retail hardware confirms the model (`cpu_probe`, 2026-12-11):

| Call | Result |
|---|---|
| `OSGetMapVirtAddrRange` | `0xA0000000 + 0x40000000` (1 GiB) |
| `OSAllocVirtAddr(0x80000000, 24 MiB)` | `0` (fails) |
| `OSAllocVirtAddr(0x90000000, 64 MiB)` | `0` (fails) |
| `OSAllocVirtAddr(NULL, 16 MiB)` | `0xDF000000` (allocator grows down) |
| `OSAllocVirtAddr(0xA0000000, 128 KiB)` | `0xA0000000` |
| `OSMapMemory` at `0xA0000000` | succeeds, write round-trip coherent |
| `OSGetMemBound(OS_MEM1)` | `0xF4000000 + 32 MiB` |
| `OSGetMemBound(OS_MEM2)` | `0x1054D000 + 922 MiB` |
| foreground bucket | `0xE0000000 + 64 MiB` (40 MiB free) |

`OSIsAddressValid(0x80000000)` returns true while `OSQueryVirtAddr` reports it
invalid and both allocations fail. Do not use `OSIsAddressValid` as a mapping
test; use `OSAllocVirtAddr`/`OSQueryVirtAddr`.

Consequence: guest 0x80000000/0x90000000 cannot be mapped directly. Wii software
must see translated addresses.

### 2.4 Privilege

Wii software is the kernel: it runs in supervisor state, writes BATs and SPRs,
installs exception vectors at 0x80000000, and drives devices through MMIO.

Wii U RPX apps run under Cafe OS, which owns the MMU and the exception vectors.
`OSSetExceptionCallback`/`OSSetExceptionCallbackEx` let an app observe DSI, ISI,
program, decrementer and external-interrupt exceptions, but this is a callback
from the OS, not raw supervisor state.

**Open question (probe):** is MSR[PR] actually set for app threads, and can an
app write BATs/SPRs? If it can, a fast path exists (map 0x80000000 with BATs and
run natively). `priv_probe` answered the main part on 2026-12-11:

- an unconditional trap (`tw 31,0,0`) was caught by the program callback and the
  app resumed, so trap-and-resume works;
- `mfmsr` trapped, so app threads are **user mode** — no BAT fast path;
- `dcbi` did not trap (permitted on this core);
- a read of 0x80000000 succeeded and returned `0x45585048` ("EXPH"), even though
  `OSQueryVirtAddr` reports it invalid and `OSAllocVirtAddr` refuses it. The
  revised probe then read 0xA0000000: DSI callback fired, returned to the guest,
  and reported `dar=A0000000`, `dsisr=40000000`.

Conclusion: the plan assumes user mode, the segment-table/DBT path is the one to
build, and fault-driven MMIO is viable.

### 2.5 ISA and clocks

- Broadway: 729 MHz, 32-bit PPC 750CL, paired-single, 32 KB/32 KB L1, 256 KB L2.
- Espresso: 1.24 GHz, three 750CL-derived cores, 3 MB shared L2, 8 IBAT/DBAT
  pairs, same user-visible instruction set.
- Both are **in-order, dual-issue superscalar**; neither has out-of-order
  execution. Paired-single is the CPU SIMD subset (two 32-bit floats); there is
  no AltiVec. The development Mac is out-of-order and wider, but that says
  nothing about target performance.
- Probe reports bus 248.625 MHz and core 1243.125 MHz (ratio 5).
- The guest sees its clock through 0x800000F8 (bus) and 0x800000FC (core); we
  control those values.
- 1.24 GHz / 729 MHz ≈ 1.7× headroom over the guest. A translator that costs
  less than ~1.7× therefore still has a chance of full-speed emulation.

## 3. Consequences for the design

### 3.1 Guest RAM layout

Pack the four guest regions into the 1 GB mappable window, one 256 MB segment per
top nibble, with a segment base table:

| Guest segment | Guest range | Host base | Size |
|---|---|---|---|
| 0x8 | MEM1 cached | 0xA0000000 | 24 MB |
| 0x9 | MEM2 cached | 0xA2000000 | 64 MB |
| 0xC | MEM1 uncached | 0xA6000000 | 24 MB |
| 0xD | MEM2 uncached | 0xA8000000 | 64 MB |

Translation: `host = base[(addr >> 28) & 0xF] + (addr & 0x0FFFFFFF)`.
The low 28 bits are enough because each region is smaller than 256 MB. Holes and
MMIO (0xCC/0xCD) fall outside the mapped pages and fault, which is exactly what
we want: the fault handler decodes the access and dispatches MMIO.

Why split cached and uncached into separate host ranges if they share physical
pages? Because `OSMapMemory` has no cache-attribute control. Two mappings of the
same page are both cacheable from the OS's point of view, so the emulator must
enforce uncached semantics in software (flush on uncached writes, flush before
DMA), not rely on the hardware.

Probe update: MEM1 is outside the map window but already mapped for the app at
`0xF4000000`, 32 MiB, and has a normal MEM1 heap. Two layouts are therefore
possible:

- **A (phase 1):** all guest RAM in the window, MEM1 backed by DDR3. Simple, and
  leaves MEM1 free for GX2/OSScreen.
- **B (later):** guest MEM1 backed by native 1T-SRAM at `0xF4000000`, guest MEM2
  in the window. The segment table gains a `0x8`/`0xC` entry pointing at
  `0xF4000000`; the `0xC` alias still needs software flushes. MEM1 is shared
  with graphics, so taking 24 of 32 MiB may starve GX2; measure before choosing.

### 3.2 MMIO

0xCC000000 (Broadway) and 0xCD000000 (Hollywood, including IPC at 0xCD800000)
are not RAM. Two options:

- Fault-driven: leave them unmapped; DSI handler decodes the load/store, calls
  the device model, writes the destination register, advances guest PC.
- Patch-driven: rewrite known access sites to call stubs.

Start fault-driven for correctness; move hot paths (GX FIFO flush, VI, IPC)
to patch-driven or direct dispatch once profiling shows the cost. GX command
streams are built in MEM1 and flushed via a few register writes, so the fault
count per frame is manageable; vertex-level trapping is not.

### 3.3 Supervisor state

The virtual CPU owns a guest MSR, SPRs (SRR0/1, DSISR, DAR, DEC, TB, BATs, HID,
GQR), exception vectors and interrupt state. Privileged instructions
(`mfmsr/mtmsr`, `mtspr/mfspr`, `rfi`, `tlbie`, `dcbi`, `sc`, …) are executed by
the engine, not the host.

Guest exceptions are delivered to the guest's own vectors at 0x80000000 etc. A
DSI caused by a guest bad pointer must not kill the host app; it must become a
guest DSI with DSISR/DAR set and SRR0/SRR1 saved. This is a hard requirement for
running real software.

### 3.4 Timing

Decrementer and timebase are virtual. The guest programs DEC; we translate guest
ticks to host time using the guest's declared clock, and inject decrementer
exceptions at block boundaries. External interrupts from emulated devices (VI,
IPC, AI, EXI) are queued and delivered at the same safe points. Guest code that
spins on `mftb` needs the virtual timebase to advance monotonically.

## 4. Execution engine

Common interface first, three engines behind it:

```
cpu_step()        one instruction (interpreter)
cpu_run()         run until interrupt/exit
cpu_read/write    guest memory with segment translation + MMIO dispatch
cpu_raise()       deliver a guest exception
```

### 4.1 Interpreter (phase 1)

- Portable C, builds on macOS and Wii U.
- Full integer, branch, CR, SPR, exception and memory instructions.
- Floating point and paired-single next; many games use them immediately.
- Slow (tens of MIPS at best), but it is the correctness oracle and the
  development target on the host.

Host-side tests: assemble small PPC programs with devkitPPC, run them through the
interpreter on the Mac against a flat memory model, compare register/memory
results. This lets us debug most of the CPU without hardware.

### 4.2 DBT (phase 4)

Translate basic blocks to host PPC, cache them in the codegen area, execute.

- Guest GPRs/FPRs are mapped to host registers where possible; the rest live in
  the guest context. A register allocator is required — there is no free scratch
  register in the guest register file.
- Memory accesses are rewritten to the segment-table form; the table lookup can
  usually be folded into the address computation within a block.
- Privileged instructions become calls into the virtual supervisor.
- Interrupt checks at block boundaries and backward branches.
- Self-modifying code: invalidate cached blocks on stores to the guest code
  range (or on `dcbi`/`icbi`). Not implemented yet (see the
  [to-do list](todos.md)).
- Fallback to the interpreter for unimplemented opcodes.

Why not static relocation first: rewriting every absolute address in a retail
binary requires guessing which 32-bit words are pointers and which are data.
False positives corrupt the guest silently, and self-modifying code defeats the
analysis. DBT pays a per-access cost but is correct by construction. We can try
static relocation later as an optimisation for known-good images.

### 4.3 Performance budget

| Engine | Rough cost | Verdict |
|---|---|---|
| interpreter | 10–50× native | bring-up only |
| DBT, helper calls per access | 5–10× | too slow |
| DBT, inlined segment math | 1.5–2.5× | target |
| native + BAT mapping (if privileged) | ~1× | dream path, probe |

At 1.7× clock headroom, the inlined DBT is the only realistic path to
full-speed for games.

## 5. Memory subsystem

- Page pool: allocate 128 KB pages from the app heap, map each at the right host
  VA. No need for one contiguous 88 MB allocation.
- Backing store: guest MEM1 and MEM2 are separate pools. Phase 1 uses MEM2
  (DDR3) for both. Later, try to back guest MEM1 with Wii U MEM1 (1T-SRAM) for
  speed and DMA fidelity; `OSGetMemBound(OS_MEM1)` and the MEM1 base heap exist,
  but MEM1 is also used by GX2/OSScreen, so this needs measurement.
- Low memory: populate the Wii boot globals at 0x80000000 (game ID, magic
  0x5D1C9EA3, memory sizes, arena bounds, bus/core clock, IOS version, Hollywood
  version, app type). Real games read these before `main`.
- Stack/heap: guest stack at the top of MEM1; guest heap from the arena values.
- DMA buffers: uncached aliases share backing pages; flush on uncached writes and
  before any emulated DMA. Document every flush; cache bugs look like game bugs.

## 6. IOS emulation

Wii software talks to IOS through IPC: a 0x40-byte message in MEM2 plus the
doorbell registers at 0xCD800000. IOS itself is ARM code on the Starlet; the Wii
U's Starbuck runs IOSU in Wii U mode, not Wii IOS.

Recommended approach: **reimplement IOS services on the PPC** behind the IPC
interface. The guest sees the same `/dev/...` nodes and ioctl numbers; our
handlers translate to Cafe OS/wut APIs.

Roadmap, in order of what a game needs to boot:

1. `/dev/es` — title/ticket/content bookkeeping; return plausible TMDs, accept
   unsigned content (signature bypass), report the IOS version the game expects.
2. `/dev/fs` + `/` — NAND filesystem; map to host files or an emulated tree.
3. `/dev/di` — disc interface; raw ISO/GCM images are served. Wii discs are
   encrypted and partitioned, so WBFS, AES and ticket handling are still
   needed for partition data.
4. `/dev/sdio/slot0`, `/dev/usb/*` — memory cards and USB storage.
5. `/dev/net/ip/top` — sockets; map to Wii U sockets.
6. `/dev/ai`, `/dev/vi`, `/dev/dsp` — audio/video/DSP; GX2/VI host services.
7. `/dev/wpad`? — Wii Remotes go through IOS on Wii; on Wii U use VPAD/WPAD
   facilities and present the legacy interface.

This is the vIOS subproject. It is a service emulator, not an ARM emulator.

Why not run the real IOS ARM binaries under an interpreter:

- They assume Starlet peripherals (SDIO, USB, WiFi, AES, DSP) that do not exist
  in Wii U mode; emulating those is as much work as reimplementing the services.
- Timing: IOS is real-time (audio, disc streaming); an ARM interpreter on PPC
  has little headroom.
- IOS versions vary per game; a service layer can present a superset.

Keep an ARM-interpreter spike as a fallback for titles that depend on IOS
internals; do not make it the plan.

## 7. "Nintendont-style signature patching"

Nintendont is worth reading for two separate techniques:

### 7.1 Patching the IOS kernel image

`loader/source/Patches.c` loads the real IOS58 ARM kernel to 0x90100000, scans
the bytes, and rewrites small tables/functions in place:

- the hardware-access table for 0x0D800000 changes from read-only to read-write,
- `ES_Ioctl_1F` is replaced with a jump to Nintendont's own code,
- an unused SWI is replaced with a debug-print handler.

Then it boots the patched kernel. This works because Nintendont runs on Wii/vWii
hardware where the Starlet exists. In Wii U mode there is no Starlet IOS to boot,
so this exact technique does not transfer. It transfers only if we commit to an
ARM interpreter for IOS.

### 7.2 Patching the game

The `kernel` side loads the game and finds functions by fingerprint
(`FuncPattern`: instruction count, load/store/branch/call counts, then byte
verification) because retail binaries are stripped. Matched functions are
branch-patched to Nintendont's own implementations: DI, EXI, SI, timers, etc.

This *does* transfer. Our analog:

- fingerprint scanner over guest `.text`,
- patch table keyed by game ID with generic fallbacks,
- absolute branch to a trampoline page in host memory that switches to host code,
- log every patch and allow disabling it.

Use it for:

- hardware/reset paths we cannot emulate at instruction level,
- IOS-reload calls that would reboot the console,
- hot MMIO sequences where fault-driven emulation is too slow,
- any title-specific compatibility fix.

Do **not** use it to relocate the whole binary; that is the static-relocation
trap described above.

### 7.3 Signature checks in ES

The Wii's ES verifies RSA signatures on tickets/TMDs/content. Our emulated ES
should not implement the checks at all: accept content, return success, and keep
the bookkeeping consistent. This is the clean version of "signature patching" —
there is no crypto to patch because there is no crypto.

## 8. Threads and scheduling

Guest software contains its own OS scheduler and runs threads cooperatively and
preemptively via the decrementer. We do not need host threads to mirror guest
threads: run the guest scheduler inside one host thread and inject virtual
interrupts at block boundaries. Guest context switches are just guest code
writing guest state.

Host threads we do want:

- renderer/GX translation on another core (later),
- IOS service worker if blocking host I/O would stall the CPU,
- audio.

Core affinity: pin the guest to one core (Wii had one), leave the other two for
services. Cafe OS may migrate threads; use `OSSetThreadAffinity`.

## 8.5 Debug interface (planned)

Cafe OS gives each title its own address space. An Aroma plugin runs in a
different process, so it **cannot** read or break the VM's memory; a plugin-only
MCP server would expose launch/reboot/files but not the thing we need to debug.

The useful split is:

1. **In-app debug server (must-have).** The VM app hosts a small TCP server:
   line-delimited JSON, token-authenticated, bound to the LAN. Commands: `ping`,
   `info`, `read_mem`, `write_mem`, `regs`, `set_reg`, `break`, `continue`,
   `step`, `log_tail`, `perf`, `screenshot`, `exit`. Because it lives in the VM
   process it can inspect guest memory, the block cache and the virtual
   supervisor directly — exactly what a plugin cannot do.
2. **Aroma plugin (nice-to-have).** Lifecycle and system access: launch/stop the
   VM title, reboot the console, capture a crash, pull files from SD, report
   firmware/Aroma version. It can also proxy to the in-app server so one
   connection covers both.
3. **MCP server on the host.** The console speaks the simple protocol above; a
   small MCP stdio server on the Mac exposes it to the agent as tools
   (`wiiu_status`, `wiiu_read_mem`, `wiiu_break`, …). Keeping MCP on the host
   avoids implementing a full protocol stack on the console and keeps auth and
   auditing in one place.

Prior art worth reusing: the TCPGecko/JGecko U command set is a de-facto
standard for Wii U memory access. If compatibility is cheap, the plugin can
speak it and existing clients keep working; our in-app server can use the same
command numbers with a JSON wrapper.

Security defaults: LAN bind only, per-session token, read-only until an explicit
`enable_writes` call, and every write logged. An MCP tool that can write guest
memory is a loaded gun; treat it like one.

Build the in-app server in Phase 1, before the interpreter is useful. Debugging
an interpreter without memory/register access is miserable.

## 9. Phases and exit criteria

Phases 0 to 2 are complete, and homebrew runs through phases 3 to 5. No retail
game boots from a disc yet. Work is now planned by
[milestone](roadmap.md), not by phase.

### Phase 0 — probes

`tools/wiiuprogs/cpu_probe` runs on hardware and reports:

- `OSGetMapVirtAddrRange` real window,
- `OSGetMemBound(OS_MEM1/OS_MEM2)`, foreground bucket,
- `OSAllocVirtAddr` at 0x80000000 / 0x90000000 (expected failure),
- `OSAllocVirtAddr` at the real map start (expected success),
- `OSMapMemory` round-trip at the map start,
- `OSQueryVirtAddr`/`OSIsAddressValid` at the interesting addresses,
- system info clocks and L2 sizes.

Exit: numbers recorded in this document; privileged-mode questions answered by a
separate crash-tolerant probe.

Status: done. Both probes ran on retail hardware on 2026-12-11; the results are
in §2.3 and §2.4.

### Phase 1 — VM + interpreter on the host

- Portable CPU core with guest memory, segment table, MMIO stubs.
- DOL/ELF loader, low-memory globals.
- Host test harness with devkitPPC-assembled test programs.
- Exit: test suite passes on macOS; a hand-written Wii DOL runs and exits.

### Phase 2 — VM on Wii U

- CPU probe app becomes the VM host; run the same test DOLs on hardware.
- Virtual supervisor: exceptions, decrementer, BAT/SPR emulation.
- Exit: guest installs its own exception handlers and survives a forced DSI.

### Phase 3 — IOS IPC + boot path

- IPC doorbell, message queue, ES/FS/DI basics.
- Run a libogc homebrew that opens `/dev/es`, reads a file, exits.
- Exit: unmodified homebrew runs; first retail game reaches its title screen
  (GX output may still be missing).

### Phase 4 — DBT

- Block cache, register allocation, inlined segment math, interrupt checks.
- Exit: benchmark ≥ 50% of native Wii speed on the test corpus; games playable
  with GX layer stubbed.

### Phase 5 — feed the GX layer

- Expose the GX FIFO and register writes to `gxToGx2`.
- Exit: the triangle sample's command stream is captured and replayed through
  GX2 (separate plan).

## 10. Risks and open questions

1. **Privilege.** Answered: user mode, no BAT fast path, and DSI callbacks
   resume. Fault-driven MMIO is viable; no fallback dispatch required.
2. **Cache coherency.** `OSMapMemory` has no cache attributes. Uncached aliases
   and DMA may produce subtle corruption. Budget time for a cache test suite.
3. **Interrupt latency.** Callback-based exception delivery may be too slow or
   too coarse for decrementer-driven games. Measure early.
4. **IOS fidelity.** ES/DI are the long poles. Disc encryption and IOS version
   quirks can sink titles.
5. **Memory size.** A retail game may expect the full 88 MB arena and specific
   addresses; the VM must present exact sizes and refuse allocations honestly.
6. **Optical drive.** Reading Wii discs in Wii U mode may not be possible without
   IOSU; plan for ISO/WBFS from SD/USB first.
7. **Performance.** DBT register allocation is the main engineering risk; the
   1.7× clock headroom is real but not generous.

## 11. Sources

- Wii memory map — https://wiibrew.org/wiki/Memory_map
- Wii IOS architecture and IPC — https://wiibrew.org/wiki/IOS
- Wii IPC registers — https://wiibrew.org/wiki/Hardware/IPC
- Wii U memory map — https://wiiubrew.org/wiki/Memory_map
- Espresso SPRs/MSR — https://wiiubrew.org/wiki/Hardware/Espresso
- wut linker script — `wut/share/wut.ld` in devkitPro/wut
- wut memory API headers — `coreinit/memorymap.h`, `coreinit/memory.h`
- decaf-emu memory model — `cafe/libraries/coreinit/coreinit_memory.cpp`,
  `cafe/kernel/cafe_kernel_mmu.cpp`
- pcsx_rearmed Wii U mmap backend — `libpcsxcore/lightrec/mem_wiiu.c`
- Nintendont IOS58 patches — `loader/source/Patches.c`
- Nintendont function fingerprints — `kernel/Patch.h`, `kernel/Patch.c`

## 12. Documentation practice

- This document is the plan as it was; `todos.md` and the ADRs record what
  became of it.
- Every non-obvious decision gets a short ADR in `docs/decisions/`.
- Every module gets a README that says what it is for and what it does not do.
- Public interfaces get comments that explain *why*, not just *what*.
