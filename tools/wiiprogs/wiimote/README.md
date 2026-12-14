# wiimote — WPAD smoke test

The first end-to-end check for Tucuxi: a minimal libogc program that brings up
video, the console and the Wii Remote subsystem, then prints live IR and button
state for all four remote slots. It is the unmodified devkitPro WPAD example
(`wiimote.c`), kept small on purpose — if this runs, the toolchain, libogc and
container build path are sound.

## Build

Requirements: a container engine. `build.sh` uses the first it finds among
Apple's `container` CLI (macOS 26 or newer), Podman and Docker; see
`CONTAINER_ENGINE` below.

```sh
./build.sh
```

First run pulls the image. Output:

- `wiimote.dol` — bootable Wii executable (what you copy to hardware)
- `wiimote.elf` — linked ELF with debug symbols
- `build/` — object files

Clean with `./build.sh clean`.

### Reproducibility

The build runs in the project's build image (`devkitpro/devkitppc` plus
CafeGLSL, see `tools/container/README.md`), pinned by digest in
`tools/container/env.sh`:

```
ghcr.io/tucuxi-emu/devkitppc-cafeglsl@sha256:e0d661cdc76ac194c3c36bc709be4a7cebd6d2709b94bdfa7118092600a2b9f9
```

That image ships devkitPPC r51-1 and libogc 3.2.1-1, so the compiler and libraries
do not drift between machines or over time. Nothing is installed on the host. Two
clean builds from the same source produce byte-identical output (`wiimote.dol`
sha256 `385fa650…`, verified 2026-12-11). To use a different pin, override
`DEVKITPPC_IMAGE`; to pick an engine explicitly, set
`CONTAINER_ENGINE=docker` (or `podman`, or `container`):

```sh
DEVKITPPC_IMAGE=docker.io/devkitpro/devkitppc@sha256:<digest> ./build.sh
CONTAINER_ENGINE=docker ./build.sh
```

The Makefile names its output after the working directory (`$(notdir $(CURDIR))`).
`build.sh` mounts the project as `/work/wiimote` so the artifacts keep the
`wiimote` name; running `make` by hand from a differently named path would
produce differently named outputs.

## Run

On a Wii with the Homebrew Channel:

1. Copy `wiimote.dol` to the SD card as `apps/wiimote/boot.dol`.
2. Launch it from the Homebrew Channel.
3. Or, with network enabled in HBC: `wiiload wiimote.dol`.

In Dolphin:

```sh
open -a Dolphin wiimote.dol
# or: /Applications/Dolphin.app/Contents/MacOS/Dolphin -e wiimote.dol
```

Controls:

- `+` — toggle searching for additional Wii Remotes (all remotes disconnect
  while searching; searching stops after about a minute)
- `HOME` — exit back to the launcher

The screen shows `x`, `y` and `angle` for each connected remote, or
`Disconnected` for empty slots.

## Scope

Verified here: the container build produces a valid PowerPC DOL and Dolphin
boots it. Real Wii Remote pairing needs actual hardware; Dolphin's emulated
remotes work for a first look but do not prove Bluetooth behaviour on a console.
