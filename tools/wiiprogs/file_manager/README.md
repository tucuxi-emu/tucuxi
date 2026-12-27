# file_manager: a small file manager

Browses the Wii's SD card and copies, moves, renames and deletes files and
folders, and makes new folders. It was written for this project because the
larger Wii file managers do not run in Tucuxi yet
([issue 133](https://github.com/tucuxi-emu/tucuxi/issues/133)), and is to be
retired once one of them does.

It uses only what is tested in Tucuxi: libogc's text console, its Wii Remote
library and libfat. In Tucuxi it sees the virtual SD card, `sd:/wiiu/vm/sd` on the
Wii U, and nothing else of the Wii U's card. Tucuxi writes the changes to that
folder when the program ends.

| Button | In the list | On the keyboard |
|---|---|---|
| Up, Down | Choose | Move |
| Left, Right | Page up, page down | Move |
| A | Open a folder; the menu for a file | Type |
| B | Back to the folder above | Erase; leave when the name is empty |
| + | Menu: copy, move, rename, delete, new folder | Done |
| HOME | Leave | Leave |

To copy or move, choose Copy or Move, open the folder it should go to, and
choose Paste here.

- Nothing is ever overwritten: if the name is taken, it says so and stops.
- Delete counts what a folder holds and asks first, with No chosen.
- Holding B stops a long copy, and what it had copied is deleted again. Stopping a
  delete does not bring back what is already gone.
- Characters outside ASCII are shown as `?`; the names themselves are kept.
- A rename that only changes capitals is refused, as FAT sees the same name.

## Parts

- `source/files.c`: the file operations, in portable C and POSIX.
- `source/app.c`: the screens. Buttons go in and a grid of characters comes out.
- `source/main.c`: the Wii's side: video, Wii Remote, SD card, Power and Reset.

`tests/` runs the first two on the host: it presses buttons, reads the screen and
looks at the files. `tools/check.sh` runs it.

## Build and try

```sh
./build.sh
WII_SD_ROOT=<folder> WII_WPAD_PRESS=0010@9000000,0@9050000 \
   WII_IDLE_SKIP=1 WII_XFB_DUMP=screen.ppm \
   ../../../cpu/build/run_guest file_manager.dol 14000000
```

This opens the menu (+) on a card made from the folder. **The folder is changed
by what the program does, so use a copy.** Leave about 2,500,000 instructions
between presses, because drawing a box takes most of a million.

In Dolphin, start `file_manager.dol` with the SD card inserted; its "Automatically
Sync with Folder" option makes the card from a folder too.

To install it, put `file_manager.dol` as `boot.dol`, with `meta.xml`, in
`apps/file_manager` on the SD card (`sd:/wiiu/vm/sd/apps/file_manager` for Tucuxi).

The `.dol` links libogc and libfat (libdvm and FatFs); a binary distribution must
include their licences. It is not in the release package yet.
