# Tucuxi documentation

This directory is the entry point for design, process and status documents. The
machine-readable progress manifest is `progress.json`; `progress.md` is generated
from it.

## Start here

- [Roadmap](roadmap.md) — milestones M0–M6, their exit criteria and how
  issues are organized.
- [TODO and project status](todos.md) — what works, what is open and what
  comes next.
- [What works, in detail](what-works.md) — the emulated hardware, part by part.
- [From 480i to your TV](video-output.md) — how and why interlaced pictures are
  shown as whole frames.
- [Known slow spots](performance.md) — what slows guests down on a Wii U, by
  area; read before changing that area
- [Graphics list](graphics.md) — the 20 graphics features, missing or switched off, 0.5.0 is
  measured against, and the order of work.
- [Homebrew compatibility list](homebrew.md) — the 20 programs 0.4.0 was
  measured against, and how they are rated.
- [Installing and using Tucuxi](install.md) — the release package, the
  menu, adding homebrew; also shipped in every release since 0.3.0 as
  `wiiu/vm/docs/README.md`.
- [Settings](configuration.md) — `sd:/wiiu/vm/config.ini`: what the GamePad's
  buttons and sticks do; `permissions.yaml`: what each program may see and
  change on the Wii's SD card; shipped beside the guide above.
- [Releases](releases/README.md) — the package format and how to build it.
- [Testing on a Wii U](hardware-testing.md) — running `vm_test`, reference
  results and what to report.
- [Contributing](../CONTRIBUTING.md) — workflow, standards and legal rules.

## Design

The phase documents and the CPU-side plan were written before the code. Each
starts with a note on what has changed since; the ADRs and `todos.md` are newer.

- [CPU side](cpu-side.md) — the original research: memory translation, virtual
  supervisor, IOS emulation, execution engine, risks.
- [Phase 1](phase1.md) — host VM, loaders and interpreter.
- [Phase 2](phase2.md) — virtual supervisor and Wii U VM host.
- [Phase 3](phase3.md) — IOS IPC, ES/FS/DI and the boot path.
- [Phase 4](phase4-gx2.md) — GX command capture, TEV/vertex translation and
  the GX2 renderer: current state, then the original plan.
- [Disc images](disc-images.md) — ISO/WBFS containers, partition encryption,
  the retail boot path and the process for booting a disc image.
- [Address translation ADR](decisions/0001-address-translation.md) — why the
  guest address space is a segment table rather than a direct map.
- Core allocation ADRs — [0002](decisions/0002-core-allocation.md) (single-threaded
  IOS), [0007](decisions/0007-guest-on-core-2.md) (which core runs what), and the
  changes for the [recompiler](decisions/0009-same-isa-block-recompiler.md) and
  [GX decoding](decisions/0016-gx-decoding-on-another-core.md).
- [All decisions](decisions/README.md) — the ADR index.

## Process

- [Code standards](code-standards.md) — style, Doxygen, tests, commits,
  bookkeeping.
- [Agent guide](../AGENTS.md) — rules for concurrent AI agents (worktrees,
  claims, handoffs), commands and guest-debugging recipes.
- [CI](ci.md) — GitHub Actions (and Forgejo) jobs, runner requirements, local
  equivalents.
- [Progress](progress.md) — generated implementation percentage by area.
- [Progress manifest](progress.json) — edit this, then regenerate the report.
- `decisions/` — one ADR per non-obvious architectural decision.

## Checks

```sh
tools/check.sh
```

Builds the host VM, the GX library and the launcher's menu, runs the C and
Python tests, validates the progress manifest and, where Doxygen is installed,
regenerates the HTML.

## API documentation

Doxygen reads the headers and sources in `cpu/` and `lib/`, and the documents that
`INPUT` in `Doxyfile` lists:

```sh
doxygen Doxyfile
```

Output goes to `docs/doxygen/html/` (ignored by git).
