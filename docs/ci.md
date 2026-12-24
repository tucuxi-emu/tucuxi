# Continuous integration

The same two jobs are defined twice (a third, for the build image, runs only on
GitHub):

- `.github/workflows/ci.yml` for GitHub Actions, the public CI;
- `.forgejo/workflows/ci.yml` for the maintainer's self-hosted Forgejo mirror
  (Forgejo 16).

Both run on pushes to `main`, on pull requests, and on manual dispatch. Keep
them in step when changing either; the work itself lives in `tools/check.sh`
and `tools/ci-devkitpro.sh`, so the workflow files stay small.

## Jobs

### `host` — host VM, tests and docs

Runs on `ubuntu-latest`, installs CMake, Doxygen and Python, then executes
`tools/check.sh`. That script:

- configures and builds `cpu/` with `-Wall -Wextra -Werror`;
- runs the C test suite via CTest;
- builds and tests `gxToGx2/` on its own;
- builds and tests the launcher's menu (its icon tests only where libpng is
  installed, which this job does not do);
- validates `docs/progress.json`;
- runs the Python tests in `tools/tests` (the progress report, the build image
  pin, the GitHub project file, and the WAD, WBFS and REL tools);
- regenerates the Doxygen HTML.

### `devkitPPC image` — the build image with CafeGLSL

`.github/workflows/devkitppc-image.yml` builds `tools/container/Dockerfile`
(the pinned devkitPPC image plus CafeGLSL, checked against its SHA-256) and
publishes it as `ghcr.io/tucuxi-emu/devkitppc-cafeglsl`, tagged with the
CafeGLSL version and the commit. It runs when `tools/container/` or the
workflow changes on `main`, or by hand, and reports the digest to pin in the
job summary; pull requests build without publishing. See
`tools/container/README.md`.

### `devkitpro` — Wii and Wii U builds

Runs inside the pinned image (`tools/container/env.sh`, which every build
script sources; `tools/tests/test_build_image.py` checks the workflows and
docs repeat the same digest):

```
ghcr.io/tucuxi-emu/devkitppc-cafeglsl@sha256:e0d661cdc76ac194c3c36bc709be4a7cebd6d2709b94bdfa7118092600a2b9f9
```

It builds:

- the Wii programs `wiimote`, `gx_raw_triangle`, `gx_libogc_textured` and
  `rel_probe` with devkitPro's Makefiles (`.dol`);
- every program in `tools/wiiuprogs/` with CMake and `wut.toolchain.cmake`
  (`.rpx` + `.wuhb`), and with them the libraries in `lib/`;
- the hand-written guest fixtures, and the libogc fixtures `libogc_probe`,
  `wpad_input`, `bte_init`, `isfs_probe` and `sd_probe`.

The job also builds the host VM inside the container, runs its tests, and runs
the libogc fixtures, `rel_probe` and `gx_libogc_textured` in it, checking the
result words, the files on the SD card and the decoded GX state.

`tools/ci-devkitpro.sh` asserts that the artifacts exist and are non-empty. Its
CMake builds go into `build-ci/`, apart from a developer's `build/`. The Wii
programs and libogc fixtures are built in place, after a `make clean`.

## Runner requirements

- A runner with the `ubuntu-latest` label. If your runner uses a different
  label, change both `runs-on` entries. The label must map to a Docker (or
  Podman) image; the `devkitpro` job then overrides the image with `container:`.
- Docker support for the `devkitpro` job's `container:` block. If the runner
  cannot run job containers, disable that job or move the commands into a
  script executed on a machine with the devkitPro image.

No repository secrets are required. Checkout uses the runner's scoped token.

### Checkout details

On GitHub, both jobs use `actions/checkout@v4` on the runner, and the
`devkitpro` job runs `tools/ci-devkitpro.sh` with `docker run` in the pinned
image, so nothing has to run inside the image except the build.

On Forgejo, the `host` job uses `actions/checkout@v4`, resolved through the instance's
`DEFAULT_ACTIONS_URL`. The `devkitpro` image has no Node, so a JavaScript action
would fail there; that job checks out with `git` instead, using the
`FORGEJO_TOKEN` environment variable the runner provides and the
`GITHUB_SERVER_URL` / `GITHUB_REPOSITORY` / `GITHUB_REF` variables Forgejo sets
for compatibility.

## Local equivalents

```sh
tools/check.sh                         # host job

# All Wii/Wii U artifacts, inside the pinned image:
container run --rm -v "$PWD":/work -w /work \
  ghcr.io/tucuxi-emu/devkitppc-cafeglsl@sha256:e0d661cdc76ac194c3c36bc709be4a7cebd6d2709b94bdfa7118092600a2b9f9 \
  tools/ci-devkitpro.sh

tools/wiiprogs/wiimote/build.sh        # individual programs
tools/wiiuprogs/gx2_triangle/build.sh
cpu/tests/guest/build.sh
```

The build scripts use the first engine they find among Apple's `container`
CLI, `podman` and `docker`; set `CONTAINER_ENGINE` to choose one explicitly,
or run the commands directly inside the pinned image.

## Artifacts

The workflow does not upload artifacts yet; it verifies them. If downloadable
builds are wanted, add an artifact action and upload:

- `tools/wiiprogs/wiimote/wiimote.dol`
- `tools/wiiuprogs/*/build-ci/*.rpx`
- `tools/wiiuprogs/*/build-ci/*.wuhb`
- `tools/wiiuprogs/vm_test/build-ci/vm_test.wuhb`
- `cpu/tests/guest/start.dol`
