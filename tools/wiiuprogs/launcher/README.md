# launcher — pick a Wii program on the SD card and run it

The Tucuxi menu, on the TV and the GamePad. It has a tab for each
place programs come from:

- **NAND**: the channels installed in the Wii's NAND (`sd:/wiiu/vm/nand.bin`).
  If it is still in the folder `sd:/wiiu/vm/nand`, the menu moves it into the file
  in the background ([ADR 0020](../../../docs/decisions/0020-nand-file-and-installer.md));
- **SD**: the homebrew apps on the guest's SD card (`sd:/wiiu/vm/sd/apps`), with
  their icons and the names from their `meta.xml`, then the `.dol` files in
  `sd:/wiiu/vm`.

It opens at the program that was started last, which it notes in
`sd:/wiiu/vm/menu.txt`.

It is only a menu: it writes the chosen program to `sd:/wiiu/vm/launch.txt` and
starts `vm_test`, which runs it and comes back here when it stops
([ADR 0013](../../../docs/decisions/0013-launcher-hands-off-to-vm-test.md)).

## Controls

The same buttons work on the GamePad and on any paired Wii Remote, held
upright. Directions repeat while held.

| Button | In the list | In the details |
|---|---|---|
| Up / down (also the GamePad's left stick) | Move the selection | Scroll the description |
| Left / right (also the left stick) | Change the tab | Choose Start or Back |
| L / R on the GamePad | Change the tab | — |
| ZL / ZR on the GamePad | Move five rows | Scroll the description |
| A | Show the details | Start or go back |
| + (also X on the GamePad) | Start at once | Start |
| B | Rescan the SD card | Back to the list |
| HOME | Leave | Leave |

On the touchscreen: tap a tab to open it, tap a row to select it and again for its details, tap
Start or Back, tap beside the details to close them, tap Rescan, or drag to
scroll.

Each app is labelled Runs, Boots, Broken or Untested, from the list at
<https://compat.tucuxi-emu.app/api.html> (retail Wii U results). It is matched
by folder name, or by name when the entry has no `slug`. A copy is kept in
`sd:/wiiu/vm/compat.json`.

`sd:/launcher.log` records what the last run of the menu did. If the
screen cannot be set up, `sd:/launcher.txt` says so.

## Source

| File | What |
|---|---|
| `source/main.c` | The console side: SD card, controllers, GX2 setup, foreground and hand-off |
| `source/icon_loader.c` | A thread that reads and decodes icons and channel pictures |
| `source/compat.c` | Reads the compatibility list and finds an app in it; portable |
| `source/compat_loader.c` | A thread that gets the list: the SD card's copy, then the site's over HTTPS (libcurl) |
| `source/menu.c`, `menu_layout.h` | What input does, and where things are; portable |
| `source/menu_draw.c` | What it looks like; portable |
| `tests/` | Host tests, and a preview that draws the menu to PNG files |

The drawing itself is `lib/`'s canvas (`vm/canvas.h`); see
[ADR 0018](../../../docs/decisions/0018-menu-drawn-with-gx2.md).

## Build

```sh
./build.sh
```

Outputs `build/launcher.rpx` and `build/launcher.wuhb`. The script mounts the
repository root because the program links `lib/`, which builds the shared
`cpu/` sources (override the paths with `CPU_DIR` and `LIB_DIR`).

The bundle holds the build image's list of certificate authorities
(`/etc/ssl/certs/ca-certificates.crt`), so that the menu can tell the real
compatibility site from another. If the site moves to an authority that is not
in it, the download fails and the log says so; a newer build image fixes that.

## Test and preview on the host

`tools/check.sh` runs the tests. The icon tests need libpng, and the preview
needs libpng and FreeType, found through pkg-config; without them they are left
out. To see the menu with made-up programs, at the size of each screen:

```sh
cmake -S tests -B tests/build && cmake --build tests/build
tests/build/menu_preview <font.ttf> ../meta/icon.png <output folder>
```

## Run

Copy `build/launcher.wuhb` and `vm_test`'s `vm_test.wuhb` to `sd:/wiiu/apps/`
and open Tucuxi from the Wii U Menu.

## Not yet

Subfolders, ELF and REL files outside app folders, recent programs,
per-program settings, disc images, and pointing with a Wii Remote.
