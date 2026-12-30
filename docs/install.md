# Installing and using Tucuxi

Tucuxi runs Wii homebrew on a Wii U, in Wii U mode, as an app. It is an
early preview: many homebrew programs and games work, most of them slower than
on a Wii. It also runs a few commercial Wii games, slowly; most have not been tried.

## What you need

- A Wii U with [Aroma](https://aroma.foryour.cafe/) installed.
- Its SD card, and a computer to copy files to it (or an FTP plugin).
- Internet on the Wii U, if you want to use LibreShop.

## Installing

A release is one archive in three formats with the same contents: pick the
`.zip`, `.7z` or `.tar.gz`. It holds a `wiiu` folder laid out as on the SD
card:

```
wiiu/
  apps/
    launcher.wuhb          "Tucuxi": the menu, start here
    vm_test.wuhb           "Tucuxi VM": runs the program you choose
  vm/
    console_demo.dol       sample programs (listed after the apps)
    wpad_test.dol
    sd/                    the Wii's own SD card, as Wii programs see it
      apps/
        file_manager/      copies, moves, renames and deletes files
        libreshop/         LibreShop, to download more homebrew
    docs/                  this guide, licences, LibreShop's source
```

1. Extract the archive onto the **root** of the SD card, merging the
   `wiiu` folder with the one already there. Nothing outside `wiiu/apps`
   and `wiiu/vm` is touched.
2. When updating, let the archive replace the files it contains. Your own
   apps in `wiiu/vm/sd/apps`, and what programs saved, stay as they are.
3. Put the card back and turn the Wii U on.

## Running a program

Open **Tucuxi** from the Wii U Menu. It lists:

- the homebrew apps on the Wii's SD card (`sd:/wiiu/vm/sd/apps`), by the
  name in their `meta.xml`, as the Homebrew Channel shows them;
- then the `.dol` files in `sd:/wiiu/vm`;
- on a tab of its own, the disc images in `sd:/wiiu/vm/discs` and on a USB drive.

Choose one with the D-pad of the GamePad or of a paired Wii Remote, or with
the GamePad's left stick; left and right move five at a time. **A** shows what
the program says about itself, and **A** again starts it. **+** starts it
without the details. On the GamePad's touchscreen, tap a program to select it,
tap it again for its details and tap **Start**; drag to scroll the list.
**B** goes back, or rescans the card when the list is showing; **HOME** leaves.

Each app has a label that says how well it runs in Tucuxi, with its speed when
that was measured:

| Label | Meaning |
|---|---|
| Runs | Starts and can be used |
| Boots | Shows or plays something, but cannot be used |
| Broken | Crashes, hangs or shows nothing useful |
| Untested | Nobody has reported a result |

The results come from <https://compat.tucuxi-emu.app>. The menu downloads the
list each time it opens, if the Wii U is online, and keeps a copy in
`sd:/wiiu/vm/compat.json` for when it is not. It sends nothing about you or
your apps, but the site sees the request, as with any web page. Without a list
there are no labels, and everything else works.

Tucuxi hands the program to **Tucuxi VM**, which starts it (this takes a couple
of seconds) and comes back to the menu when the program exits.

While a program runs, the GamePad is its Wii Remote: D-pad, A, B, X as 1,
Y as 2, + and −. The left stick is a Nunchuk's, with C on L and Z on ZL, and
the right stick is a second D-pad. You can change this, or hold the remote
sideways, in `sd:/wiiu/vm/config.ini`: see [Settings](configuration.md).
A real Wii Remote paired with the Wii U takes over. Programs see only one remote,
so games for several players cannot be played together yet.
For leaving a program:

- **TV** is the Wii Remote's HOME, when you let it go. Most homebrew exits on
  it, which brings you back to the menu. Held with another button it is left
  to the Wii U, so Aroma's screenshot plugin (TV and left) does not exit the
  program.
- **HOME** opens the Wii U HOME Menu. Close the software there when a
  program does not exit by itself. It is like switching a Wii off: files the
  program has not finished writing are lost.

The Wii U's own TV Remote (the screen that TV normally opens to control your
television) is not available while a program runs. Aroma's plugin menu is: hold
L, D-pad down and −.
Programs see their own SD card, keep their settings and downloads on it,
and get the Homebrew Channel's command line (`argv`).

