# Wii U Programs

Target-side test programs for Tucuxi, mirroring `tools/wiiprogs`. They build
with the pinned build container (`devkitPPC` + wut) and run on Wii U hardware
or Cemu.

- `gx2_triangle` — first GX2 smoke test: animated triangle, TV + GamePad, bundled
  GFD shader, `.wuhb` packaging.
- `gx2_replay` — draws a GX frame captured on the host, with a fixed shader.
- `cpu_probe` — reports the real virtual-mapping window, memory bounds and
  mapping behaviour the CPU-side VM design depends on.
- `priv_probe` — risky: tests whether app threads can trap-and-resume, execute
  privileged instructions, and recover from a DSI.
- `codegen_probe` — reports the codegen area, its core and whether generated
  PowerPC code can be copied and executed; answers the M2 recompiler's
  hardware question (ADR 0009).
- `recomp_probe` — runs five small integer, branch and memory programs as
  recompiled code and compares them with the interpreter.
- `fp_probe` — runs every natively emitted FP operation over a set of operands
  and rounding modes and compares results and FPSCR with the interpreter.
- `vwii_probe` — reads the channels in the console's Wii mode and checks whether
  its Wii keys can be read; for installing channels without a PC (ADR 0020).
- `disc_probe` — finds out whether a Wii disc in the console's drive can be read
  in Wii U mode (it cannot).
- `usb_probe` — lists the partitions of a USB drive and measures how fast it can be
  read, beside the SD card; for games on USB drives.
- `vm_test` — the VM host, "Tucuxi VM": runs a Wii program from the SD card with
  graphics, sound and input, and writes a report.
- `launcher` — the Tucuxi menu: lists apps and DOLs on the SD card and hands the
  chosen one to `vm_test` (issue #26, ADR 0013 and 0018).

Each program has its own `build.sh` and README. Keep the test programs
small: each exists to prove one layer works.
Code a program needs that is not specific to it (guest RAM mapping, for
example) goes in the `tucuxi_vm` library under [`lib/`](../../lib/README.md),
not in the program's `source/`.
