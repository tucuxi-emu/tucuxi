# Contributing to Tucuxi

Thank you for helping. Tucuxi is early, so almost every kind of help moves it
forward: running tests on a Wii U, writing a missing instruction, decoding a
GX register, improving a document, or reviewing a design.

Everyone taking part follows the [code of conduct](CODE_OF_CONDUCT.md).

## Ways to contribute

- **Test on hardware.** Run `vm_test` and the test programs on a Wii U and
  report the result ([how](docs/hardware-testing.md)). Few contributors have
  the hardware set up, so these reports are valuable.
- **Pick up an issue.** Issues are grouped into
  [milestones](docs/roadmap.md) and labelled by area. `good first issue`
  marks small, well-defined tasks with pointers to the code;
  `help wanted` marks larger ones the maintainer would like help with.
- **Add tests and fixtures.** A failing test for something the VM gets wrong
  is a contribution on its own.
- **Improve the documentation.** If something here confused you, fix it.

For anything large (a new subsystem, a new dependency, a change to a data
structure other code relies on, or anything that contradicts an
[ADR](docs/decisions/README.md)), open an issue first and describe the plan.
The maintainer makes the design decisions; an early conversation saves you
from rewriting work.

## Setting up

You need CMake, a C99 compiler (GCC or Clang) and Python 3. Then:

```sh
git clone https://github.com/tucuxi-emu/tucuxi.git   # or your fork
cd tucuxi
tools/check.sh
```

`tools/check.sh` builds the host VM (`cpu/`), the GX library (`gxToGx2/`) and
the launcher's menu, and runs all C and Python tests. It must pass before every pull request.

To build the Wii and Wii U test programs you also need Podman, Docker or
Apple's `container`; the build scripts pull the pinned devkitPro image. To
debug a guest program on the host, see the debugging section of
[AGENTS.md](AGENTS.md#debugging-guest-code): it applies to people too.

## Where things live

| Path | What |
|---|---|
| `cpu/` | The VM: interpreter, memory, loaders, IOS services, devices, `run_guest` |
| `gxToGx2/` | GX decoding and the GX2 renderer, testable without a Wii U |
| `lib/` | Shared Wii U host code (`tucuxi_vm`), used by the Wii U programs; see `lib/README.md` |
| `tools/wiiprogs/` | Wii test programs (libogc), built in the container |
| `tools/wiiuprogs/` | Wii U programs, including the `vm_test` harness. Keep them small: code they could share goes in `lib/` |
| `tools/` (top level) | Repository scripts: `check.sh`, agent helpers, CI, progress report |
| `docs/` | Design, phase plans, decisions (ADRs), roadmap and status |

## Making a change

1. Fork the repository and create a branch for one logical change.
2. Write the change with a test. **A bug fix starts with a test that fails
   without the fix.** Every new instruction, device register or IOS call gets
   a host test.
3. Follow [the code standards](docs/code-standards.md): C99, the
   `.clang-format` style, Doxygen comments on public APIs, no new
   dependencies without discussion.
4. Keep the bookkeeping in the same commit: an entry at the end of the right
   section of `CHANGELOG.md`, and `docs/progress.json` (then regenerate
   `docs/progress.md` with `python3 tools/progress.py --markdown >
   docs/progress.md`) or the phase documents when the change affects them.
5. Run `tools/check.sh`, push, and open a pull request. Fill in the
   template, including how you verified the change.

### Commit messages

- Subject: imperative, at most 72 characters, scoped by area:
  `cpu: add floating-point update loads`, `gx: decode CMPR textures`,
  `docs: ...`.
- Body: why the change is needed and how you verified it (commands, test
  names, hardware results).
- One logical change per commit; keep refactors separate from behaviour
  changes.

### Getting instruction encodings right

Test encodings must come from the architecture documentation, not from the
decoder under test: two past bugs survived because the test was written to
match a wrong decoder. Broadway has its own traps (paired-single opcodes that
standard disassemblers show as POWER instructions, swapped FRB/FRC names in
the decoder); [AGENTS.md](AGENTS.md#broadway-decoding-traps) lists them.

## Legal rules (read this)

Tucuxi has to stay clean so it can stay public.

- **Never contribute Nintendo material**: no code, headers, symbol names or
  documentation from leaked or official Nintendo SDKs; no firmware, IOS or
  boot code; no console keys (common key, per-console keys, certificates);
  no game data, disc images, saves or screenshots that come from games.
- **Do not paste disassembled Nintendo code.** Describe the behaviour you
  observed instead, and write your own implementation.
- **Public documentation is fine**: WiiBrew, YAGCD, the PowerPC and
  Broadway/Gekko manuals, devkitPro and libogc source, and Dolphin's source
  (GPL-2.0-or-later, compatible with ours). Cite what you used in a comment.
- **Copying code from other projects** requires a compatible license and
  keeping its copyright notice. Say so in the pull request.
- Test programs must be written for this project (or be open-source
  homebrew with a compatible license).
- By contributing, you agree to license your contribution under
  GPL-2.0-or-later, like the rest of the project. New source files start
  with `/* SPDX-License-Identifier: GPL-2.0-or-later */` (or `#` for
  scripts).

## AI-assisted contributions

AI tools are welcome; most of this codebase was written with them. The rules
are the same as for anything else, plus two:

- **You are responsible for the change.** Read it, understand it and verify
  it (tests, `run_guest`, hardware) before you open the pull request. Do not
  submit output you have not checked.
- **Disclose it.** End the commit body with a line such as
  `AI-assisted: interpreter fix and tests.` Co-author trailers your tool adds
  are fine.

If you run AI agents on the repository, [AGENTS.md](AGENTS.md) is written for
them: commands, debugging tools, decoding traps and the rules for several
agents working in parallel.

## Reporting bugs and results

Use the issue templates. A good report says what you ran (commit, program,
command), what you expected and what happened, with the full `run_guest`
output or `vm_test.txt`. For hardware, include the Wii U model, region and
system version, and the environment (Aroma version, plugins).

Security problems: see [SECURITY.md](SECURITY.md).

## Review

The maintainer reviews every pull request. Expect
questions; they are about the code, not about you. Pull requests are merged
when `tools/check.sh` and CI pass, the change has tests, and the history is
clean (rebase on `main` rather than merging it in).