`Tucuxi VM` can also be opened on its own: it then runs
`sd:/wiiu/vm/test.dol`, as earlier releases did.

## Disc images

Support for discs is new, and most games are slow or do not get far yet.

Copy images of discs you own to `sd:/wiiu/vm/discs` and open the **Discs** tab. An
image is an ISO or a WBFS file, in the folder itself or in a folder of its own.
The card is FAT32, which has no files above 4 GB, so a larger image must be in
parts, as tools for the Wii write them: `game.wbfs` and `game.wbf1`, or
`game.part0.iso` and `game.part1.iso`. Keep the parts together.

Images can also be on a USB drive formatted as FAT32 or exFAT, in a folder `wbfs`
at its top, laid out as USB Loader GX has it: `wbfs/Game name [ID]/ID.wbfs`. exFAT
has no limit of 4 GB. Tucuxi only reads the drive. **If the Wii U offers to format
it, say no**: that would erase it. After plugging a drive in, press B in the menu to
look again, and leave it in while a game from it runs.

Discs are encrypted. Tucuxi reads the key from your console when it needs it, or
from your own dump of the console's OTP, `sd:/wiiu/vm/otp.bin`.

## Adding homebrew

The Wii's SD card is the folder `sd:/wiiu/vm/sd`. Add apps the way you
would on a Wii:

- **With LibreShop:** run it from the menu, browse the Open Shop Channel
  and install. When it says "Installation complete", press a button, then
  press **TV** to leave: LibreShop finishes writing the files as it exits.
  Closing it from the HOME Menu instead can leave the new app's files empty.
  LibreShop 0.2 cannot install apps with more than about 1,000 files, such
  as Cave Story: it stops with "Cannot open". Add those by hand.
- **By hand:** copy an app's folder (the one holding `boot.dol` or
  `boot.elf`, and usually `meta.xml` and `icon.png`) into
  `sd:/wiiu/vm/sd/apps/`, so you get
  `sd:/wiiu/vm/sd/apps/<name>/boot.dol`.

Some programs expect a folder that they do not make themselves. FCE Ultra RX says
"Error opening directory!" until there is a `sd:/wiiu/vm/sd/fceugx/roms`. Make
such a folder with **File Manager** in the menu, or by hand.

File Manager also copies, moves, renames and deletes what is on the Wii's SD
card. It cannot reach the rest of the Wii U's card. Leave it with **TV**, which is
the Wii Remote's HOME.

What a program writes to its SD card is saved to the folder when it stops,
so files it changed appear on the real card afterwards.

## When something goes wrong

- **A program shows a blue screen and nothing else.** It is running but
  has drawn nothing yet, or it is too slow to see: Tucuxi runs most
  programs slower than a Wii does, a few of them more than ten times.
  Press HOME and close the software to stop it.
- **The menu says Aroma's RPX loader is missing.** Tucuxi starts
  `Tucuxi VM` through Aroma; check Aroma is installed and up to date, and
  that both `.wuhb` files are in `sd:/wiiu/apps`.
- **A program never comes back to the menu.** Some programs keep running
  after they "exit"; press HOME and close the software.
- **An app installed with LibreShop returns to the menu at once.** Its
  files are probably empty; install it again and leave LibreShop with
  TV.
- Results of the last run are in `sd:/vm_test.txt`; the menu logs to
  `sd:/launcher.log`. Please include both in a bug report, with the
  program's name: <https://github.com/tucuxi-emu/tucuxi/issues>.

## Licences

Tucuxi is free software under the GNU GPL, version 2 or later
(`LICENSE`). The package also contains LibreShop and two sample programs
under their own licences; see `THIRD_PARTY.md`. LibreShop is under the GNU
GPL, version 3 (`LICENSE-LibreShop.txt`); its source for the included
version is in `sources/`. `VERSION.txt` says which Tucuxi commit the
package was built from.
