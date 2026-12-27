# gx_mipmap — the mipmap test

A Wii executable that draws a texture whose smaller versions (levels) each have
a colour of their own, so that the picture shows which level was used, then exits
with `sc`. The levels are red (32x32), green, blue, yellow, magenta (2x2) and
cyan (1x1). All but cyan have a white top left quarter.

## Expected picture

| Row | From left to right |
|---|---|
| Top: LOD range | red, green, blue, yellow, magenta, cyan squares; each but cyan with one clean white quarter |
| Middle: LOD bias | red, green, blue squares; 8 by 8 small red and white tiles; a red square (no mip filter); a square between red and green (levels mixed) |
| Bottom: two floors | bands from red in front to cyan in the distance, changing smoothly. On the right (anisotropic) each band starts further away |

The middle row avoids sizes at the border between two levels, so it is the same on
a Wii and on a TV that shows Tucuxi's picture enlarged. The floors' bands start
further away the larger the picture is.

## Build

```sh
./build.sh
```

Outputs `gx_mipmap.dol` and `.elf` in this directory.

## Host check

```sh
WII_GX_DUMP=1 ../../../cpu/build/run_guest gx_mipmap.dol 20000000
```

Expected: `halt: sc` after about 940,000 instructions, `gx frame completed=1 last
draws=14 vertices=56 dropped=0`, and states 0 to 5 with `levels=1` to `levels=6`.

## On a Wii U

Copy the `.dol` to `sd:/wiiu/vm/test.dol` and open Tucuxi VM itself, not the menu,
so that the picture stays. It matched on 2026-12-26
([picture](../../../docs/hardware-testing.md)). The program has not been run on a
Wii.
