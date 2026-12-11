# vm_test — Phase 2 Wii U VM host

Runs the Phase 2 virtual-machine core on hardware. It:

- maps guest MEM1 (24 MiB) at `0xA0000000` and MEM2 (64 MiB) at `0xA2000000`
  with `OSAllocVirtAddr` + `OSMapMemory`, falling back to flat heap buffers if
  the mapping is refused;
- loads `sd:/wiiu/vm/test.dol` when present, otherwise runs a built-in
  three-instruction program that writes 42 to `0x80001000`;
- prints the halt reason, `r3` and the result word on the TV/GamePad console.

It is the Phase 2B hardware harness, not a launcher: full IOS services, GX and
guest thread scheduling are not implemented yet.

## Build

```sh
./build.sh
```

The script mounts the repository root because the app compiles the shared
`cpu/` sources. Outputs `build/vm_test.rpx` and `build/vm_test.wuhb`.

## Run

Copy `build/vm_test.wuhb` to `sd:/wiiu/apps/` and launch it from the Homebrew
Launcher. To run the Phase 1 guest fixture instead of the fallback:

```sh
cp cpu/tests/guest/start.dol /path/to/sd/wiiu/vm/test.dol
```

Expected output with the IPC fixture (`sd:/wiiu/vm/test.dol`):

```
vm_test: memory mapped
vm_test: loaded sd:/wiiu/vm/test.dol
vm_test: halt=sc pc=80003210
vm_test: r3=00000001 mem=00000001 00000000 00000001 00000002
```

fd=1, open result=0, ES title id `00000001:00000002`.

With the Phase 2 fixture instead, the result is `r3=0000002A` and
`mem[80001000]=0000002A`.

If the mapping fails, the first line says `flat`; the interpreter result should
be identical. If the DOL is missing or malformed, the fallback program runs.

The same fields are written to `sd:/vm_test.txt`, so a hardware run leaves a
file to copy back.
