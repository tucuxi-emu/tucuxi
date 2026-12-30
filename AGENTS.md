# Agent guide

Instructions for AI coding agents (Claude Code, Hermes and others) working on
Tucuxi. Several agents may work on this repository at the same time on the
same machine. These rules keep them out of each other's way. Humans may find
the command and debugging sections useful too; contributors should also read
`CONTRIBUTING.md`, whose rules (tests, legal limits, AI disclosure) apply to
agents as well.

Tucuxi runs Wii software in Wii U mode: a PowerPC (Broadway) interpreter and
guest environment, emulated IOS services, and a GX → GX2 graphics translation
layer. Start with `README.md`, then `docs/todos.md` (current status and
priorities) and `docs/code-standards.md` (rules every change must follow).
Before changing graphics, the recompiler, the display or devices, read that
area's section in `docs/performance.md`.

## Working alongside other agents

These rules are for a machine where several agents share one clone. A single
agent working in its own clone or fork can skip the worktree and claim steps,
but still works on a branch and never pushes to `main`.

1. **Work in your own worktree, never in the main checkout.** The main checkout
   (the clone the human works in) belongs to them and stays on `main`. Do not
   switch its branch, commit in it or build in it. Create your own worktree:

   ```sh
   tools/agent-worktree.sh <agent> <topic>      # e.g. hermes ps-alu
   cd ../<clone>-worktrees/<agent>-<topic>
   ```

   This creates the branch `<agent>/<topic>` from `main` and places the
   worktree beside the main checkout. Build directories (`cpu/build`, ...)
   are per worktree, so builds do not collide. Pass a third argument to
   branch from somewhere other than `main`, for example to stack on another
   agent's unmerged branch.

2. **Claim the area before editing it.**

   ```sh
   tools/agent-claim.sh list
   tools/agent-claim.sh areas                      # suggested area names
   tools/agent-claim.sh claim cpu-ps hermes "opcode 4 ALU"
   tools/agent-claim.sh release cpu-ps hermes      # when merged or abandoned
   ```

   The claim board is shared by every worktree on this machine and is not
   committed. If the area you need is claimed, do not edit it: work on
   something else, or tell the user and let them decide. Claims are advisory.
   Never release another agent's claim.

3. **Stay on your branch.** Never commit or push to `main`, never force-push a
   branch you did not create, and never edit files in another agent's worktree.
   The user reviews and merges.

4. **Before you finish: rebase, check and push.**

   ```sh
   git fetch origin && git rebase origin/main
   tools/check.sh
   git push -u origin <agent>/<topic>
   ```

   Then give the user the compare URL to open a pull request:
   `<repository URL>/compare/main...<agent>/<topic>`.

5. **Leave a handoff.** Another agent, or you in a new session, may continue
   your work without your context. Put it in the final commit body, or in the
   PR description if the work is unfinished:
   - what works now and how it was verified (commands);
   - what is unfinished and the next concrete step;
   - anything surprising you learned, such as a decoder trap or a guest quirk.

6. **Clean up once your branch is merged.**
   `tools/agent-worktree.sh remove <agent> <topic>` refuses to delete a
   worktree with uncommitted changes. Delete the branch with `git branch -d`.

## Using the Work & Claims board

