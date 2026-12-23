# TODO and project status

Updated: 2026-12-22 (0.4.0)
Baseline commit: `12c14d5` (merge of the 0.4.0 homebrew ratings)
Latest successful CI run: 180 (host checks, Wii and Wii U builds)

This is the detailed working checklist; [`roadmap.md`](roadmap.md) is the
overview, organized into milestones that match the GitHub milestones. The
weighted percentages live in
`docs/progress.json` / `docs/progress.md`; this file records what is actually
usable, what is in the working tree, and what must happen next.

## Current status

### Proven working

- Host CPU VM with guest memory, DOL/ELF loading, virtual supervisor,
  exceptions, decrementer and PPC interrupt delivery.
- Unmodified libogc reaches `main`. The probe opens `/dev/es`, calls
  `ES_GetTitleID`, exits through `sc`, and reports:
  - descriptor `2`
  - result `0`
  - title id `00000001:00000002`
- IOS IPC mailbox, async completion, PI/ACR interrupt handling, ES open/close
  and `ES_GetTitleID`.
- DSP bootstrap registers, pinned devkitPro builds, GX2 triangle smoke test,
  Wii U VM host and hardware probe fixtures.
- 437 host C tests, 177 GX tests and 39 Python tests pass.
- LibreShop 0.2 installs an app on a retail Wii U, and the app starts from
  the launcher (2026-12-21).
- 16 of the 20 programs on the [homebrew list](homebrew.md) are usable on a
  retail Wii U (2026-12-22).

### Integrated since the previous status snapshot

- `gxToGx2` capture work is committed:
  - write-gather pipe capture at `0xCC008000`;
  - command-processor MMIO hook;
  - streaming FIFO decode with consumed-byte reporting;
  - 39 host decoder/capture tests.
- Parent `wii_ios` Broadway MMIO hook routes `0xCC000000`–`0xCC00FFFF` accesses
  to the GX capture layer and has a regression test.
- `run_guest` attaches the GX capture hook and prints a command histogram.
- `gx_raw_triangle` emits a real guest CP/VAT/triangle stream; the host
  captures 64 bytes and decodes two CP commands, one primitive and three
  vertices.
- `gx_packet_builder` normalizes that triangle into a `gx_draw_packet` with
  three positions and RGBA colours.
- `gx2_replay` builds a fixed-shader GX2 target with the normalized packet's
  vertex layout.
- `gx_libogc_triangle` completes `GX_Init` on the host and its command stream
  decodes. The old "re-sending GX state" loop was a guest panic caused by
  `psq_l` being decoded as `lswi` (clobbering r13) plus `fmul` reading frB;
  both are fixed. With the paired-single ALU and the PE finish interrupt on
  PI cause bit 10, the fixture now draws, `GX_DrawDone` returns and it exits
  cleanly.

### Current checks

`tools/check.sh` passes: 437 C tests, 177 GX tests, 39 Python tests and
Doxygen.

### Open after 0.3.0

- [x] Survey the [homebrew list](homebrew.md) for 0.4.0 on the host VM.
- [x] Decode GX commands 0x44 and 0x48 as one byte, and correct the test that
      expected five.
- [x] Find why SnakeWii and 240p Test Suite stop: their libogc checks SD card
      buffers against the end of MEM1 at `0x80003108`, which was 0.
- [ ] Find why FCE Ultra GX and SuperTux stop.
- [ ] Find what makes some parts of 240p Test Suite slow (44-96% of a Wii).
- [ ] SnakeWii drops sound on a Wii U (`audio dropped=8298` in 24 s).
- [x] Wii-Tac-Toe's graphics break up in its menu: single-precision results
      left ps1 stale, so its rotation matrices were wrong. Fixed and checked on a Wii U.
- [ ] Wii-Tac-Toe runs at 1 to 53 fps on a Wii U, 4.5 on average, with the
      CPU 99% busy. It averages 3 million instructions and 4,000 GX points a
      frame, so it probably draws its text one pixel at a time.
- [ ] Check a real Wii Remote's acceleration and infrared dots on a Wii U
      with `wpad_test`; the GamePad's touch and tilt work.
