# 0020: The NAND is one checked file, managed from the menu

Status: proposed. Replaces the host directory of
[ADR 0005](0005-host-backed-nand.md) on the Wii U once it is built. The console
access it needs is being tried with `tools/wiiuprogs/vwii_probe`.

## Context

WiiWare titles now start from the guest's NAND (issue #17). Putting one there
takes a PC, `tools/wad.py`, a dump of the console's keys and a copy over FTP or
from the SD card. Nobody but a developer will do that.

ADR 0005 made the NAND a folder of files, so that people can look at it. For the
SD card that is right: people copy apps and saves in and out. Nothing in the
NAND is meant to be handled that way, and a folder has costs: a title is spread
over several places (its ticket, its folder, `/shared1` and its map), and a
power cut in the middle of a change leaves half of it.

## Decision

Chosen by the user: a single file, checked at each start, that a failed change
can never damage, and a menu that does all of the managing.

### Tabs

The menu has a tab for each place programs come from: **NAND** (channels),
**SD** (apps and `.dol` files) and later **Disc**. Channels are added and removed
on the NAND tab.

### Two ways to install

1. **From the console's Wii mode.** Its NAND has the same layout as ours, and
   its contents should be stored decrypted, so no key is needed. Saves can come
   along. We only ever read there: the app has no code that writes to it.
2. **From a WAD** in `sd:/wiiu/vm/wads`. The key comes from the console at that
   moment (Mocha's OTP request), is kept in memory, never logged or saved, and
   wiped. The ticket says which of the three keys it is (normal, Korean, Wii
   mode). If the console cannot give it, an `otp.bin` of the user's is used.

Nothing is downloaded from Nintendo. Every content must match the SHA-1 in the
title's TMD before it is stored. The installer is a library with host tests; the
menu asks for access to the console only while the screen for adding channels is
open.

### The file

`sd:/wiiu/vm/nand.bin`, in a format of our own. It is not a dump of a console's
NAND: that one is encrypted with keys of its console and has error correction for
flash memory, and neither helps us.

- **Clusters** of 16 KB, as on a Wii. A **table** lists the files and, for each
  cluster in use, its checksum.
- **Two headers.** Each holds a number that counts up, the place of a table and
  the table's checksum. The newer valid one counts.
- **A change never writes over data in use.** New data goes to free clusters and
  is flushed, then the new table, then the older of the two headers. Until that
  last write the old state is what is there; after it, the new one.
- **Header of a block,** after btrfs's `btrfs_header`: checksum, ID of the NAND,
  own place, generation and owner. A block's checksum is also kept by what refers
  to it, so an old block in the right place is noticed.
- **No balanced trees.** The tree has a fixed shape (header, table, nodes, block
  lists, data), as a Wii's NAND has at most 32,768 clusters: the whole index is
  about half a megabyte and is kept in memory, and free blocks are found by
  walking it.
- **At start** the newest header and its table are checked. If either is wrong,
  the other header is used: that is the rollback. Clusters of the previous state
  are not reused until the new one has been read back successfully.
- **Contents are checked as they are read.** A checksum of the whole file at each
  start was considered and rejected: the file can be 512 MB, which takes far too
  long to read from an SD card, and every save would make it wrong. "Check the
  NAND" in the menu reads everything, and an install checks what it wrote.

An install is one change: all of the title or nothing. A guest's writes are
grouped, and become a change when it closes the file, so a save is either the old
one or the new one.

### What people still need files for

- **Saves:** export to and import from a folder on the SD card.
- **Moving:** an existing `nand` folder is brought in once, and compared. It is
  then left alone; deleting it is up to the user.
- **Development:** `run_guest` and the tests keep the folder, behind the same
  interface, and a script converts between the two.

## Consequences

- One damaged file could take every channel and save with it, where a folder
  would lose one. The two headers cover interrupted writes, not a failing card:
  hence the checks, and the export of saves.
- Two programs must not change the file at once. The menu and the VM never run
  together, and the file says who has it open.
- The table and the clusters in it must be read before a guest starts; how long
  that takes on a console is to be measured.
- Installing needs Aroma's Mocha. Without it, WADs work with the user's `otp.bin`.

## Order of work

1. `vwii_probe`: can we read Wii mode's channels, and the keys? The keys: yes, on
   2026-12-29, all three.
2. The file format with host tests, including a cut at every write: done
   (`cpu/src/nand_image.c`).
3. The VM on the new file, and moving the folder in.
4. The installer and its screens: Wii mode, WADs, removing, saves.
