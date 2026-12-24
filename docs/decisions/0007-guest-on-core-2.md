# ADR 0007 — The guest runs on core 2; GX2 and the shader cache stay on the main core

Date: 2026-12-14
Status: accepted. Supersedes the core assignment in ADR 0002; ADR 0002's
other rules stand. Two later changes: with the recompiler the guest runs on core 1
and shaders compile on core 2 ([ADR 0009](0009-same-isa-block-recompiler.md)), and
core 0 decodes GX commands ([ADR 0016](0016-gx-decoding-on-another-core.md)).

## Context

ADR 0002 put the guest CPU, the virtual supervisor and IOS on core 1, and the
GX2 renderer, shader cache and shader compilation on core 2. Core 0 belongs
to Cafe OS. The reason for core 1 was its larger L2 cache: Espresso's core 1
has 2 MB, cores 0 and 2 have 512 KB each.

Implementing the split showed a constraint ADR 0002 did not consider. A Wii
U app's main thread runs on core 1, the main core, and that is where ProcUI
(HOME button, foreground and background) does its work. GX2 calls must come
from the core that called `GX2Init`, and WHBGfx registers its foreground
release and acquire callbacks, which free and rebuild graphics memory, on the
core that initialises it. Putting GX2 on core 2 means making sure the
renderer stops issuing GX2 calls before ProcUI runs those callbacks, across
cores. wut's own ProcUI documentation is unsure how callbacks on non-main
cores behave. Every Wii U homebrew app keeps GX2 on the main thread.

The threading prototype therefore swapped the cores: the guest on a thread on
core 2 (`vm_runner`), and the main thread on core 1 keeping ProcUI and GX2
and presenting. Completed frames go from guest to presenter through two
handoff slots and `OSMessageQueue`s (`vm_display`). Measured on a retail Wii U
with `gx_cpu_bench` (2026-12-14):

| Layout | Guest time | Wall time | Interpreter busy |
|---|---|---|---|
| Single thread on core 1 (two runs) | 78,361-79,797 ms | 79,363-80,803 ms | 98.7% |
| Guest on core 2 (two runs) | 77,338-77,666 ms | 77,381-79,268 ms | 99.94% (second run) |

Results were identical in every run. Run-to-run noise on this benchmark is
about 1.5%, so core 2 is at least as fast for the interpreter; the smaller L2
costs nothing measurable here. Handing over a frame took 3 µs. HOME to the
menu and back, and HOME to exit, worked without any cross-core coordination.
The guest paused in the menu (both slots full, nobody presenting) and
stopped cleanly on exit.

## Decision

- **Core 0:** Cafe OS. Not used by the VM.
- **Core 1 (main core):** the main thread, which owns ProcUI, GX2 (context,
  command buffers, presentation) and the shader cache. The shader compile
  thread also runs on core 1, at a lower priority than the main thread, so
  compiles use the time the main thread spends waiting for vsync and never
  delay a refresh by more than the scheduler's preemption.
- **Core 2:** the guest CPU, the virtual supervisor and the single-threaded IOS
  state machine, on one thread (`vm_runner`).

ADR 0002's rules carry over, with the roles renamed:

1. IOS is not multithreaded. The guest thread advances it at safe points.
2. The main thread owns GX2 and the shader cache. Only it calls GX2. The
   compile thread produces shader binaries and hands them back; it does not
   touch GX2 state or the cache's table.
3. Guest-to-main communication is single-producer/single-consumer: completed
   frame snapshots through `vm_display`'s handoff slots. The main thread
   never reads or writes guest memory or the guest's devices.
4. Synchronization happens at frame boundaries, not per draw. Shared status
   (running, halt reason, stop request) uses atomics only.
5. The guest waits at the frame boundary when the presenter is behind (both
   handoff slots full), which also paces it to at most one frame per refresh.

## Consequences

- HOME and foreground changes need no cross-core handling: in the background
  the main thread blocks in ProcUI and the guest stalls on full slots.
- The interpreter does not get the 2 MB L2. If a recompiler (DBT) later shows
  it needs the larger cache, revisit this with measurements; moving GX2 off
  the main core would then need the cross-core ProcUI work this ADR avoids.
- Shader compiles compete with presenting on core 1. Presenting is light (an
  upload and a few draws per refresh, then a vsync wait), so a low-priority
  compile thread should fit; ADR 0004's prototype measures compile times on
  this layout.
- Wall time on `gx_cpu_bench` dropped by about 2.5%, because the guest no
  longer waits for vsync.
- Code and docs that described ADR 0002's layout now point here.
