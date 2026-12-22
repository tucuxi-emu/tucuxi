# launcher — pick a Wii program on the SD card and run it

`vm_test` always runs `sd:/wiiu/vm/test.dol`. The launcher lists the `.dol`
files in `sd:/wiiu/vm` and runs the one chosen with the GamePad or a Wii Remote.

It is a thin harness over the same `tucuxi_vm` (`vm/machine.h`) and
`tucuxi_vm_gx` (`vm/display.h`, `vm/runner.h`) libraries as `vm_test`: each run
builds a fresh machine, loads the DOL, starts the guest on core 2 and presents
its GX output on the TV and GamePad. It starts the TEV compile thread on core 1
and shares the shader store with `vm_test`, so programs draw with their TEV
shaders once they compile; until then the fixed position/colour shader is used
(see [ADR 0008](../../../docs/decisions/0008-launcher.md)).

## Controls

The same buttons work on the GamePad and on any paired Wii Remote, held
upright.

| Button | Action |
|---|---|
| D-pad up / down | Move the selection |
| A | Run the selected DOL |
| B | Rescan `sd:/wiiu/vm` |
| HOME | Leave the app (the guest stops at its next frame boundary) |

The menu returns after a program stops, and `sd:/launcher.txt` gets one line
per run:

```
game.dol: halt=sc pc=8000311C r3=0000002A frames=27 tev=on
```

## Build

```sh
./build.sh
```

Outputs `build/launcher.rpx` and `build/launcher.wuhb`. The script mounts the
repository root because the program links `lib/`, which builds the shared
`cpu/` and `gxToGx2/` sources (override the paths with `CPU_DIR`, `LIB_DIR` and
`GXTOGX2_DIR`).

## Run

Copy `build/launcher.wuhb` to `sd:/wiiu/apps/launcher/` and launch it from the
Homebrew Launcher. Copy the programs to run into `sd:/wiiu/vm/`:

```sh
cp tools/wiiprogs/gx_libogc_triangle/gx_libogc_triangle.dol /path/to/sd/wiiu/vm/
```

The guest NAND stays at `sd:/wiiu/vm/nand` (shared with `vm_test`), so programs
see the same saved data from either host.

## First-version scope

In: one folder, `.dol` only, name-sorted list, GamePad and Wii Remote navigation, one fresh
machine per run, the result line.

Not yet: subfolders and ELF/REL files, recent programs, per-program settings,
disc images, and a graphical menu.
[ADR 0008](../../../docs/decisions/0008-launcher.md) records the reasons and
what should come next.
