# Continuous integration

The repository uses Forgejo Actions (the server reports Forgejo 16.0.6). The
workflow lives at:

```
.forgejo/workflows/ci.yml
```

It runs on pushes to `main`, on pull requests, and on manual dispatch.

## Jobs

### `host` — host VM, tests and docs

Runs on `ubuntu-latest`, installs CMake, Doxygen and Python, then executes
`tools/check.sh`. That script:

- configures and builds `cpu/` with `-Wall -Wextra -Werror`;
- runs the C test suite via CTest;
- runs the Python tests for `tools/progress.py`;
- validates `docs/progress.json`;
- regenerates the Doxygen HTML.

### `devkitpro` — Wii and Wii U builds

Runs inside the pinned image:

```
docker.io/devkitpro/devkitppc@sha256:04bab308c032848c1ca5a09c02b4aaa4d505efd7996aab05b9a4eb15231b2868
```

It builds:

- `tools/wiiprogs/wiimote` with the wut/Wii Makefile (`wiimote.dol`);
- `gx2_triangle`, `cpu_probe`, `priv_probe` and `vm_test` with CMake and
  `wut.toolchain.cmake` (`.rpx` + `.wuhb`);
- the hand-written guest fixtures and unmodified-libogc probe with devkitPPC.

The job also builds the host VM inside the container and runs the libogc probe
through `main`, checking the ES result and title-id words after its `sc` exit.

`tools/ci-devkitpro.sh` asserts that every expected artifact exists and is
non-empty. It builds into `build-ci/` so CI never touches a developer's
`build/` directory.

## Runner requirements

- A runner with the `ubuntu-latest` label. If your runner uses a different
  label, change both `runs-on` entries. The label must map to a Docker (or
  Podman) image; the `devkitpro` job then overrides the image with `container:`.
- Docker support for the `devkitpro` job's `container:` block. If the runner
  cannot run job containers, disable that job or move the commands into a
  script executed on a machine with the devkitPro image.

No repository secrets are required. Checkout uses the runner's scoped token.

### Checkout details

The `host` job uses `actions/checkout@v4`, resolved through the instance's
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
  docker.io/devkitpro/devkitppc@sha256:04bab308c032848c1ca5a09c02b4aaa4d505efd7996aab05b9a4eb15231b2868 \
  tools/ci-devkitpro.sh

tools/wiiprogs/wiimote/build.sh        # individual programs, via Apple container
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
