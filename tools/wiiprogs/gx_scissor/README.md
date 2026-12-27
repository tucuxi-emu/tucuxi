# gx_scissor — the scissor, line and point size test

A Wii executable that cuts squares with the scissor box and draws lines and
points of five sizes, then exits with `sc`. Every shape has a grey frame around
where it belongs, drawn from plain rectangles without a scissor box.

## Expected picture

Each coloured shape fills its grey frame exactly, with nothing outside.

| Row | From left to right |
|---|---|
| Squares | red, cut from a larger square; red, green, blue and yellow quarters without gaps; green, moved by the scissor offset; an empty frame |
| Blue lines | 1, 4, 10, 20 and 42 pixels wide |
| Yellow lines | the same widths, as line strips |
| Green points | squares of the same sizes |

![The expected picture, drawn on a computer](../../../docs/images/gx-scissor-expected.png)

*Drawn on a computer from the frame `run_guest` saved, not a photo of a Wii.*

On a TV the picture is enlarged, so an edge can be off by one pixel.

## Build

```sh
./build.sh
```

Outputs `gx_scissor.dol` and `.elf` in this directory.

## Host check

```sh
../../../cpu/build/run_guest gx_scissor.dol 20000000
```

Expected: `halt: sc` after about 920,000 instructions and `gx frame completed=1
last draws=41 vertices=366 dropped=0`.

## On a Wii U

Copy the `.dol` to `sd:/wiiu/vm/test.dol` and open Tucuxi VM itself, not the menu,
so that the picture stays. It matched on 2026-12-26
([picture](../../../docs/hardware-testing.md)). The program has not been run on a
Wii.
