# disc_probe — can a Wii disc be read in Wii U mode?

Playing from a real disc needs the console's drive to give an Aroma app the
sectors of a Wii disc while the console is in Wii U mode. This program finds
out, and measures the speed.

| Part | Question | Good result |
|---|---|---|
| 1. drive state | Does the system know the disc? | `5 (a Wii disc)` in one of the lines |
| 2. devices | Which devices does it list for the drive? | — |
| 3. raw reads | Does one open, and is what it gives right? | `hash table: matches its TMD` |
| 4. spinning | If not: does it work once the motor was woken? | the same |

The check follows the disc from its header to the hash table of the game, and
compares the table with the SHA-1 in the TMD. Both are stored unencrypted, so
this needs no key. After that it reads 32 MB in order and 16 blocks spread over the
disc. `source/check.c` has the check and does not depend on the Wii U.

## Safety

It writes nothing. FSA's raw write and format requests are not in the source.
`/dev/odm` is asked for the drive's state and, when a Wii disc cannot be read, to
start the motor. No key is read.

The report has the disc's game ID.

## Results

On a Wii U with Aroma and a retail Wii disc (2026-12-30), without part 4: the state
is `a Wii disc` and `/dev/odd01` opens, but it has no size and every read fails with
`MEDIA_NOT_READY` (-196672).

## Build and run

```sh
./build.sh
```

Copy `build/disc_probe.wuhb` to `sd:/wiiu/apps/`, put a Wii disc in the drive and
start the program from the Wii U menu. Results are on the screen and in
`sd:/disc_probe.txt`. A tests again, for example with another disc; HOME leaves.
