#!/usr/bin/env sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Open an interactive devkitPPC shell with the repository mounted at /workdir.
# Handy for poking at the toolchain; normal builds should use the per-program
# build.sh, which pins the same image digest.
set -eu

image="${DEVKITPPC_IMAGE:-docker.io/devkitpro/devkitppc@sha256:04bab308c032848c1ca5a09c02b4aaa4d505efd7996aab05b9a4eb15231b2868}"
# Prefer Apple's container CLI, then podman, then docker; CONTAINER_ENGINE overrides.
engine="${CONTAINER_ENGINE:-}"
if [ -z "$engine" ]; then
	for candidate in container podman docker; do
		if command -v "$candidate" >/dev/null 2>&1; then
			engine="$candidate"
			break
		fi
	done
fi
: "${engine:?no container engine found; install podman or docker, or set CONTAINER_ENGINE}"
repo="$(cd "$(dirname "$0")/.." && pwd)"
src="${1:-$repo}"

exec "$engine" run --rm -it \
	--volume "$src:/workdir" \
	--workdir /workdir \
	"$image" \
	bash
