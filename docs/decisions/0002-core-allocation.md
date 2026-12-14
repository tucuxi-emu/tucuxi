# ADR 0002 — Core allocation and single-threaded IOS

Date: 2026-12-11
Status: accepted; core assignment superseded by ADR 0007 (guest on core 2,
GX2 and the shader cache on the main core 1). The rules below stand.

## Context

Espresso has three cores. Cafe OS owns one (core 0) for the system; a foreground
app should treat it as unavailable. The guest Wii software is single-core by
construction.

The two workloads that could use a second core are IOS services and the
GX→GX2 renderer. GX2 is the fussier of the two: shader compilation and pipeline
creation are expensive and should not stall guest execution. IOS, by contrast,
is mostly short request/response work and can be serviced cooperatively.

## Decision

- **Core 0:** Cafe OS. Not used by the VM.
- **Core 1:** guest CPU, virtual supervisor and the single-threaded IOS state
  machine.
- **Core 2:** GX2 renderer, shader cache and shader compilation.

Rules:

1. IOS is not multithreaded. The guest core advances it at safe points. This
   removes locks, host callbacks and nondeterministic timing from the guest
   memory path.
2. The GX2 worker owns its GX2 context, command buffers and shader cache.
3. Guest → GX2 communication is a single-producer/single-consumer queue of
   frame/command snapshots. The guest core flushes what the worker will read;
   the worker never writes guest memory.
4. Synchronization happens at frame boundaries, not per draw call.
5. If GX2 requires all context work on one thread, the worker still owns it;
   guest submission waits at the frame boundary rather than calling GX2 from the
   interpreter.

## Consequences

- The guest path stays lock-free and deterministic. Interrupt and IPC handling
  can be tested without timing races.
- GX2 shader compilation overlaps guest execution without a second guest
  scheduler.
- The guest core must fit the interpreter/DBT and IOS into one core. Espresso's
  1.24 GHz versus Broadway's 729 MHz gives about 1.7× headroom, so the DBT budget
  is roughly 70% overhead. That is tight but plausible with a block cache and
  inlined address translation. Dual issue can hide some scheduling gaps, but
  there is no out-of-order execution to lean on.
- If profiling shows IOS blocking the guest for too long, move one service to a
  worker with an explicit mailbox; do not make IOS globally multithreaded.
- The guest core never accesses the GX2 worker's state; any GX2 work that needs
  guest memory must consume a snapshot, not a live pointer.
