# gx_light — the colour channel and lighting test

A Wii executable that draws eight shapes, one for each thing the Wii's two
colour channels can do, and exits with `sc`. All lights are set up with libogc's
own functions (`GX_InitLightSpot()`, `GX_InitSpecularDir()`, ...), so the test also
checks that Tucuxi reads the registers the way libogc writes them.

## Expected picture

| | Column 1 | Column 2 | Column 3 | Column 4 |
|---|---|---|---|---|
| **Top** | plain orange ball: the material register | ball from red on the left to green on the right: vertex colours | white ball lit from the upper left, dark grey at the lower right: one light and ambient | ball red on the left, blue on the right: lights 0 and 7 |
| **Bottom** | black plate with a round yellow spot in the middle: a spotlight | plate bright at the left edge, darker to the right: falloff with distance | navy ball with a white highlight at the upper left: a specular light in channel 1, added by the TEV | plate from white on the left to green on the right: alpha from the vertices, colour from the register |

![The expected picture, drawn on a computer](../../../docs/images/gx-light-expected.png)

*Drawn on a computer from the frame `run_guest` saved, not a photo of a Wii.*

## Build

```sh
./build.sh
```

Outputs `gx_light.dol` and `.elf` in this directory.

## Host check

```sh
../../../cpu/build/run_guest gx_light.dol 20000000
```

Expected: `halt: sc` after about 2,100,000 instructions and `gx frame completed=1
last draws=104 vertices=4176 dropped=0`.

## On a Wii U

Copy the `.dol` to `sd:/wiiu/vm/test.dol` and open Tucuxi VM itself, not the menu,
so that the picture stays. It matched on 2026-12-26
([picture](../../../docs/hardware-testing.md)). The formulas come from Dolphin's source; the program has
not been run on a Wii.
