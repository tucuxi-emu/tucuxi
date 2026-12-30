# disc_probe — can a Wii disc be read in Wii U mode?

Playing from a real disc needs the console's drive to give an Aroma app the
sectors of a Wii disc while the console is in Wii U mode. This program finds
out, and measures the speed.

| Part | Question | Good result |
|---|---|---|
| 1. drive state | Does the system know the disc? | `5 (a Wii disc)` in one of the lines |
| 2. devices | Which devices does it list for the drive? | — |
| 3. raw reads | Does one open, and is what it gives right? | `hash table: matches its TMD` |

The check follows the disc from its header to the hash table of the game, and
compares the table with the SHA-1 in the TMD. Both are stored unencrypted, so
this needs no key. After that it reads 32 MB in order and 16 blocks spread over the
disc. `source/check.c` has the check and does not depend on the Wii U.

## Safety

It only reads. FSA's raw write and format requests are not in the source, and
`/dev/odm` is only asked for the drive's state. No key is read.

The report has the disc's game ID.

## Build and run

```sh
./build.sh
```

Copy `build/disc_probe.wuhb` to `sd:/wiiu/apps/`, put a Wii disc in the drive and
start the program from the Wii U menu. Results are on the screen and in
`sd:/disc_probe.txt`. A tests again, for example with another disc; HOME leaves.