- [x] Play sound on a Wii U. OpenHCL, at half of full speed, was choppy until
      its sound was stretched (`wii/audio_stretch.h`): 273 restarts in 78 s
      became 12 in 57 s.
- [x] Listen to Tetwiis on a Wii U: its music plays.
- [ ] Listen to the sound after the HOME Menu.
- [x] Emit the remaining common integer forms natively: `mulhw` alone was 48%
      of OpenHCL's helper calls. On a Wii U OpenHCL went from 9.3-9.8 to 12.2
      MIPS and from about half to 73% of full speed.
- [x] Scalar floating point runs on the host FPU (ADR 0009): 80% fewer helper
      instructions in Tetwiis on the host.
- [x] Run `fp_probe` on a Wii U: the native forms work (ADR 0009).
- [x] Measure Tetwiis on a Wii U with native floating point: 43.4 MIPS, 22.1
      fps, 43% of full speed over 32 s (26.0, 16.3 and 29% before, over a
      longer run and perhaps other scenes).
- [x] Measure OpenHCL the same way: 27.8 MIPS, 57.9 fps, 97% of full speed over
      323 s, at 95% or more in 138 of 161 intervals; it leaves the guest's
      core about 45% idle.
- [x] Guest GPRs stay in host registers within a block (ADR 0009).
- [ ] Measure the GX worker on a Wii U: the `gx_thread` line in `vm_test.txt`,
      and the speed with `VM_GX_THREAD` 0 and 1.
- [ ] Measure the emitter's `optimise` flags on a Wii U; then consider caching
      FPRs and shorter slow paths.
- [x] Tetwiis on a Wii U with all five speed changes (2026-12-22): play runs at
      72% of a Wii on average (54-93%), against 45% (35-55%) before; 65 MIPS
      against 40; no sound samples dropped. The GX worker cost the guest 0.2%
      in waits.
- [x] Chains go through indirect branches (`bclr`, `bcctr`, `bcctrl`) with a
      jump table (ADR 0009). In that profile dispatch 12.4%, devices 8.8% and
      GX 5.4% were mostly the cost of leaving a chain (216M dispatches, 6.5
      blocks each).
- [x] The carry-in arithmetic and `lhaux rX,rA,rX` run natively: 19% of
      Wii-Tac-Toe's time on a Wii U was their interpreter calls.
- [ ] Measure the jump table on a Wii U with Tetwiis and Flappy Wii (35% of a
      Wii without it).
- [ ] `psq_st` still takes 3% in the helper: find which form it is (integer
      type, or the GX pipe).
- [x] Profile Tetwiis with `sd:/vm_profile.txt` (`vm/profiler.h`): the menu runs
      at 15% of a Wii (48% recompiled code, 22% GX decoding, 12% device
      ticks), play at 55% falling to 35% (33% recompiled code, 22% helpers,
      nearly all paired singles, 15% device ticks, 11% GX decoding).
- [ ] Correct the interpreter where `fp_probe` showed it wrong: rounding
      mode, NaN results, the 25-bit C operand, FX/FR/FI (ADR 0009).
- [x] Paired singles run natively (ADR 0009).
- [x] `fp_probe` on a Wii U (2026-12-22): apps can run paired singles, and
      float `psq_l` matches in every case. Moves, merges and `psq_st` differ
      only for denormals and signalling NaNs, which the interpreter built for
      the Wii U changes and the hardware keeps.
- [ ] `ps_cmp*` in the interpreter copies XER[SO] into CR and leaves FPCC
      alone, unlike the architecture.
- [ ] Then the SPR and MSR moves, which are next in the reports.
- [ ] Make ClassiCube playable: 2-16% of a Wii in a world on a Wii U, about
      137,000 vertices a frame; publishing and drawing pictures take 55% of
      the time, menu included.
- [ ] Run `divw` natively: its helper takes 44% of the time in BetterPii on a
      Wii U, which runs at 7% of full speed (5.7 billion calls in 31 minutes;
      the report showed 1.4 billion because its 32-bit run counter wrapped).
- [x] Direct RAM path (`wii_mem_ram()`): on a Wii U OpenHCL went from 12.2 to
      13.2 MIPS and Tetwiis from 13.2 to 16.8, in different scenes.