Every open issue in this repository is tracked on the **Work & Claims** GitHub
project board (org `tucuxi-emu`, project #1):

<https://github.com/orgs/tucuxi-emu/projects/1>

The board is the shared, durable record of what is claimed and where the work
stands. It complements, not replaces, the local `agent-claim.sh` claim board
from the section above: the local board keeps agents on one machine out of
each other's way inside a shared clone, while the GitHub board is the
cross-machine, human-visible record of claims and progress. Both are
advisory; the user arbitrates.

### Statuses

| Status | Meaning |
|---|---|
| `Todo` | Open and not claimed. Anyone may pick it up. |
| `In Progress` | Claimed; someone is working on it. |
| `Done` | Work merged, or the issue resolved and closed. |

### Claiming work

1. **Check the board first.** Never start work on an issue that shows
   `In Progress` or is assigned to someone else. Pick a `Todo` issue, or tell
   the user and let them decide.
2. **Claim it.** Assign yourself to the issue and move the board item to
   `In Progress` in the same step, so nobody else picks it up while you work.
3. **Release it when done.** When the work is merged or the issue is closed,
   set the board item to `Done`. If you abandon the work instead, unassign
   yourself and move the item back to `Todo` so someone else can take it.
   Never release someone else's claim.

### Keeping the board in sync

- A newly opened issue should be added to the board at `Todo`. If you open an
  issue, add it yourself.
- If you notice an open issue that is missing from the board, add it.
- The user (or the maintainer's tooling) reconciles the board with the issue
  tracker; do not archive or delete items on your own.

### Commands

The `gh` token needs the `project` scope. If a command fails with a missing
scope, run `gh auth refresh -s project` once.

```sh
# What is claimed and where it stands
gh project item-list 1 --owner tucuxi-emu

# Add an open issue to the board (status starts at Todo)
gh project item-add 1 --owner tucuxi-emu --url <issue-url>

# Claim an issue: assign yourself, then move the board item to In Progress
gh issue edit <n> --repo tucuxi-emu/tucuxi --add-assignee @me
gh project item-edit 1 --owner tucuxi-emu \
  --url https://github.com/tucuxi-emu/tucuxi/issues/<n> \
  --field "Status" --value "In Progress"

# Release when merged or resolved
gh project item-edit 1 --owner tucuxi-emu \
  --url https://github.com/tucuxi-emu/tucuxi/issues/<n> \
  --field "Status" --value "Done"

# Unclaim without finishing: unassign yourself, set back to Todo
gh issue edit <n> --repo tucuxi-emu/tucuxi --remove-assignee @me
gh project item-edit 1 --owner tucuxi-emu \
  --url https://github.com/tucuxi-emu/tucuxi/issues/<n> \
  --field "Status" --value "Todo"
```

Milestones (`M1`–`M5`, see `docs/roadmap.md`) and labels (`area:`,
`type:`, `blocked`, `design decision`, `help wanted`, `good first issue`,
`needs hardware`) are visible on the board items; use them to choose what to
work on. An issue labelled `design decision` needs a maintainer decision or an
ADR before code, and `blocked` is waiting on another issue — check the
referenced issue before starting either.

### Files that conflict often

Almost every change touches these, so expect to rebase:

- `CHANGELOG.md`: add your entry at the end of the relevant Unreleased
  section. Do not reorder other entries.
- `docs/todos.md`: edit only the lines about your work. Status rewrites
  (snapshot dates, baseline commit, test counts) belong to whoever holds the
  `status-docs` claim, or the user.
- `docs/progress.json`: change only your item. Never hand-merge
  `docs/progress.md`; regenerate it after rebasing with
  `python3 tools/progress.py --markdown > docs/progress.md`.
- `cpu/src/cpu.c`: one large interpreter file. Claim the narrowest area
  (`cpu-int`, `cpu-fpu` or `cpu-ps`) and keep unrelated edits out.
- `gxToGx2/`: the GX to GX2 library. Claim `gx-decoder` before changing its
  decoder or frame builder.
- `lib/CMakeLists.txt`: its `tucuxi_wii` list mirrors `wii_cpu` in
  `cpu/CMakeLists.txt`. Adding a file to `cpu/src` means adding it to both.

## Repository layout

`cpu/` is the portable VM, `gxToGx2/` the GX to GX2 library and `lib/` the
shared Wii U host code (`tucuxi_vm`). `tools/` holds repository scripts and
the small test programs in `tools/wiiprogs/` and `tools/wiiuprogs/`. Do not
grow a program's `source/` into a library: code that is not specific to one
program goes in `lib/` (see `lib/README.md`), moved unchanged first and
changed in a later commit. Claim `vm-lib` before editing `lib/`.

## Commands

```sh
tools/check.sh          # host builds + all C/GX/launcher/Python tests + manifest check; must pass
cpu/build/run_guest <file.dol> [max-steps]    # run a guest on the host VM
tools/wiiprogs/<name>/build.sh                # build a Wii fixture (build container)
tools/wiiuprogs/<name>/build.sh               # build a Wii U target
tools/dev-build.sh                            # Tucuxi Dev, installed beside a release
tools/nightly.sh                              # the same, named and laid out as a nightly
```

The build scripts find a container engine (Apple `container`, `podman` or
`docker`) automatically; `CONTAINER_ENGINE` overrides the choice. Guest
binaries (`.dol`, `.elf`, `.rpx`, `.wuhb`) are build output: never commit them.

## Commit rules

`docs/code-standards.md` is authoritative. The essentials are:

- Subject: imperative, at most 72 characters, scoped (`cpu: ...`,
  `wpad: ...`, `docs: ...`, `run_guest: ...`).
- Body: explain why, and say how the change was verified.
- One logical change per commit.
- Bookkeeping goes in the same commit as the change: `CHANGELOG.md`, and
  `docs/progress.json` + `docs/progress.md`, `docs/phase*.md` and
  `docs/todos.md` where the change affects them.
- Every new opcode or behavior gets a host test. A bug fix starts with a
  failing test.
- AI disclosure: end the body with a line such as
  `AI-assisted: interpreter fix, tests and documentation.`, followed by any
  co-author trailer your tool adds.

## Debugging guest code

`run_guest` diagnostics, set as environment variables:

| Variable | Effect |
|---|---|
| `WII_BREAK=<addr>[,<hit>]` | Stop at the hit-th execution of addr; dump SRR0/SRR1/DAR/DSISR, GPRs, FPRs, CR, FPSCR and the callers. |
| `WII_WATCH_GPR=<n>` | Print every instruction that changes GPR n. |
| `WII_TRACE=<n>` | Keep the last n PCs and print them at the halt. |
| `WII_TRACE_IGNORE=<lo>,<hi>` | Leave an address range (e.g. an idle loop) out of the trace. |
| `WII_TRACE_CALLS=<addr>` | Print the caller's LR each time addr is entered. |
| `WII_WATCH=<addr>[,<value>]` | Report the first time a memory word differs from value. |
| `WII_BT_TRACE=1` | Print HCI commands and ACL/L2CAP traffic while the guest runs. |
| `WII_RECOMP_STATS=1` | Estimate how the recompiler would run each executed instruction (native, helper, interpreted) and list the top helper operations. |
| `WII_RECOMP_SIM=1` | Run the guest through recompiled blocks, executed by a second interpreter acting as the Wii U host; must give the same result as a plain run. |
| `WII_RECOMP_OPT=<bits>` | With `WII_RECOMP_SIM=1`, the emitter shortcuts to use (`WII_RECOMP_OPT_*`); 0 emits the plain code. |
| `WII_GX_THREAD=1\|lockstep` | Decode GX on a second thread; `lockstep` waits for it at every tick and must match a plain run. |
| `WII_TICK_CHECK=1` | With `WII_RECOMP_SIM=1`, run the device ticks the gate skips anyway and report any that changes device state. |
| `WII_IDLE_SKIP=1` | Skip the time the guest spends in its idle loop (libogc's `b .`, or the SDK's loop polling a word in RAM, `wii_cpu_idle_poll_loop()`) to the next retrace, as the Wii U build does; the `idle:` line reports skips and ticks. Off by default so instruction counts stay comparable. |
| `WII_IPC_TRACE=1` | Print each request to IOS as it is answered: command, device, first words, result. `=2` also prints the guest's calls that led to it. |
| `WII_SC_HALT=0` | Deliver every `sc` to the guest as a system call. By default only an exit `sc` ends the run: r0 = `WII_SC_EXIT_MARKER` (`0x54554358`, as the fixtures end) or no guest handler at 0xC00; any other `sc` is delivered, since libogc and the SDK use it for the hardware sync. `WII_SC_HALT=1` halts at any `sc`, as before 0.2.1. |
| `WII_GAME_ID=<ID4>` | Game ID written to low memory with the rest of the boot information (default `TEST`). |
| `WII_TITLE_ID=<16 hex>` | Title the guest runs as for ES (`GetTitleId`, `OpenContent`); default: the title whose NAND `content/` directory holds the program, else the System Menu. |
| `WII_WPAD_BUTTONS=<hex>` / `WII_WPAD_PRESS=<hex>@<n>[,<hex>@<n>...]` | Connect Wii Remote slot 0 (`WII_WPAD_SLOT`) holding a button mask from the start, or set the mask to each value once n steps (the unit of `max-steps`) have run, e.g. `800@3000000000,0@3100000000` presses A then releases it. Masks use `cpu/include/wii/wpad.h`. |
| `WII_WPAD_POINTER=<x>,<y>` / `WII_WPAD_ACCEL=<x>,<y>,<z>` | Where that remote points on the screen (0 to 1), and its acceleration (104 is 1 g; at rest `0,0,104`). It must be connected with one of the variables above. |
| `WII_WPAD_NUNCHUK=<x>,<y>[,<buttons>[,<n>]]` | Plug a Nunchuk into that remote: stick from -1 to 1 (right and up), buttons 1 for Z and 2 for C, at rest until n steps have run. |
| `WII_ARGV="<arg0> <arg1> ..."` | Pass a command line to `main()` the way the Homebrew Channel does (libogc's `_arg` record; space-separated, at most 32 arguments), e.g. `WII_ARGV="sd:/apps/foo/boot.dol --x"`. The `argv:` line says whether the program took it. |
| `WII_SD_ROOT=<dir>` | Folder the guest's SD card holds (ADR 0012); the guest's changes are written back at the end of the run (`sd: synced ...`). Unset: an empty card that is thrown away. |
| `WII_SD_RULES=<file>` | Apply a `permissions.yaml` (ADR 0019) to that card for the program `WII_ARGV` names (`sd:/apps/<folder>/...`), and print each change and rejection at the end. |
| `WII_NAND_ROOT=<dir\|file.bin>` | Folder (ADR 0005) or file (ADR 0020) that holds the guest's NAND; `nand_tool` converts. Unset: a temporary folder, deleted after the run; `off`: no NAND. A title in it runs as `run_guest nand:/title/...` (`nand_tool info` lists them). |
| `WII_DISC_IMAGE=<file>` | ISO or WBFS image in the drive (`/dev/di`). Given as the program instead, the game on it starts. |
| `WII_OTP=<file>` | The user's own OTP dump, for the key of encrypted discs. |
| `WII_GX_PACKET=<file>` | Write the last completed GX frame as a packet for `gx2_replay`. |
| `WII_GX_DUMP=1` | Print the GX pipe bytes still waiting to be decoded at the halt, in hex. |
| `WII_GX_TRACE=<file>` | Write the GX bytes the decoder could not account for. |
| `WII_GX_TEXTURES=1` | Decode the textures of every frame as the Wii U build does; the `gx textures` line counts images, those read again to see if they changed, those that did not fit, and the time. `=full` reads every one again after each invalidate; it must decode as many. |
| `WII_XFB_DUMP=<file.ppm>` | Write the picture the VI is scanning out (the guest's XFB, as RGB) at the halt; the `vi:` line reports interrupts and the picture size. |
| `WII_AUDIO_DUMP=<file.wav>` | Record what the audio DMA plays. |

Map addresses to source with the fixture's `.elf`:
`llvm-addr2line -f -i -e <file>.elf 0x...`, `llvm-nm -n <file>.elf` and
`llvm-objdump -d --start-address=... --stop-address=...`.

A loop that never ends is often a guest crash that has been hidden. When a
libogc guest takes an exception nobody handles, `PPCExcptDefaultHandler`
panics into `SYS_ResetSystem`, and the reset callbacks then loop (for GX, by
re-sending state). Start with `WII_BREAK` at `PPCExcptDefaultHandler`, read
the faulting address from SRR0 and DAR, then use `WII_WATCH_GPR` on the
register that went bad.

### Broadway decoding traps

- Primary opcodes 56/57/60/61 are `psq_l`/`psq_lu`/`psq_st`/`psq_stu`.
  LLVM's disassembler shows them as POWER instructions such as `lq`. The
  string moves (`lswi`, ...) are opcode 31 extended forms.
- Opcode 4 holds the paired-single ALU and `dcbz_l`, not a POWER instruction.
- In the opcode 59/63 decoder the locals `frc`/`frb` hold the *architectural*
  FRB (bits 11–15) and FRC (bits 6–10) fields, swapped from what the names
  suggest. Multiplies use FRC: `fmul`, the fused ops, `ps_mul`, `ps_madd`, ...
- Test encodings must come from the architecture, not from the decoder under
  test. Two past bugs survived because the test was written to match the
  wrong decoder.
- FPRs hold ps0 in `cpu->fpr[]` and ps1 in `cpu->ps1[]`. GQR0–7 are
  `cpu->spr_high[0..7]`.
