# Wii U Programs

Target-side test programs for Tucuxi, mirroring `tools/wiiprogs`. They build
with the pinned devkitPro container (`devkitPPC` + wut) and run on Wii U hardware
or Cemu.

- `gx2_triangle` — first GX2 smoke test: animated triangle, TV + GamePad, bundled
  GFD shader, `.wuhb` packaging.
- `gx2_replay` — fixed-shader GX2 target consuming the first normalized GX
  triangle packet.
- `cpu_probe` — reports the real virtual-mapping window, memory bounds and
  mapping behaviour the CPU-side VM design depends on.
- `priv_probe` — risky: tests whether app threads can trap-and-resume, execute
  privileged instructions, and recover from a DSI.
- `codegen_probe` — reports the codegen area, its core and whether generated
  PowerPC code can be copied and executed; answers the M2 recompiler's
  hardware question (ADR 0009).
- `recomp_probe` — emits one integer block, runs it from the codegen area and
  compares it with the interpreter; the first executable emitter check.
- `fp_probe` — runs every natively emitted FP operation over a set of operands
  and rounding modes and compares results and FPSCR with the interpreter.
- `vm_test` — Phase 2 VM host: maps guest RAM, loads a DOL from SD and runs the
  interpreter on hardware.
- `launcher` — the Tucuxi menu: lists apps and DOLs on the SD card and hands the
  chosen one to `vm_test` (issue #26, ADR 0013 and 0018).

Each program has its own `build.sh` and README. Keep these programs small: they
exist to prove a layer works before the `gxToGx2` translation layer depends on it.
Code a program needs that is not specific to it (guest RAM mapping, for
example) goes in the `tucuxi_vm` library under [`lib/`](../../lib/README.md),
not in the program's `source/`.
