# Roadmap

Tucuxi is organized into milestones. Each has a goal, an exit criterion that
can be checked (usually on a retail Wii U), and a set of GitHub issues in the
milestone of the same name. M1 to M3 are independent and can progress in
parallel; M4 builds on all three, and M5 on M4.

The detailed working checklist is [`todos.md`](todos.md), and per-area
progress is in [`progress.md`](progress.md). This page is the overview.

| Milestone | Goal | State |
|---|---|---|
| [M0 Foundations](#m0-foundations) | Unmodified libogc homebrew runs and draws on a Wii U | done |
| [M1 Textured graphics](#m1-textured-graphics) | Textures, TEV and raster state reach the screen | started |
| [M2 Speed](#m2-speed) | A same-ISA recompiler; the CPU benchmark at 60 fps | started |
| [M3 Wii Remote input](#m3-wii-remote-input) | Guest WPAD reads a Wii Remote through the emulated Bluetooth stack | started |
| [M4 Homebrew compatibility](#m4-homebrew-compatibility) | Real open-source homebrew runs: threads, storage, audio | planned |
| [M5 Disc boot](#m5-disc-boot) | A disc image you own boots to its title screen | planned |
| [M6 First release](#m6-first-release) | Something people can install and use | planned |

## M0 Foundations

Done. The host VM runs unmodified libogc programs; `vm_test` runs them on a
retail Wii U with guest memory mapped through `OSMapMemory`; GX output is
captured, decoded and drawn with GX2 (a 3,600-frame spinning triangle at
60 fps, matching the host run exactly); IOS has an IPC mailbox, ES basics, an
emulated Bluetooth controller and a NAND filesystem; `gx_cpu_bench` measured
the interpreter at 3.98 MIPS on hardware.

## M1 Textured graphics

**Goal:** the GX state that almost every real program uses is drawn, not only
decoded. Texture decoding (all formats), indexed vertices and the TEV/BP
state shadow already exist on the host; none of it reaches GX2 yet.

**Exit criterion:** `gx_libogc_textured` (indexed geometry, an RGB5A3 and a
palette texture, `GX_MODULATE`, blending, depth test) renders on a Wii U and
matches the same program in Dolphin.

Main work: carry texture coordinates and per-draw state in frames; upload
textures and samplers to GX2; prototype TEV shaders as proposed in
[ADR 0004](decisions/0004-tev-on-latte.md) and measure them on hardware;
raster state; palette (TLUT) loads; EFB copies.

## M2 Speed

**Goal:** guest code runs near native speed on the Wii U. The interpreter
spends about 310 Wii U cycles per guest instruction, while games need a large
share of a 729 MHz Broadway. Because Espresso runs Broadway's instruction
set, a recompiler can copy most instructions through and rewrite only memory
accesses, branches, special registers and system instructions.

**Exit criterion:** `gx_cpu_bench` runs at 60 fps on a Wii U (at least
32 MIPS) with the same checksum as the interpreter, and the interpreter
remains the reference that every recompiled block is tested against.

Main work: profile and speed up the interpreter (it stays as the fallback and
the reference); find out how an Aroma application can generate and run code;
write the recompiler ADR; build a block recompiler for integer code, then
floating point and paired singles.

## M3 Wii Remote input

**Goal:** a guest program's own WPAD code (libogc's, and later a game's)
reads a Wii Remote. libogc's `WPAD_Init` already succeeds against the
emulated Bluetooth controller; no remote connects yet.

**Exit criterion:** a libogc program reads buttons, the accelerometer and IR
from a Wii Remote or the GamePad through `WPAD_ReadPending` on a Wii U.

Main work: a virtual remote that connects to the emulated controller, L2CAP
control and interrupt channels, and HID reports fed from the Wii U's input.

## M4 Homebrew compatibility

**Goal:** real open-source Wii homebrew, not only test programs, runs and is
playable.

**Exit criterion:** a maintained list of open-source homebrew (games, demos
and emulators) runs on a Wii U, tracked as compatibility issues.

Main work: guest threads and the scheduler; SD card access; audio (AI and the
DSP); video interface timing; the remaining FPU behaviour.

## M5 Disc boot

**Goal:** a Wii disc image the user dumped from their own disc boots.

**Exit criterion:** a retail game boots from an ISO or WBFS image to its title
screen. (The image is never part of the project or its tests.)

Main work: `/dev/di` over disc images, the apploader, ES titles, tickets and
contents, REL module loading.

## M6 First release

**Goal:** a tagged release that people can install and use without building
anything.

Main work: a launcher, settings, a compatibility list, release builds and a
changelog.

## How milestones and issues work

- Every issue that belongs to a milestone is in the GitHub milestone of the
  same name. Issues without a milestone are triaged later.
- Labels say the area (`area: cpu`, `area: gx`, ...), the kind of work, and
  whether it needs a Wii U (`needs hardware`) or a maintainer decision
  (`design decision`).
- A milestone is done when its exit criterion has been shown on hardware and
  recorded in [`todos.md`](todos.md).
- The milestone, label and starter-issue definitions live in
  [`tools/github/project.json`](../tools/github/project.json) and are applied
  with `tools/github/bootstrap.py`.
