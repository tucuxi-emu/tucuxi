# Testing on a Wii U

Most of Tucuxi is tested on a PC, but only a real Wii U shows whether it
works where it matters. If you have a Wii U with homebrew access, running
the test programs and reporting the results is one of the most useful
contributions you can make.

## What you need

- A Wii U running the [Aroma](https://aroma.foryour.cafe/) homebrew
  environment, with an SD card.
- A PC that can build the programs: Podman, Docker or Apple's `container`
  (the build scripts fetch the pinned devkitPro image). Prebuilt test kits
  may be attached to issues that ask for hardware testing.
- Optional: a PC on the same network listening for UDP broadcasts on port
  4405 (for example `nc -ulk 4405`) to see `vm_test`'s log live.

You do not need any Nintendo files. The test programs are written for this
project.

## Running `vm_test`

`vm_test` is the hardware harness. It maps the Wii's memory, loads a Wii
program from the SD card, runs it in the VM and draws its graphics with GX2.

1. Build it: `tools/wiiuprogs/vm_test/build.sh`. Copy
   `tools/wiiuprogs/vm_test/build/vm_test.wuhb` to `sd:/wiiu/apps/`.
2. Build a test program and copy its `.dol` to `sd:/wiiu/vm/test.dol`, for
   example:

   ```sh
   tools/wiiprogs/gx_libogc_spin/build.sh
   cp tools/wiiprogs/gx_libogc_spin/gx_libogc_spin.dol <sd>/wiiu/vm/test.dol
   ```

3. Launch **Tucuxi** (`vm_test.wuhb`) from the Wii U menu. The background
   colour shows the state:

   | Colour | Meaning |
   |---|---|
   | blue | the guest is running |
   | green | the guest finished normally (`sc`) |
   | red | the guest stopped any other way (a crash or an unsupported instruction) |
   | grey | no `test.dol` was found; a built-in program ran instead |

4. When it is done, press HOME to quit and read `sd:/vm_test.txt`. While
   the guest is still running, hold HOME for 1.5 seconds to stop it (a tap
   goes to the guest).

`vm_test` also keeps a guest NAND at `sd:/wiiu/vm/nand`, created on the first
run. Delete the folder to start fresh.

## Reference results

These values come from the host VM and from a retail Wii U. A different
value on your console is worth reporting.

| Program | Expected `vm_test.txt` values | What you see |
|---|---|---|
| `gx_libogc_triangle` | `halt=sc`, `frames=1` | a red, green and blue triangle on green |
| `gx_libogc_spin` | `halt=sc`, `mem80001000=00000E10`, `frames=3600` | a triangle turning for a minute at 60 fps |
| `gx_cpu_bench` | `halt=sc`, `mem80001000=00000258`, `mem80001004=B5FEFF78`; on the `perf` line, about 4 MIPS with the interpreter | a spinning triangle above a filling progress bar, about 7.5 fps |

### `gx_cull`: which winding is GX's front face

The GX2 renderer leaves culling off until this test has run on a console,
because GX's front face through this project's clip space is not verified.
`gx_cull` draws four quads left to right, one per cull mode (`GX_CULL_NONE`,
`GX_CULL_BACK`, `GX_CULL_FRONT`, `GX_CULL_ALL`), each wound clockwise as seen
by the viewer and textured magenta (top-left) over cyan (top-right):

```sh
tools/wiiprogs/gx_cull/build.sh
cp tools/wiiprogs/gx_cull/gx_cull.dol <sd>/wiiu/vm/test.dol
```

**Expected** (and the value the renderer assumes): column 1 shows the quad,
column 2 hides it, column 3 shows it, column 4 shows nothing, and cyan is on
the right of each quad. Report the four columns, and whether cyan is on the
right or the left, in a hardware report. Then set `GX_CULL_VERIFIED` (and
`GX_CULL_FRONT_FACE` if cyan was mirrored) in `gxToGx2/include/gx/cull.h`.

The `perf` line reports the interpreter's speed (`mips`), the guest frame
rate (`guest_fps`) and how much of the time the interpreter was busy.

## Reporting

Open a **Hardware test report** issue and include:

- the whole `vm_test.txt`;
- the program you ran and the commit you built from (`git rev-parse HEAD`);
- the Wii U model, region and system version, and your Aroma version and
  plugins;
- what you saw, and the frame rate if you have an overlay that shows it.
  A photo is welcome if the picture looks wrong.
