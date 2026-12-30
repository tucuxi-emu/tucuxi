# Testing on a Wii U

Most of Tucuxi is tested on a PC, but only a real Wii U shows whether it
works where it matters. If you have a Wii U with homebrew access, running
the test programs and reporting the results is one of the most useful
contributions you can make.

## What you need

- A Wii U running the [Aroma](https://aroma.foryour.cafe/) homebrew
  environment, with an SD card.
- A PC that can build the programs: Podman, Docker or Apple's `container`
  (the build scripts fetch the pinned build image). Prebuilt test kits
  may be attached to issues that ask for hardware testing.
- Optional: a PC on the same network listening for UDP broadcasts on port
  4405 (for example `nc -ulk 4405`) to see `vm_test`'s log live.

You do not need any Nintendo files. The test programs are written for this
project.

## Running `vm_test`

`vm_test` is the hardware harness. It maps the Wii's memory, loads a Wii
program from the SD card, runs it in the VM and draws its graphics with GX2.

1. Build it: `TUCUXI_RECOMPILER=1 tools/wiiuprogs/vm_test/build.sh`, as
   releases are built. Without the variable it uses the much slower
   interpreter. Copy
   `tools/wiiuprogs/vm_test/build/vm_test.wuhb` to `sd:/wiiu/apps/`.
2. Build a test program and copy its `.dol` to `sd:/wiiu/vm/test.dol`, for
   example:

   ```sh
   tools/wiiprogs/gx_libogc_spin/build.sh
   cp tools/wiiprogs/gx_libogc_spin/gx_libogc_spin.dol <sd>/wiiu/vm/test.dol
   ```

3. Launch **Tucuxi VM** (`vm_test.wuhb`) from the Wii U menu. The background
   colour shows the state:

   | Colour | Meaning |
   |---|---|
   | blue | the guest is running |
   | green | the guest finished normally (`sc`) |
   | red | the guest stopped any other way (a crash or an unsupported instruction) |
   | grey | no `test.dol` was found; a built-in program ran instead |

4. When it is done, press HOME to quit and read `sd:/vm_test.txt`. HOME
   also stops a guest that is still running. The TV button is the guest's
   Wii Remote HOME.

`vm_test` also keeps a guest NAND at `sd:/wiiu/vm/nand`, created on the first
run. Delete the folder to start fresh.

### An installed title

The menu also lists the WiiWare titles in that NAND. Install one you own, with
your own console's key, into the folder on the SD card:

```sh
python3 tools/wad.py install <file.wad> --key <otp.bin> --nand <SD card>/wiiu/vm/nand
```

Keys and titles never go into the repository or a release. Saves are in
`title/00010001/<id>/data` there.

## Beside a release: Tucuxi Dev

`tools/dev-build.sh` builds the menu and the VM as **Tucuxi Dev** and **Tucuxi VM
Dev**. Copy the contents of `build-dev/` onto the SD card: the release stays
installed, so when something is wrong you can check whether the release does it
too. The menu shows the version beside its title: the commit, `nightly-<hash>` for
a [nightly build](ci.md), or a release's number.

| | Release | Dev |
|---|---|---|
| Apps | `launcher.wuhb`, `vm_test.wuhb` | `launcher_dev.wuhb`, `vm_test_dev.wuhb` |
| Test program | `sd:/wiiu/vm/test.dol` | `sd:/wiiu/vm/test_dev.dol` |
| Reports | `sd:/vm_test.txt`, `sd:/launcher.log`, ... | `sd:/vm_test_dev.txt`, `sd:/launcher_dev.log`, ..., and one folder [for each run](#sessions) |
| Changes to the Wii's SD card | `sd:/sd_changes.txt` | `sd:/sd_changes_dev.txt`, and in the run's folder |
| Start log | `sd:/vm_start.log` | `sd:/vm_start_dev.log` |
| Compiled shaders | `sd:/wiiu/vm/shader_store.bin` | `sd:/wiiu/vm/shader_store_dev.bin` |

Both use the same apps, Wii SD card, NAND and `config.ini`. Each menu starts the
VM it was built with. The dev build compiles its shaders again the first time a
program runs.

### Sessions

Tucuxi Dev also keeps the reports of every run, so several programs can be
tested in a row. Each run gets an ID such as `20261226-193512-classicube-3f2a`
and a folder `sd:/wiiu/vm/sessions/<id>/` with its reports and a `session.txt`:
the program's name, size and CRC-32, the commit Tucuxi was built from, when it
ran, how it ended, and whether the Wii SD card's files were all saved. It is
written at the start, so after a crash it still says `state=running`.

On a computer, `tools/sessions.py` collects them over FTP and compares them:

```sh
tools/sessions.py pull 192.168.1.20    # the Wii U's address
tools/sessions.py list
tools/sessions.py compare 3 last
```

The files and an SQLite index go into `~/.tucuxi/sessions`. Nothing is uploaded,
and nothing on the Wii U is changed or deleted: remove old session folders by
hand. Frame rate, speed and shares are medians of the slowest half of a run, so that
menus and loading do not hide how a program runs. Even so, compare runs of the
same scene.

## Reference results

These values come from the host VM and from a retail Wii U. A different
value on your console is worth reporting.

| Program | Expected `vm_test.txt` values | What you see |
|---|---|---|
| `gx_libogc_triangle` | `halt=sc`, `frames=1` | a red, green and blue triangle on green at first, then a black one: the program selects a texture it never sets, which the TEV shader reads as black (expected from the code, not yet noted on a console) |
| `gx_libogc_spin` | `halt=sc`, `mem80001000=00000E10`, `frames=3600` | a triangle turning for a minute at 60 fps |
| `gx_cpu_bench` | `halt=sc`, `mem80001000=00000258`, `mem80001004=B5FEFF78`; on the `perf` line, about 22 MIPS with the recompiler (0.1.0 to 0.2.1; not measured since) or 4 with the interpreter | a spinning triangle above a filling progress bar, about 42 fps with the recompiler or 7.5 with the interpreter |

The `perf` line reports the guest's speed (`mips`), its frame rate
(`guest_fps`, pictures shown) and how much of the time its CPU was busy.

### `gx_cull`: which winding is GX's front face

`gx_cull` draws four quads left to right, one per cull mode (`GX_CULL_NONE`,
`GX_CULL_FRONT`, `GX_CULL_BACK`, `GX_CULL_ALL`), each wound counter-clockwise as
seen by the viewer and textured magenta (top-left) and cyan (top-right). Run it as
`test.dol` from Tucuxi VM itself, not the launcher, so that the picture stays.

**Expected:** column 1 shows the quad, column 2 shows it, column 3 hides it,
column 4 shows nothing, and cyan is on the right of each quad. The columns overlap
a little, and the first one starts outside the picture.

![Two textured quads on the left half of the picture, nothing on the right](images/wiiu-gx-cull.jpg)

*On a retail Wii U, 2026-12-26: as expected, with `halt=sc` and nothing dropped.*

What a Wii draws comes from libogc's documentation; the program has not been run
on a Wii or in Dolphin. [Its README](../tools/wiiprogs/gx_cull/README.md) has the
reasoning.

### `gx_light`: colour and lighting

Eight shapes, one per lighting feature. Run it as `test.dol` from Tucuxi VM itself.
[Its README](../tools/wiiprogs/gx_light/README.md) has the expected picture.

![Four balls above two plates, a ball and a plate, each lit differently](images/wiiu-gx-light.jpg)

*On a retail Wii U, 2026-12-26: as expected, with `halt=sc` and nothing dropped.*

### `gx_scissor`: scissor box, line and point sizes

Every coloured shape has to fill its grey frame, and the fourth frame at the top
stays empty. Run it as `test.dol` from Tucuxi VM itself.
[Its README](../tools/wiiprogs/gx_scissor/README.md) has the expected picture.

![Squares, lines and points of several sizes, each inside a grey frame](images/wiiu-gx-scissor.jpg)

*On a retail Wii U, 2026-12-26: as expected, with `halt=sc` and nothing dropped.*

### `gx_mipmap`: mipmaps, LOD bias, anisotropic filtering

Each smaller version of the texture has a colour of its own, with a clean white
quarter. Run it as `test.dol` from Tucuxi VM itself.
[Its README](../tools/wiiprogs/gx_mipmap/README.md) has the expected picture.

![Two rows of coloured squares above two chequered floors with bands of colour](images/wiiu-gx-mipmap.jpg)

*On a retail Wii U, 2026-12-26: as expected, with `halt=sc` and nothing dropped.*

### `gx_copies`: copies at half size, in greyscale and of the depth

Each copy of the picture is above the same picture drawn from plain colours, so
the upper and lower half of all fifteen must look the same. Run it as `test.dol`
from Tucuxi VM itself.
[Its README](../tools/wiiprogs/gx_copies/README.md) says what each one is.

![Fifteen pictures of four coloured or grey squares, each drawn twice](images/wiiu-gx-copies.jpg)

*On a retail Wii U, 2026-12-26: as expected, every colour equal in the screenshot,
with `halt=sc`, `efb_copies=15` and `efb_failed=0`.*

### `gx_pixel`: logic operations, fog, depth from a texture, alpha

Each effect is above the same picture drawn from plain colours, so the upper and
lower half of all 38 must look the same. Run it as `test.dol` from Tucuxi VM itself.
[Its README](../tools/wiiprogs/gx_pixel/README.md) says what each one is.

![Five rows of small coloured pictures, each drawn twice](images/wiiu-gx-pixel.jpg)

*On a retail Wii U, 2026-12-26: as expected, with `halt=sc` and `efb_copies=3`. 36
are equal in the screenshot; the two with a gradient differ by at most 5 of 255.*

## Reporting

Open a **Hardware test report** issue and include:

- the whole `vm_test.txt`;
- the program you ran and the commit you built from (`git rev-parse HEAD`);
- the Wii U model, region and system version, and your Aroma version and
  plugins;
- what you saw, and the frame rate if you have an overlay that shows it.
  A photo is welcome if the picture looks wrong.
