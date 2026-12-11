# TODO and project status

Updated: 2026-12-11
Baseline commit: `4130b61` (`Run the unmodified-libogc probe through main`)
Latest successful CI run: 95 (host checks, Wii and Wii U builds)

This is the working roadmap. The weighted percentages live in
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
- 56 host C tests pass directly; the latest committed CI run passed.

### In the working tree, not yet committed

- `gxToGx2` capture work:
  - write-gather pipe capture at `0xCC008000`;
  - command-processor MMIO hook;
  - streaming FIFO decode with consumed-byte reporting;
  - capture tests.
- Parent `wii_ios` Broadway MMIO hook to route `0xCC000000`–`0xCC007FFF`
  accesses to the GX capture layer.
- These files are uncommitted and are not part of the latest CI run.

### Current red check

`tools/check.sh` currently fails in the GX submodule:

- `gx_to_gx2_tests` reports **39 tests, 4 failures**.
- All four failures are in `tests/test_capture.c`, test
  `capture_trace_counts_classes`:
  - drain status is not `GX_FIFO_OK`;
  - primitive count is not 2;
  - vertex count is not 3;
  - unknown-command count is not 0.
- The test stream appears to set CP VCD/VAT registers with the wrong CP
  sub-command bytes, so the position attribute is absent and the primitive
  cannot be sized. This is a fixture/decoder integration issue to fix before
  committing the capture work.

Do not use the current working tree as a release state until this is green.

## P0 — finish and merge the GX capture foundation

- [ ] Fix `capture_trace_counts_classes` and make the GX decoder test fixture
      encode a real position/VAT state.
- [ ] Add the missing capture coverage that the WIP expects:
      - partial command retained across drains;
      - overflow accounting;
      - pipe slot mask and unsupported accesses;
      - CP read behavior;
      - trace counts for CP/BP/XF/display-list/primitive commands.
- [ ] Run `gx_to_gx2_tests` to 39/0 and run the parent `tools/check.sh`.
- [ ] Commit the GX submodule capture implementation and update the parent
      submodule pointer.
- [ ] Commit the parent Broadway hook with a regression test proving that
      `0xCC008000` routes to GX while IOS, IRQ and DSP accesses still route to
      their existing handlers.
- [ ] Re-run CI and update `docs/progress.json` if the capture item becomes
      genuinely usable.

Exit criterion: `tools/check.sh` is green, the GX capture tests pass, and a
guest write to the write-gather pipe produces an ordered captured byte stream.

## P1 — first end-to-end GX triangle

- [ ] Add a small libogc GX fixture that initializes GX, sets a simple vertex
      format and draws a triangle.
- [ ] Capture its FIFO/display-list stream through the VM.
- [ ] Normalize CP state and primitive commands into a draw packet.
- [ ] Implement the first GX2 renderer path:
      - GX2 context on the renderer core;
      - fixed fetch shader and attribute streams;
      - fixed vertex shader;
      - fixed pixel shader;
      - one draw to a 640×528 offscreen color buffer;
      - copy to the TV/GamePad scan buffers.
- [ ] Compare the result on Cemu and Wii U against the GX fixture reference.
- [ ] Add the fixture to the hardware test kit only after the host trace and
      Cemu replay are stable.

Exit criterion: a triangle emitted by guest GX code is rendered through GX2
without a hand-written per-application renderer.

## P1 — GX state and vertex coverage

- [ ] VCD/VAT decoding for position, normal, colors and texture coordinates.
- [ ] Direct and indexed attributes, 8/16-bit indices, array stride/base.
- [ ] Fixed-point conversion and normalized attribute formats.
- [ ] Indexed triangle, quad, strip, fan, line and point primitives.
- [ ] Matrix index attributes and transform uniforms.
- [ ] Primitive winding, culling and vertex-cache invalidation behavior.

Exit criterion: colored and textured indexed geometry matches the reference
for every supported GX vertex format.

## P1 — TEV, textures and raster state

- [ ] TEV state normalization: stage count, color/alpha selectors, operations,
      constants, bias/scale/clamp and compare modes.
- [ ] Pixel-shader IR and Latte assembly generation for the first one/two-stage
      cases.
- [ ] Texture formats: I4, I8, IA4, IA8, RGB565, RGB5A3, RGBA8, CI4, CI8,
      CMPR.
- [ ] GX tiling/palette decode and GX2 surface upload.
- [ ] Sampler translation: wrap, filter, mipmaps, LOD and anisotropy.
- [ ] Raster state: depth, cull, blend, alpha test, logic op, dither and
      scissor.
- [ ] EFB color/depth buffers, EFB copy to texture and EFB copy to scanout.
- [ ] XFB/VI presentation path and GamePad output.

Exit criterion: a textured, blended quad and a depth-tested scene render with
the same visible state as the GX reference.

## P1 — CPU completeness for real software

- [ ] Complete floating-point and paired-single support.
- [ ] Guest threading and scheduler hardening beyond the current libogc
      `main` probe.
- [ ] Dynamic binary translation and performance work after interpreter
      correctness.
- [ ] Relocatable (REL) module loading.
- [ ] Apploader and disc boot metadata.

Exit criterion: a non-trivial Wii homebrew application runs for multiple frames
without interpreter faults or scheduler stalls.

## P1 — IOS services needed by games

- [ ] FS and NAND filesystem reads.
- [ ] DI and disc image access.
- [ ] SDIO and USB storage.
- [ ] Network sockets.
- [ ] AI, VI and DSP services.
- [ ] WPAD input bridge.
- [ ] ES titles, tickets and signature handling.

Exit criterion: the test corpus can open its normal files, read its disc
metadata and receive input without falling back to stubs.

## P2 — platform and tooling

- [ ] In-app debug server.
- [ ] Aroma and MCP bridge.
- [ ] Launcher UI.
- [ ] Hardware test-kit batching so one trip covers several milestones.
- [ ] CI coverage for the initialized GX submodule.
- [ ] Keep the progress manifest and phase documents current with each
      capability commit.

## Progress model

Current weighted manifest:

| Area | Score |
|---|---:|
| CPU core | 52.3% |
| Memory | 70.6% |
| Loaders | 41.7% |
| IOS emulation | 28.4% |
| GX to GX2 | 12.5% |
| Platform | 55.6% |
| Tooling and docs | 88.9% |
| **Overall** | **44.1%** |

The percentages count checklist items, not whether a game is playable. The
libogc `main` result is a major integration milestone, but the GX renderer,
retail IOS services, REL loading and DBT are still open.

## Recommended next action

Finish the capture fixture and make `tools/check.sh` green first. Then add the
GX triangle fixture and the fixed-shader GX2 replay. That produces the first
end-to-end graphics proof and a meaningful point for the next hardware test
trip.
