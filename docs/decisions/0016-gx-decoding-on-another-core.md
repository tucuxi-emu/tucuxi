# ADR 0016 — Decoding the guest's GX commands on another core

Date: 2026-12-21
Status: proposed; implemented and in use on a Wii U since 2026-12-22 (0.4.0).
Its gain has not been measured on its own.

## Context

On a Wii U the guest's thread spends 22% of its core decoding GX commands in a
menu and 10% in play (the drain in `wii_gpu_service()`, run from the device
tick before every chain). Core 1 runs the guest and the presenter, core 2 the
shader compiler and the profiler; core 0 is idle.

A real Flipper is asynchronous to Broadway, so a guest may not assume that a
command has been executed until something tells it so. Reading guest memory
later than today is therefore legitimate, but only up to the points where the
guest can learn how far the GPU has got.

## Shared state

The guest's thread produces the pipe bytes and takes frames. The worker runs
the decoder and the frame builder.

| State | Today | With a worker |
|---|---|---|
| Pipe capture buffer | written by MMIO, drained in the tick | stays the guest's flat buffer; handed over in batches through a single-producer single-consumer ring (`gx/ring.h`) |
| Decoder, CP/XF/BP shadows, TMEM, frames, counts | guest thread | worker; the guest reads them only after `wii_gpu_sync()`, when the worker is idle and stays idle until the guest produces again |
| Guest memory (vertex arrays, matrices, display lists, TLUT sources) | read in the drain | read by the worker; see the ordering below. The worker never writes it (no EFB copy reaches guest memory yet, ADR 0010) |
| `wii_irq`, PE control and pending bits | guest thread | guest thread only. The worker publishes event counters and the token value; the guest's thread applies them in `wii_gpu_service()` |
| PE token register | written in the drain | guest thread's copy of the worker's published value |
| Frame hand-over | `frames_completed`, `wii_gpu_take_frame()` | a published frame count tells the guest a frame is there; it syncs before taking it and decoding its textures (`gx/frame_textures.h` reads TMEM, the builder and guest memory) |
| Texture cache and its lock | guest and presenter | unchanged: the worker does not use them |
| Lost bytes | capture | capture, plus the worker's buffer |

## Ordering the guest relies on

- **GXDrawDone, GXWaitDrawDone (PE finish).** The worker publishes the event
  with a release store after every read the commands before BP 0x45 needed.
  The guest raises the interrupt after an acquire load of it, so memory it
  reuses afterwards was already read.
- **GXSetDrawSync, GXGetDrawSync, GXReadDrawSync (PE token).** The same
  mechanism; the token value is published before the event counter. A read of
  a PE register first hands over what is captured and applies what is
  published, so a polling loop advances.
- **Guest reusing vertex or display-list memory without either.** Correct
  programs on hardware rely on the GPU having finished within the frame, at
  the latest by the retrace they wait for. The guest's thread therefore syncs
  when the VI raises a retrace interrupt, before the guest can see it. This
  bounds the worker's lag to one field. A program that reuses memory sooner
  than that without draw done or a token races on hardware too, but the
  window here differs from both hardware's and today's.
- **Idle guest.** A guest asleep in GXDrawDone runs its idle loop, and the
  idle skip would move its clock a whole field while the worker still had the
  command. The idle hook syncs first and does not skip if that delivered an
  event.
- **CP registers.** The status reads as 0 in both modes. The FIFO registers read
  as written, and the FIFO always as empty. Modelling them further must report
  what the worker has consumed, not what the guest has written.
- **Unlinked pipe.** While a program records commands (PI FIFO registers, CP
  control bit 4 clear), its bytes go to guest memory on the guest's thread and
  reach the worker only through a list call or a FIFO given to the GPU.
- **Reset and abort of the pipe** (GXAbortFrame) are not modelled in either mode.
- **TLUT loads** are decoded in command order by the worker. Texture decoding
  happens after a sync; as today, a palette reloaded between the end of a
  frame and its publication is the one the textures see.
- **Token or finish acknowledged while another is in flight.** A write to the
  PE status register clears only what has been applied; an event still in
  flight raises the interrupt again. Events between two ticks coalesce, as
  they do within one drain today. An earlier draw-done that nobody waited for
  can, if the worker lags, satisfy a later wait; hardware has the same
  behaviour, over a shorter window. The retrace sync bounds it.

## Hand-off and waiting

- Only aligned 32-bit loads and stores with acquire/release ordering cross
  cores. There is no read-modify-write atomic on these paths (Espresso's
  lwarx/stwcx. erratum). Cached memory is coherent between the cores.
- The guest hands over when 32 KiB are captured, after 32 ticks with less, on
  a PE register read and on every sync. The worker is woken on each hand-over
  and sleeps only when the ring is empty.
- A full ring makes the guest wait; no byte is dropped for lack of room in
  it. The worker's own buffer holds one command being assembled, and drops
  bytes (counted as lost) only where the synchronous capture would: a command
  larger than the buffer, or a stream stopped on a bad vertex format.
- The worker never waits for the guest, so waiting cannot deadlock.
- A sync ends when the ring is empty. The worker releases ring space only
  after decoding the bytes, so an empty ring means an idle worker.

## Shutdown and HOME

HOME stops the guest's thread at a frame boundary. That thread then syncs,
stops and joins the worker, and writes the result file from state only it
owns. In the background the guest stalls on full hand-off slots and the worker
sleeps on an empty ring. The worker never calls GX2.

## Decision

The worker is an option of `wii_gpu`, off by default: `run_guest` and the
recompiler simulator decode synchronously unless `WII_GX_THREAD` asks for a
pthread worker. `vm_test` starts it on core 0 (`VM_GX_CORE`) and falls back to
synchronous decoding if the thread cannot start; `VM_GX_THREAD 0` turns it
off.

## Consequences

- One more static ring and buffer (256 KiB each) and one more thread.
- The guest still waits for the worker at retrace, frame publication and GX
  sync points; the gain is the overlap between them, not the whole decode
  time.
- Timing of PE interrupts is no longer a function of the instructions run, so
  two runs with the worker may differ slightly. `WII_GX_THREAD=lockstep` syncs
  at every service and must match the synchronous run exactly.
- Only a console can show the gain, and that core 0 schedules the worker
  promptly next to Cafe OS.
