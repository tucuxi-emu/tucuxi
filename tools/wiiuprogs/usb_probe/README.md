# usb_probe — can games be read from a USB drive?

For games on a USB drive, Tucuxi needs the drive's raw sectors: Wii U mode itself
only mounts drives it formatted. This program opens `/dev/usb01` and `/dev/usb02`,
lists the partitions and their formats, and measures the speed. It does the same
with the SD card, to compare.

| Line | Meaning |
|---|---|
| `partition 1: exFAT` | What is on the drive (`wii/drive.h`) |
| `in order, 256 KB a read` | Reading a large file from start to end |
| `jumping, 32 KB a read` | Reading small parts all over a disc image; a game waits this long |
| `worst` | The longest single read, in microseconds |

## Safety

It only reads: `vm/raw_device.h` has no function that writes. Use a drive with
nothing important on it all the same. **When the Wii U offers to format the
drive, say no.**

## Build and run

```sh
./build.sh
```

Copy `build/usb_probe.wuhb` to `sd:/wiiu/apps/` and start it from the Wii U menu.
Results are on the screen and in `sd:/usb_probe.txt`. A tests again; HOME leaves.
