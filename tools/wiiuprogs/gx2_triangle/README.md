# gx2_triangle — Wii U GX2 smoke test

The first target-side check for Tucuxi. A minimal wut program that initialises
GX2 (via WHBGfx), loads a bundled GFD shader, and draws an animated triangle on
both the TV and the GamePad. If this builds and runs, the Wii U toolchain, GX2
pipeline and `.wuhb` packaging all work — the foundation of the `gxToGx2` layer.

Copied from devkitPro's [wiiu-examples](https://github.com/devkitPro/wiiu-examples)
(`graphics/gx2/gx2_triangle`), which is public domain, with a container build
script and notes added here.

## Build

Same pinned build image as the Wii side (devkitPro's plus CafeGLSL, digest in
`tools/container/env.sh`); it contains devkitPPC, wut and CMake.

```sh
./build.sh          # configure + build
./build.sh clean    # remove build/
```

Outputs in `build/`:

- `gx2_triangle.rpx` — Wii U executable (ELF-derived)
- `gx2_triangle.wuhb` — homebrew bundle with `content/pos_col_shader.gsh` mounted
  at `/vol/content/`
- `gx2_triangle.elf`, `.map`, `.lst` — debug/symbol artefacts

The shader is preassembled. To change it, edit `pos_col_shader.vsh`/`.psh` and
regenerate with
[latte-assembler](https://github.com/decaf-emu/decaf-emu):
`latte-assembler assemble --vsh=pos_col_shader.vsh --psh=pos_col_shader.psh content/pos_col_shader.gsh`.

## Run

- **Cemu 2.x:** `Cemu -g build/gx2_triangle.wuhb` (or File → Load).
- **Wii U (Aroma/Tiramisu):** copy `gx2_triangle.wuhb` to `sd:/wiiu/apps/` and
  launch it from the Homebrew Launcher; the `.rpx` also works from an app folder
  with a `meta.xml`.

Expected: blue TV background, magenta GamePad background, and the same animated
triangle on both. `WHBLogUdpInit` sends logs to UDP port 4405.

## Reproducibility

The same image digest as `tools/wiiprogs/wiimote` pins the compiler, wut and
CMake, so the `.rpx`/`.wuhb` do not depend on host packages. Unlike the Wii
build, this example uses CMake (`wut.toolchain.cmake`) rather than `wut_rules`.
