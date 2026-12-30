# vwii_probe — can channels be installed without a PC?

Answers the two questions of [ADR 0020](../../../docs/decisions/0020-nand-file-and-installer.md)
on a console with Aroma:

| Part | Question | Good result |
|---|---|---|
| 1. keys | Can an app read the console's own Wii keys, to install a WAD? | `present` for the normal key |
| 2. channels | Can it read the channels installed in Wii mode, stored decrypted? | `ok` for every content, `bad 0` |

Each content is compared with the SHA-1 in its title's TMD, which it can only
match when it is decrypted. The last line gives the reading speed.

## Safety

It only reads. The Wii mode storage has no read-only mount, so the source holds
to that: files are opened with mode `r`, and there is no call that writes,
creates, renames or removes. Keys are never shown, logged or saved.

The report lists the four-letter codes of the channels installed on the console.

## Build and run

```sh
./build.sh
```

Copy `build/vwii_probe.wuhb` to `sd:/wiiu/apps/` and start it from the Wii U
menu. Results are on the screen and in `sd:/vwii_probe.txt`. HOME leaves.