- [x] RAM accesses emitted inside the block, and flushing only new code: on a
      Wii U OpenHCL went from 13.2 to 25.0 MIPS and ran at 96% of full speed
      for 409 s, at 95% or more in 162 of 204 two-second intervals.
- [x] Measure the same with Tetwiis: 26.0 MIPS, 16.3 fps, 29% of full
      speed. Its menu decodes MP3 through a floating-point equaliser.
- [x] The presenting thread shares core 1 with the guest and outranks it, and
      redrew both screens each refresh even without a new frame: 22.7 s of
      409 s with OpenHCL. It now skips the redraw when nothing changed.
- [ ] Measure `draw_ms` again on a Wii U.
- [x] A settings file for the GamePad's buttons, sticks and orientation
      (ADR 0017), tested on the host.
- [x] The settings file is created and read on a Wii U.
- [ ] Check on a Wii U that sideways tilt feels right.
- [ ] Settings for one program, so that one can do without the Nunchuk.
- [ ] Wii MotionPlus in the virtual remote, for the gyroscopes of the GamePad
      and of real remotes.
- [ ] LibreShop 0.3 stops at "Network configuration failed" on the host VM;
      it opens `/dev/net/ip/top` twice and vIOS refuses the second.
- [ ] A server that closes a download and then resets it can still look like
      a failed download to a slow guest (LibreShop then skips extracting).
      Report the end of the stream when the peer had already closed it.

## Completed — GX capture foundation

- [x] Fix `capture_trace_counts_classes` and make the GX decoder test fixture
      encode a real position/VAT state.
- [x] Add the capture coverage:
      - partial command retained across drains;
      - overflow accounting;
      - pipe slot mask and unsupported accesses;
      - CP read behavior;
      - trace counts for CP/BP/XF/display-list/primitive commands.
- [x] Run `gx_to_gx2_tests` to 39/0 and run the parent `tools/check.sh`.
- [x] Commit the GX submodule capture implementation and update the parent
      submodule pointer.
- [x] Commit the parent Broadway hook with a regression test proving that
      `0xCC008000` routes to GX while IOS, IRQ and DSP accesses still route to
      their existing handlers.
- [x] Re-run CI and update `docs/progress.json` if the capture item becomes
      genuinely usable.

Exit criterion: `tools/check.sh` is green, the GX capture tests pass, and a
guest write to the write-gather pipe produces an ordered captured byte stream.

## P1 — first end-to-end GX triangle

- [x] Add a raw guest GX stream fixture that reaches `sc` and captures a
      triangle.
- [x] Normalize CP state and primitive commands into a draw packet.
- [x] Add a fixed-shader GX2 target and build it with the pinned toolchain.
- [x] Verify the serialized packet target renders on Cemu 2.6 (TV and GamePad).
- [x] Replace the raw fixture with a libogc GX triangle.
      `gx2_replay`'s content is now a frame captured from
      `gx_libogc_triangle` (packet version 2, clip space).
- [x] Live guest-to-GX2 path: `wii_gpu` device, XF position transform,
      frame building and the `vm_test` GX2 renderer. Cross-build verified.
- [x] Run the live path on hardware: `vm_test` with `gx_libogc_spin` drew
      all 3,600 frames on a retail Wii U, and its result matched the host run.
- [x] Measure guest frame rate on hardware: the spin holds 60 fps, and
      `gx_cpu_bench` measured the interpreter at 3.98 MIPS (7.45 fps).
- [ ] Indexed vertex attributes (guest arrays), lighting, TEV lowering,
      textures, blending, z/cull/scissor state and EFB/XFB copies.
- [x] Load a serialized packet from target content instead of an embedded
      table.
- [ ] Capture the full libogc FIFO/display-list stream and replay it through
      GX2 in the target app.
- [ ] Compare the result on Cemu and Wii U against the GX fixture reference.
- [ ] Add the fixture to the hardware test kit only after the host trace and
      Cemu replay are stable.

Exit criterion: a triangle emitted by guest GX code is rendered through GX2
without a hand-written per-application renderer.

## P1 — GX state and vertex coverage

