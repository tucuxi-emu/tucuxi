# priv_probe — privilege and exception behaviour

The risky companion to `cpu_probe`. It answers whether the CPU-side design can
take a fast path or must translate every memory access.

## Tests

| Test | Question | What a result means |
|---|---|---|
| `tw` | can an app install a program-exception callback and resume? | `traps=1` means fault handling works |
| `mfmsr` | are app threads supervisor or user mode? | `traps=0` means supervisor (huge fast path); `traps=1` means user mode |
| `dcbi` | are cache-control instructions available? | same supervisor/user signal |
| `dsi` | can a DSI callback catch a bad load and resume? | `traps=1` means fault-driven MMIO is viable |

The `mfmsr` and `dcbi` results together decide whether we can program BATs and
map `0x80000000` directly, or whether the segment-table/DBT plan stands.

## Warning

This app deliberately triggers exceptions. If Cafe OS does not resume from the
callback, the app will hang or crash. Run `cpu_probe` first, keep the console
power-cycleable, and don't run this while something unsaved is open.

It does not touch storage, IOS, the optical drive, or any hardware registers
beyond the instructions above. Each step is written to the SD card *before* it
runs, so a hang leaves a trail.

## Build

```sh
./build.sh
```

## Run

Copy `priv_probe.wuhb` to `sd:/wiiu/apps/` and launch from the Homebrew
Launcher (or Cemu 2.x with `Cemu -g build/priv_probe.wuhb`). Results appear on
screen and in `priv_probe.txt` on the SD root.

If it hangs, the last `test ...: start` line in the file is the test that failed.
