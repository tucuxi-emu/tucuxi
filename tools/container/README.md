# Build image

Tucuxi's Wii and Wii U programs build in a container: devkitPro's devkitPPC
image, pinned by digest, plus [CafeGLSL](https://github.com/Exzap/CafeGLSL),
the GLSL-to-GX2 shader compiler the TEV shader path uses (ADR 0004).
CafeGLSL is not a devkitPro package, so this image adds its Wii U static
library release as a portlib, checked against its published SHA-256:

- `$DEVKITPRO/portlibs/wiiu/lib/libcafeglsl.a`, with CMake
  (`find_package(cafeglsl)`, target `cafeglsl::cafeglsl`) and pkg-config
  files;
- `$DEVKITPRO/portlibs/wiiu/include/cafeglsl/CafeGLSLCompiler.h`;
- its licence (MIT) in `$DEVKITPRO/portlibs/wiiu/licenses/cafeglsl/`.

Notes for programs that link it: it is C++ inside, so the project needs the
`CXX` language enabled; the final link needs `--gc-sections`, which wut
already passes; and it adds about 12.6 MB of code and data to an app (a
2.9 MB `.rpx` for a minimal program). Version 1.0.0-rc1 is a release
candidate; it is the first release built as a static library.

## Where it lives

`.github/workflows/devkitppc-image.yml` builds this Dockerfile and publishes
it to the GitHub Container Registry as
`ghcr.io/tucuxi-emu/devkitppc-cafeglsl`, tagged with the CafeGLSL version
and the commit. It runs when this directory or the workflow changes on
`main`, or by hand; pull requests build the image without publishing it.
Build scripts and CI use the image by digest, so a new publish changes
nothing until the pin is updated.

The package must be public for contributors and the Forgejo runner to pull
it without credentials (a one-time setting in the package's settings on
GitHub).

## Building it locally

```sh
container build -t tucuxi-devkitppc tools/container   # or: docker build / podman build
CONTAINER_ENGINE=... DEVKITPPC_IMAGE=tucuxi-devkitppc tools/wiiuprogs/vm_test/build.sh
```

The image is `linux/amd64`, like devkitPro's; on Apple silicon it runs
under emulation.

## Updating

- CafeGLSL: change `CAFEGLSL_VERSION` and `CAFEGLSL_SHA256` (from the
  release's download table), then update the pin after the new publish.
- devkitPro: change `DEVKITPPC_IMAGE` to the new upstream digest, likewise.