- [ ] VCD/VAT decoding for position, normal, colors and texture coordinates.
      Direct attributes decode to floats (`gx_vertex_decode`, 50 GX tests).
- [ ] Direct and indexed attributes, 8/16-bit indices, array stride/base.
      Indexed attributes resolve from guest arrays through a memory callback
      (`gx_vertex_decode_indexed`, `gx_frame_builder_set_memory`), including
      index-3 normals; `wii_gpu` supplies guest RAM and the
      `gx_libogc_textured` fixture draws indexed geometry with 0 dropped draws.
      Not done: Dolphin's skip of position index 0xFF/0xFFFF (unverified).
- [ ] Fixed-point conversion and normalized attribute formats.
      Done for direct components and all six color encodings; byte-dequantize
      and reserved float encodings 5-7 are handled, not hardware-verified.
      s8 and s16 normals now scale by their fixed 6- and 14-bit fractions
      (issue #7), direct and indexed.
- [ ] Indexed triangle, quad, strip, fan, line and point primitives.
- [ ] Matrix index attributes and transform uniforms.
- [ ] Primitive winding, culling and vertex-cache invalidation behavior.

Exit criterion: colored and textured indexed geometry matches the reference
for every supported GX vertex format.

## P1 — TEV, textures and raster state

- [ ] TEV state normalization: stage count, color/alpha selectors, operations,
      constants, bias/scale/clamp and compare modes.
      BP shadow done (`gx/bp_state.h`: gen mode, 16 stages, orders, konst
      selects, swap tables, TEV/konst registers, BP mask). Each frame draw now
      carries this as a `gx_draw_state`, with texgen-generated texture
      coordinates per vertex (packet version 3, issue #1); not yet lowered.
- [ ] Pixel-shader generation for the first one/two-stage cases. Approach
      proposed in ADR 0004: GLSL generated per TEV state, compiled on the
      console with CafeGLSL, with precompiled fallbacks. The cache around it
      is in place on the host: shader IDs, the table and compile FIFO, and
      the SD store format (`gx/shader_*.h`), and on the Wii U the compile
      thread with CafeGLSL, measured in ADR 0004. The generator
      (`gx/tev_glsl.h`) writes integer GLSL for any shader ID, and `vm_test`
      draws with it on a Wii U (textures, depth, blending; culling and logic
      op not yet) Compiled shaders are kept on the SD card
      and loaded at boot (the shader store); loading could start before the
      compiler's own start-up to hide a cold card.
- [x] Texture formats: I4, I8, IA4, IA8, RGB565, RGB5A3, RGBA8, CI4, CI8,
      CI14X2, CMPR (`gx/texture.h`, decode to linear RGBA8, host-tested).
- [ ] GX tiling/palette decode and GX2 surface upload. Decode done, and TLUT
      loads copy palettes into a TMEM shadow that colour-indexed textures
      decode from (`gx_frame_builder_decode_texture`, issue #6). Images are
      decoded once and kept across frames (`gx/texture_cache.h`,
      `gx_frame_textures_build_cached()`), and only new ones are uploaded;
      mip level sizes and offsets decode any guest level
      (`gx_texture_decode_level()`, issue #8), while upload still generates
      the pyramid from level 0. Guest writes to texels are only caught for
      TLUT reloads, else via `vm_display_invalidate_texture()`.
- [ ] Sampler translation: wrap, filter, mipmaps, LOD and anisotropy.
      Wrap, mag/min filter and LOD clamps are applied; level 0 is uploaded
      until the GX2 mip arena (surface.mipmaps, per-level pitch/offset) is
      implemented. Anisotropy, the min filter's mip-vs-linear detail and GX's
      LOD bias are not.
- [ ] Point and line sizes (BP 0x22): every point and line is one EFB pixel
      thick, which is the usual size.
- [ ] Raster state: depth, cull, blend, alpha test, logic op, dither and
      scissor. Depth, blend and alpha test reach GX2; culling is translated
      (`gx/cull.h`) but stays off until `tools/wiiprogs/gx_cull` fixes the
      front face on a console.
- [ ] EFB color/depth buffers, EFB copy to texture and EFB copy to scanout.
      BP 0x49-0x52 is decoded into `gx_frame.copies` (draw order included),
      and `gx_efb_copy` emits a texture copy and a display copy. ADR 0010
      chooses an offscreen 640x528 EFB, texture aliases by destination
      address and presentation copies. Colour copies to a texture at full
      size work (Wii-Tac-Toe on a Wii U, 2026-12-22); half-size,
      intensity and depth copies, and writing copies to guest memory, do not.
- [ ] XFB/VI presentation path and GamePad output. The VI device, retrace
      interrupts and XFB decoding work on the host (`WII_XFB_DUMP`); libogc
      console programs show their text. On the Wii U (2026-12-16) the
      threading demo's console shows on the TV and GamePad at 1x through
      the shader-free XFB path. On 2026-12-18 `console_demo` kept 60 Hz
      guest time but the XFB path showed only about 23 pictures a second
      (as before). GX pictures were stretched on a 16:9 TV and showed the
      EFB's unused lines; they are now placed at 4:3 (`gx/screen.h`),
      checked on a Wii U with a 720p TV. The bars show the blue debugging
      background; make its colour a setting later. The TV showed no picture for XFB
      programs from 0.2.0 until 0.2.1 (the EFB scan-out covered it); fixed
      and checked on the TV and GamePad. Next: EFB-to-XFB copies for GX programs,
      and leaving CPU time for system threads (FTP stalls while vm_test
      runs).

Exit criterion: a textured, blended quad and a depth-tested scene render with
the same visible state as the GX reference.

## P1 — CPU completeness for real software

- [x] Basic double/single arithmetic, fused multiply-add, unary operations,
      compares, conversions and FPSCR status.
- [x] Exact `fres`, `frsqrte`, `ps_res` and `ps_rsqrte` estimates from
      Broadway's table, with the invalid-operation and zero-divide FPSCR
      sub-bits those instructions can raise.
- [x] Enabled-exception traps (`VE`, `OE`, `UE`, `ZE`, `XE` with
      MSR[FE0/FE1]), and `FEX` as the enabled-exception summary.
- [x] Overflow, underflow and inexact FPSCR status for scalar
      single-precision results, and overflow status for double arithmetic.
- [x] Paired-single FPSCR status: per-lane OX/UX/XX, invalid operations and
      zero divide, from double intermediates.
- [x] Double-precision underflow and inexact status, with TwoSum and Dekker
      error-free transforms for arithmetic and fused operations.
- [x] Paired-single arithmetic, compares, loads/stores and quantized formats.
      The opcode-4 ALU, indexed `psq_*x` forms and `dcbz_l` are implemented;
      `gx_libogc_triangle` now reaches its draw and emits a primitive.
- [ ] Guest threading and scheduler hardening beyond the current libogc
      `main` probe.
- [ ] Dynamic binary translation and performance work after interpreter
      correctness. ADR 0009 (proposed) and the portable front end
      (`cpu/src/recomp.c`: block discovery and classification, 16 host tests)
      are in place. `codegen_probe` passed on a retail Wii U (2026-12-14):
      a 32 MiB area at 0x01800000 on core 1 executes generated code through
      the RW/RX path (OSCodegenCopy itself returned false). The stage-c
      emitter (`cpu/src/recomp_emit.c`, 15 host tests) passed `recomp_probe`
      on hardware (32 words, zero GPR mismatches, correct PC). Compares, CR
      and conditional branches are implemented and host-tested (169 C tests
      total); the probe now checks those too. Common integer loads and stores
      use fault-aware helpers, and the probe has a memory block. Next: the
      block cache and dispatcher are in `vm_recomp`; the probe's loop block
      checks them, and a 1,000,000-iteration loop measures throughput on
      hardware. `vm_test` can use the dispatcher (`TUCUXI_RECOMPILER=1`) with
      interpreter fallback and block-boundary ticks. The first
      `gx_cpu_bench` hardware run with the recompiler was about 1.6 times
      the interpreter (6.39 MIPS, 12.11 fps), because blocks ended at every
      floating-point and SPR instruction. Instructions without a native
      form now run inside the block through `wii_cpu_execute` (stage f
      started), and `vm_test` reports where instructions ran; the host
      estimate for `gx_cpu_bench` was 85% native, 15% helper (almost all
      FP), and the hardware run matched it at 12.89 MIPS, 24.45 fps (3.2
      times the interpreter). FP loads and stores and `subfic` are now
      native; the host estimate is 92.9% native, the rest FP arithmetic,
      and that build ran at 13.75 MIPS, 26.07 fps. Blocks now chain while
      a budget lasts, and blocks count their own runs: 22.39 MIPS, 42.47
      fps on hardware (5.6 times the interpreter). RAM accesses
      and scalar FP arithmetic are native since (ADR 0009, "Floating point").
      Baseline (`gx_cpu_bench`, 2026-12-13): the interpreter runs at about
      42 MIPS on an x86 host and 3.98 MIPS on a retail Wii U, about 310 host
      cycles per guest instruction, with 98.75% of the time in the
      interpreter. A real Broadway is a 729 MHz core, so the Wii U build needs
      a recompiler; Espresso shares Broadway's ISA (paired singles included),
      so most guest instructions could be copied through unchanged.
- [x] Self-contained REL modules: `tools/relbuild.py` turns a freestanding
      module ELF into a REL (section table, delta-coded relocation lists and
      imp table), and `tools/wiiprogs/rel_probe` links and calls it under
      `run_guest`, covering ADDR32, ADDR16_LO/HI/HA, ADDR24, REL24, ADDR14
      and REL14. Imports, exports by name and `OSLinkFixed` are not done.
- [ ] Apploader and disc boot metadata.

Exit criterion: a non-trivial Wii homebrew application runs for multiple frames
without interpreter faults or scheduler stalls.

## P1 — IOS services needed by games

- [x] `/dev/fs` and NAND files on a host directory (ADR 0005): ISFS ioctls,
      descriptors with read/write/seek, path rules, and a generated SYSCONF
      and setting.txt (`cpu/tests/guest/isfs_probe`). Not yet: owner and
      permission checks, attributes that persist across runs, a hardware run.
- [x] `/dev/di` over a raw disc image: ReadDiskID, Read, UnencryptedRead
      (system area only) and the drive-state commands. Not yet: partition
      opening, AES/ticket decryption and WBFS containers.
- [ ] SDIO and USB storage. The front SD slot (`/dev/sdio/slot0`) holds a
      FAT32 card built from a host folder and synced back at exit (ADR 0012):
      `sd:/wiiu/vm/sd/` on the Wii U, `WII_SD_ROOT` in `run_guest`. libogc's
      SD driver and libfat read, write, rename and delete through it
      (`cpu/tests/guest/sd_probe`). The launcher lists `sd:/apps` and starts
      each app with the Homebrew Channel's `argv` (`cpu/tests/guest/argv_probe`).
      Not yet: USB storage.
- [x] Network sockets: `/dev/net/ip/top` TCP and UDP over host sockets, with
      `/dev/net/ncd/manage` link status and MAC and `/dev/net/kd/request`
      NWC24 startup, so the libogc startup chain and `if_config()` complete
      (ADR 0011). A libogc fixture drives `net_init_async()`, `if_config()`
      and a TCP echo; the blocking `net_init()` works since IOS replies take
      `WII_IOS_REPLY_LATENCY` (LibreShop initializes its network). The Wii U
      build uses the same backend over wut/nsysnet, verified on hardware
      with LibreShop and `net_probe`. `SO_GETHOSTBYNAME` resolves through
      the host, and calls on blocking sockets are held until they complete,
      so LibreShop downloads its repository and installs apps. Not yet:
      `poll` timeouts and `/dev/net/wd`.
- [ ] AI, VI and DSP services. AXWii command lists run and mix PCM16, PCM8 and
      ADPCM voices (`cpu/src/ax.c`); AI DMA playback and GameCube AX lists are
      still open.
- [x] Host-side WPAD input model with four slots, button edges, accelerometer,
      IR pointer, extensions and battery state.
- [x] Internal `/dev/wpad` vIOS probe plus a libogc guest fixture. This tests
      the model through the IPC mailbox, but is not the retail BTE/WPAD ABI.
- [x] Native `padscore` WPAD backend in `vm_test`, feeding the same model from
      the Wii U OS. Target build verified; physical input is unverified.
- [x] Emulated Bluetooth dongle at `/dev/usb/oh1/57e/305` with an HCI
      controller (ADR 0003). libbte's InitCore, ApplyPatch, InitSub and
      ReadStoredLinkKey complete (`cpu/tests/guest/bte_init`).
- [ ] Real guest WPAD path: a virtual Wii Remote that connects to the
      controller, L2CAP control and interrupt channels, and HID reports fed
      from the `wii_wpad` model. The host path works: `wpad_pair` reaches
      `WPAD_STATE_ENABLED`, `WPAD_StartPairing` finds the remote,
      `WPAD_Probe(0)` returns `WPAD_ERR_NONE` and reports carry the injected
      buttons. The virtual remote is paired (SYSCONF `BT.DINF` and the
      controller's link key) and reconnects as a real one does: it pages the
      console and opens its HID channels. A WiiWare title (SDK WPAD) keeps it
      connected, sets report mode 0x31 and sets up the speaker (2026-12-17,
      host). Still open: the same run on a retail Wii U, and checking that
      the title reacts to buttons.
- [ ] GamePad as a Wii Remote. `vm_test` attaches the virtual remote and
      feeds slot 0 the GamePad's buttons when no real remote holds channel 0.
      On a retail Wii U (2026-12-17) `wpad_test` pairs and shows the GamePad's
      buttons. The guest clock then advanced one timebase tick per
      instruction (now one per `WII_CPU_INSTRUCTIONS_PER_TICK`, 8), so at
      first every guest frame was as slow as the CPU and input lagged.
      With idle skipping (the CPU jumps `b .`, and since 2026-12-18 the SDK's
      polling idle loop, to the next retrace) and
      real-time pacing in `vm_runner`, input feels instant with the
      recompiler (2026-12-17): over 26 s the guest CPU was busy 8.4% of the
      time. Next: poll padscore once per frame off the guest thread, then
      motion and mixing or switching between the GamePad and real Wii
      Remotes.
- [ ] ES titles, tickets and signature handling.

Exit criterion: the test corpus can open its normal files, read its disc
metadata and receive input without falling back to stubs.

## P2 — platform and tooling

- [ ] In-app debug server.
- [ ] Aroma and MCP bridge.
- [ ] Launcher UI. `tools/wiiuprogs/launcher` (issue #26, ADR 0008 and
      0013): lists the apps in the guest's `sd:/apps` by their meta.xml name
      and the DOLs in `sd:/wiiu/vm`, and hands the chosen one to `vm_test`
      (`sd:/wiiu/vm/launch.txt`), which comes back to the menu when the
      program stops. The GamePad or a Wii Remote works the menu (checked on
      a Wii U, 2026-12-22). Not yet: subfolders, ELF/REL, recent
      programs, per-program settings and disc images. The menu is drawn with
      GX2 (ADR 0018: icons, details, touch) and runs on a Wii U (2026-12-23).
- [ ] Hardware test-kit batching so one trip covers several milestones.
- [x] CI coverage for GX: gxToGx2 is part of the repository, so CI builds and
      tests it and builds the graphics `vm_test`.
- [ ] Keep the progress manifest and phase documents current with each
      capability commit.

## Progress model

Current weighted manifest:

| Area | Score |
|---|---:|
| CPU core | 72.7% |
| Memory | 70.6% |
| Loaders | 58.3% |
| IOS emulation | 60.8% |
| GX to GX2 | 62.5% |
| Platform | 71.7% |
| Tooling and docs | 100.0% |
| **Overall** | **68.2%** |

The percentages count checklist items, not whether a game is playable. The
homebrew list has the playable programs. The rest of the GX renderer, retail
IOS services, REL loading, disc boot and recompiler speed are still open.

## Recommended next action

0.4.0 is released. 0.5.0 is about graphics: work through the
[graphics list](graphics.md), starting with a run of the `gx_cull` fixture on a
Wii U so that culling can be turned on.
Speed is not a release of its own: the [known slow spots](performance.md) are
fixed when other work reaches that part of the code.
