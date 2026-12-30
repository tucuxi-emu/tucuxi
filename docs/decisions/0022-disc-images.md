# 0022: Disc images are read as they are, and the disc's own loader runs

Status: accepted

## Context

A Wii disc holds partitions that are encrypted with a key of their own, which
is itself encrypted with a key of the console's. An image of a disc is an ISO,
or a WBFS file that leaves out what the game does not use. Most are larger than
the 4 GB that a file can have on the Wii U's SD card (FAT32).

[Disc images](../disc-images.md) describes the formats.

## Decision

- **Two formats, ISO and WBFS, each in one file or several.** The parts have
  the names other Wii tools give them: `game.wbfs` and `game.wbf1`; `game.iso`
  and `game.iso1`; `game.part0.iso` and `game.part1.iso`.
- **Layers that do not know each other.** `wii/disc.h` reads the container and
  the partitions. `/dev/di` (`wii/di.h`) and the start of a game
  (`wii/disc_boot.h`) use it.
- **The console's key is given, never kept.** It comes from the console itself or
  from the user's own dump, as for WADs (ADR 0020). Closing the disc wipes it.
- **The key that fits is found by trying.** The ticket has a number for its key,
  but images that were packed again can be wrong about it. The first block of
  data has a hash, which says whether a key is right.
- **Hashes are otherwise not checked, and signatures never.** Scrubbed images fail
  both. Clusters that were left out read as zeros.
- **The disc's own loader (the apploader) runs**, in the interpreter, before the
  game's CPU is made. Loading the DOL without it would be simpler, but some discs
  load more than that, and the loader also writes values the game reads.
- **A disc has the size of a real one**, whatever the size of the file: games
  read just past its end to see the drive fail.
- **Reading takes the guest's time that a drive needs**: 2 ms and then 8 MB a
  second. A game that starts several reads at once can depend on the first not
  being done before the last is asked for. Other requests are answered meanwhile.

## Consequences

- Reading a disc is reading a file and AES, on the guest's core, while the game
  waits. If that is too slow on a Wii U, another core can do it: the guest already
  gets its answers through a queue.
- Other containers (RVZ, WIA, CISO) are not read. They would go beside WBFS in
  `disc.c`.
- Discs whose games start other programs from the disc, or need a second disc, are
  not handled yet.
