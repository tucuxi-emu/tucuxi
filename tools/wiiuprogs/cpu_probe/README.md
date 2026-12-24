# cpu_probe — hardware facts for the CPU-side plan

Small wut app that answers the questions `docs/cpu-side.md` depends on. It only
uses documented coreinit/WHB calls (no privileged instructions), so it is safe to
run on retail hardware.

## What it measures and why

| Line | Why it matters |
|---|---|
| `sys` | bus/core clock the guest will be told about; measured on a retail Wii U: 248.625 and 1243.125 MHz, ratio 5 |
| `fg` | foreground bucket address/size; upper bound on guest RAM |
| `mapVA` | the real `OSAllocVirtAddr`/`OSMapMemory` window |
| `phys` | physical memory available for mappings, and the data range |
| `mem1`/`mem2` | whether MEM1/MEM2 are visible to the app and how big |
| `query`/`valid` | what Cafe OS thinks of 0x80000000, 0x90000000, 0xA0000000, 0xF4000000 |
| `alloc 80000000` | expected failure; proves direct Wii mapping is impossible |
| `alloc 90000000` | same for MEM2 |
| `alloc auto` | where the allocator naturally puts a mapping |
| `alloc mapstart` | whether an explicit mapping at the window start works |
| `map page` | whether `OSMapMemory` works there and stays coherent through a write |

Predictions from the emulator model (decaf): `mapVA = 0xA0000000 + ~0x40000000`,
allocations at 0x80000000/0x90000000 fail, allocation at the window start
succeeds. The hardware results are in `docs/cpu-side.md`.

## Build

```sh
./build.sh
```

Produces `build/cpu_probe.rpx` and `build/cpu_probe.wuhb` with the pinned
devkitPro image (same digest as the other test programs).

## Run

- Wii U (Aroma/Tiramisu): copy `cpu_probe.wuhb` to `sd:/wiiu/apps/` and launch
  it from the Homebrew Launcher.
- Cemu 2.x: `Cemu -g build/cpu_probe.wuhb`.

The results are drawn on the TV and GamePad. The app also writes
`cpu_probe.txt` to the root of the SD card; that file is what to copy back into
`docs/cpu-side.md`.

Exit with HOME.
