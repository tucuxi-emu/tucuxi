# vm_test — the Wii U VM host

The program that runs Wii software on the Wii U, "Tucuxi VM" on the Wii U Menu.
The [launcher](../launcher/README.md) starts it with the chosen program; opened
by itself it runs `test.dol`. It:

- maps guest MEM1 (24 MiB) at `0xA0000000` and MEM2 (64 MiB) at `0xA2000000`
  with `OSAllocVirtAddr` + `OSMapMemory`, falling back to flat heap buffers if
  the mapping is refused (`vm_memory` from the shared library in `lib/`);
- loads the program named in `sd:/wiiu/vm/launch.txt`, which the launcher writes
  ([ADR 0013](../../../docs/decisions/0013-launcher-hands-off-to-vm-test.md)), or
  `sd:/wiiu/vm/test.dol`; with neither it runs a built-in four-instruction
  program that writes 42 to `0x80001000`;
- plays the guest's sound on the TV and GamePad, and passes it Wii Remote or
  GamePad input;
- writes the halt reason, speed and other counts to `sd:/vm_test.txt`.

The machine itself (memory, vIOS and its devices, NAND, DOL loading, CPU)
and the frame loop (GX device, pacing, GX2 presentation) come from the
`tucuxi_vm` and `tucuxi_vm_gx` libraries in [`lib/`](../../../lib/README.md);
`source/main.c` holds only the harness: the fallback program, when to stop,
the status colours and the result file.

`vm_test` is also the **full Wii to Wii U graphics path** (built from
`gxToGx2/`):

- the guest runs on its own thread (`vm_runner`): on core 2 with the
  interpreter, on core 1 with the recompiler. The main thread keeps ProcUI and
  GX2 on core 1 and presents; completed frames are handed over
  at frame boundaries, and the guest waits when two are already waiting, so
  it is paced like a Wii game waiting for vsync (at most one frame per
  display refresh);
- its GX commands go through the `wii_gpu` device: capture and the pixel engine
  interrupts `GX_DrawDone` waits for on the guest's thread, and decoding
  (following display lists into guest memory) and frame building in clip space on
  core 0 ([ADR 0016](../../../docs/decisions/0016-gx-decoding-on-another-core.md));
- each completed guest frame is drawn with GX2 on the TV and the GamePad, the
  part the guest copied to its XFB (usually 640x480) filling a 4:3 picture. Once the
  compile thread is ready, draws use their generated TEV shaders, textures (decoded on the guest thread at the
  handoff, and only when the renderer does not already hold the image),
  depth test and blending; until a draw's shader is compiled it uses the
  fixed position/colour shader. Culling waits for `tools/wiiprogs/gx_cull`
  to fix the front face on hardware. `vm_shaders.txt` ends with `draw`
  and `phases` lines: TEV and fallback draws, texture problems and cache
  counts (`texture_hits`, `uploads`, `reuses`, `evictions`, and `mips`, which is 0 until
  smaller texture levels are uploaded), and the
  longest time in each phase of a refresh.

The console is replaced by the picture. Messages go to UDP logging
(`WHBLogUdp`) and the result file; the background shows the VM state: blue
while the guest runs, green after it exits through `sc` (the test programs'
exit, with the marker in r0; other `sc` calls go to the guest, as libogc's
hardware sync needs), red if it stopped any other way, grey when no DOL was found and the fallback program ran. In this
mode the result file gains a `gx` line with primitive, vertex, display-list,
draw-done and frame counts. Its `perf` line's `refreshes` counts the
display refreshes that passed while the guest ran; `redraws_skipped` on the
`threads` line says how many of them kept the last picture. Leaving
through the HOME Menu still writes the file, with `halt=step-limit`. The guest has no instruction budget: it runs
until it exits or is closed from the Wii U HOME Menu. The GamePad's TV button
is the guest's Wii Remote HOME. A `threads` line says where the guest
thread's time went: `frame_ms` running the guest, then waiting for
a free handoff slot, copying frames (microseconds) and the log callback.

## Settings

`vm_test` reads `sd:/wiiu/vm/config.ini` once, before the guest starts, and
writes it with the defaults when it is missing
([docs/configuration.md](../../../docs/configuration.md)). The `config` lines in
`vm_test.txt` show whether the file was read, the settings in use and any
mistakes with their line numbers.

## Shader compile benchmark

