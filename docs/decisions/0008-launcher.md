# ADR 0008 — Launcher scope and first version

Date: 2026-12-14
Status: proposed. The launcher hosting the VM itself is superseded by
[ADR 0013](0013-launcher-hands-off-to-vm-test.md): it now hands the program
to `vm_test`. The OSScreen menu is superseded by
[ADR 0018](0018-menu-drawn-with-gx2.md).

## Context

`vm_test` always runs `sd:/wiiu/vm/test.dol`. Choosing a program means renaming
files on the SD card and restarting the app, which is fine for a hardware
harness but not for anyone else. Issue #26 asks for a launcher and a written
proposal for its scope; M6 ("First release") needs something a person can use.

The pieces a launcher needs already exist in `lib/`: `vm_machine` (guest RAM,
vIOS, NAND, DOL loading), `vm_display` (the GX device and GX2 presentation) and
`vm_runner` (the guest on core 2). No VM code has to move for a first version;
the open question is what the launcher itself should do.

## Decision

Build `tools/wiiuprogs/launcher` as a separate program on top of the same
libraries, not as a mode inside `vm_test`. `vm_test` stays the measurement
harness (shader benchmark, result files, fixed `test.dol`) so that adding a
menu cannot disturb its numbers; both programs then exercise the library, which
is the point of ADR 0006.

First version:

- one folder, `sd:/wiiu/vm`, `.dol` files only, listed by name (case
  insensitive, sorted);
- navigation with the Wii U GamePad (D-pad, A to run, B to rescan, HOME to
  exit);
- every run builds a fresh `vm_machine` and attaches the shared NAND at
  `sd:/wiiu/vm/nand`; returning to the menu destroys it;
- the menu is an OSScreen text console, freed before `WHBGfxInit()` and set up
  again after `WHBGfxShutdown()`, because OSScreen and GX2 cannot both own the
  scanout;
- the launcher starts the TEV compile thread on core 1 and shares the shader
  store at `sd:/wiiu/vm/shader_store.bin` with `vm_test`, so programs draw
  with their TEV shaders as soon as they compile (or load from the store);
  until then each draw uses the fixed position/colour shader;
- one line per run is appended to `sd:/launcher.txt`.

Deliberately left out of the first version: subfolders and a general file
browser, ELF and REL files, recent programs, per-program settings, disc images,
Wii Remote menu input, thumbnails, and a GX2-drawn menu. They are additive and
none of them changes the structure above.

## Consequences

- The launcher duplicates a small run loop (init machine, start runner,
  present, join, tear down) instead of extracting it. If a third program needs
  the same loop, move it into `lib/` as `vm/session` and make both use it.
- Two programs now start the compile thread and write the same shader store.
  They never run at once, and the store format carries a version, so the
  worst case is that a store written by one run is replaced by the other.
  Moving the compile-thread setup into `vm_display` would remove the
  duplication; that is worth doing when a third host needs it.
- OSScreen text limits the menu to about 80x45 characters and gives no
  pointer input; that is enough for a first version and keeps GX2 out of the
  menu entirely.
- Hardware is still required to confirm the OSScreen/GX2 handover on a real
  console; the path mirrors `vm_test`'s existing use of both, but the
  free/re-init cycle is new.
