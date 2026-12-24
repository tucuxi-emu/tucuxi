# ADR 0006 — Shared Wii U host code lives in `lib/`, not in `tools/`

Date: 2026-12-14
Status: accepted

## Context

`tools/` started as a place for scripts and small programs that each prove
one layer works (`gx2_triangle`, `cpu_probe`, `priv_probe`, ...). `vm_test`
outgrew that: its `main.c` held guest RAM mapping, NAND setup, the IOS tick,
performance accounting and the GX2 presentation loop, around 600 lines. That
code is not specific to a test harness. A launcher or a second Wii U program
would need the same pieces, and the only way to reuse them was to copy them.
With several agents adding to the programs, `tools/` was becoming the place
where VM host code accumulated without a structure.

`cpu/` is not the right home either: it is portable C99, built and tested on
the host by `tools/check.sh`, and must not depend on coreinit.

## Decision

Wii U host code that is not specific to one program lives in a top-level
`lib/` directory, built as the `tucuxi_vm` static library.

- Headers in `lib/include/vm/`, sources in `lib/source/`, mirroring
  `cpu/include/wii/` and `gxToGx2/include/gx/`.
- Public names use the `vm_` prefix to mark them as Wii U host code, distinct
  from the portable `wii_` VM.
- Programs in `tools/wiiuprogs/` link it with `add_subdirectory(${LIB_DIR})`
  and `target_link_libraries(... tucuxi_vm)`; `LIB_DIR` can be overridden like
  `CPU_DIR` and `GXTOGX2_DIR`.
- Code moves from a program into `lib/` unchanged first; behaviour changes
  come in separate commits.
- `tools/` keeps repository scripts and small, self-contained test programs.

The first piece is `vm_memory` (`vm/memory.h`): MEM1/MEM2 mapped at
`0xA0000000`/`0xA2000000`, or flat buffers when mapping is refused.

## Consequences

- `vm_test` shrinks as pieces move out; candidates are the NAND attachment,
  the IOS tick context and the performance counters.
- `lib/` needs the wut toolchain, so it is only compiled by the devkitPro
  builds (`build.sh`, `tools/ci-devkitpro.sh` through `vm_test`), not by
  `tools/check.sh`. (Since ADR 0018 the portable parts of `tucuxi_ui` are the
  exception: the launcher's host tests build them.) Anything that can be made portable belongs in `cpu/`
  instead, where it gets host tests.
- One more directory to learn; `CONTRIBUTING.md`, `AGENTS.md` and
  `lib/README.md` describe the layout.
