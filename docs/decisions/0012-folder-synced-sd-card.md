# 0012: The guest SD card is a host folder, synced at exit

Status: accepted; [0019](0019-sd-card-permissions.md) limits what each program sees

## Context

Wii homebrew lives on the front SD card: the Homebrew Channel starts
`sd:/apps/<name>/boot.dol`, and programs keep their settings and downloads
beside it (LibreShop writes `sd:/apps/libreshop/config.json` and downloads
apps into `sd:/apps`). libogc reaches the card through `/dev/sdio/slot0`
(`wiisd.c`) and libfat, so the guest needs a block device holding a FAT
file system.

The user wants the guest to "seem like a normal Wii homebrew environment":
putting an app on the card should be copying files into a folder, over FTP
on the Wii U, and what the guest writes should show up as files. Options:

1. **A disk image file** (`sd.img`). Simplest and crash-safe, but files go
   in and out only by mounting the image on a computer.
2. **A folder, synced** (Dolphin's "SD sync"): build a FAT32 volume from the
   folder when the VM starts and write the guest's changes back when it
   stops.
3. **A live virtual FAT** (QEMU's vvfat): translate every guest write to a
   host file operation as it happens. Writes arrive as sectors, so this
   means guessing file operations from half-written FAT state; QEMU's
   version is known for corrupting data.

## Decision

Option 2, chosen by the user (`cpu/src/sd.c`, `wii/sd.h`).

- **Layout.** An SDHC card (8 GiB, or larger up to 32 GiB if the folder
  needs it) with an MBR and one FAT32 partition at 4 MiB, 32 KiB clusters.
  The folder is walked depth first and every directory and file gets one
  contiguous run of clusters. Names keep their case through long-name
  entries; short names are generated (`NAME~1.EXT`).
- **No copy at start.** A data sector is read from its host file when the
  guest asks for it, so opening the card costs a directory walk, not the
  folder's size (which matters on the Wii U's SD card).
- **Writes go to memory.** An overlay keyed by sector holds everything the
  guest writes; the folder is untouched while the guest runs.
- **Sync at exit.** `wii_sd_sync()` reads the card's FAT and directories
  back. A file whose size, cluster run and sectors are unchanged is left
  alone; new or changed files are written to `<name>.tucuxi-new` and renamed
  into place after the walk; directories the guest made are created; what
  the guest deleted (or renamed away) is removed. Nothing is done if the
  guest never wrote.
- **vIOS** reports the slot as holding a high-capacity card IOS already
  initialised, which is libogc's short start-up path, and serves the host
  controller registers, the SD commands libogc sends and CMD17/18/24/25
  sector transfers.
- **Hosts.** The Wii U uses `sd:/wiiu/vm/sd/` and syncs in
  `vm_machine_destroy()` (HOME). `run_guest` uses `WII_SD_ROOT=<dir>`; without
  it the card starts empty and is thrown away.

## Consequences

- Copying files into the folder is all it takes to give the guest an app;
  the guest's saves and downloads appear as files after it exits.
- If the VM crashes, or the console is switched off, that run's writes are
  lost. The folder is never left half-written by a sync failure in the
  middle of a file: new contents are complete before they replace a file.
- Changes made to the folder while the guest runs are not seen by the
  guest, and a file changed on both sides is overwritten by the guest's
  copy at sync.
- Guest writes are held in memory; a guest that writes hundreds of MiB
  needs that much RAM.
- File timestamps on the card are fixed (2026-01-01); the guest's
  timestamps are not written back.
- Starting a homebrew app as the Homebrew Channel would (`argv[0]` of
  `sd:/apps/<name>/boot.dol`) and listing `sd:/apps` in the launcher are
  separate steps. (Both done since: `wii_launch_format()` and ADR 0013.)