Built with CafeGLSL (the build image has it), `vm_test` also measures the
shader compile thread on real TEV shaders from the generator
(`gx/tev_glsl.h`). At boot it queues 58 distinct shaders through the shader
table: two dialect probes (a trivial GLSL 3.30 shader, and a GLSL 4.50 one
with explicit bindings), every libogc `GX_SetTevOp` preset alone and in four
two-stage pairs, and chains of 1 to 16 textured stages, three variants each
(`source/shader_bench.c`). They compile on the compile thread, on core 1
below the main thread, while the guest runs; with the recompiler the guest
takes core 1, so the compile thread moves to core 2. At exit, `sd:/vm_shaders.txt`
records the compiler version, its init time, each probe's result, the
average and longest compile for 1, 2, 4 and 8 stages, the totals, malloc's
memory use, both thread priorities, how presenting fared during and after
the compiles, and the first failure's compiler log if any shader failed.

Measured on a retail Wii U (2026-12-14): all 58 compile; 1, 2, 4 and 8
stages take about 9.4, 15.2, 31.6 and 65.3 ms (roughly 1.4 ms plus 8 ms per
stage), 3.5 s for the set, with no late refresh while compiling.

The compiled shaders are kept in `sd:/wiiu/vm/shader_store.bin`, so the next
run loads them (about 60 ms warm, 550 ms cold) instead of compiling them
(3.5 s); `vm_shaders.txt` gets a `store` line, and each run's is also
appended to `sd:/vm_store_log.txt`. Delete the store file to measure
compiling again.

## Build

```sh
./build.sh
```

The script mounts the repository root because the app links the libraries in
`lib/`, which build the shared `cpu/` and `gxToGx2/` sources (override the
paths with `CPU_DIR`, `LIB_DIR` and `GXTOGX2_DIR`). Outputs
`build/vm_test.rpx` and `build/vm_test.wuhb`.

## Run

Copy `build/vm_test.wuhb` to `sd:/wiiu/apps/` and open it from the Wii U Menu
(Aroma), directly or through the launcher. Build with `TUCUXI_RECOMPILER=1 tools/wiiuprogs/vm_test/build.sh` to
run guest code through the block recompiler; without it the interpreter is
used. Instructions without a native form run inside blocks through the
interpreter; the build logs `vm_test: recompiler enabled` at startup. The
result file then has three more lines:

- `recomp`: instructions run as native code, by the interpreter helper inside
  blocks and by dispatcher interpreter steps (`no_block` for unknown
  encodings, `events` for interrupt delivery, `full` for a full cache), the
  native percentage and the block cache use;
- `recomp_helper`: the operations most often run by the helper, as
  `mnemonic=count`;
- `recomp_interp`: the same for dispatcher interpreter steps.

To run the Phase 1 guest fixture instead of the fallback:

```sh
cp cpu/tests/guest/start.dol /path/to/sd/wiiu/vm/test.dol
```

Expected output with the IPC fixture (`sd:/wiiu/vm/test.dol`):

```
vm_test: memory mapped
vm_test: loaded sd:/wiiu/vm/test.dol
vm_test: halt=sc pc=80003210
vm_test: r3=00000001 mem=00000001 00000000 00000001 00000002
```

fd=1, open result=0, ES title id `00000001:00000002`.

With the Phase 2 fixture instead, the result is `r3=0000002A` and
`mem[80001000]=0000002A`.

To see the graphics path, build the spinning triangle and copy it in:

```sh
tools/wiiprogs/gx_libogc_spin/build.sh
cp tools/wiiprogs/gx_libogc_spin/gx_libogc_spin.dol /path/to/sd/wiiu/vm/test.dol
```

Expected, on both screens: a red, green and blue triangle turns for 3,600 frames
(a minute at 60 Hz if the guest keeps up), then the background turns green,
because the guest exited through `sc`, and the last frame stays. The host
equivalent is `cpu/build/run_guest gx_libogc_spin.dol 2000000000`.
`gx_libogc_triangle` draws one frame, but it sets up no TEV, so its triangle turns
black when the TEV shaders are ready ([why](../../wiiprogs/gx_libogc_triangle/README.md)).

If the mapping fails, the first line says `flat`; the result should be identical. If the DOL is missing or malformed, the fallback program runs.

The same fields are written to `sd:/vm_test.txt`, so a hardware run leaves a
file to copy back.

## Profile

With the recompiler, `vm_test` also writes `sd:/vm_profile.txt` when the guest
stops (`vm/profiler.h`). `profile_total` is the share of time in each kind of
work: `native` recompiled code, `helper` instructions that run in C, `memory`
accesses outside RAM, `dispatch` finding the next block, `devices` and `gx`
the device tick and graphics decoding, `draw` the presenting thread. The
`window` lines give the same for every 10 seconds with the guest's speed, so a
menu and a level can be told apart. `profile_native` lists where chains of
blocks began, not where the time went inside them; the `block` lines estimate
that from run counts and code size.
