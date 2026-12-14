#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build the wiimote smoke test inside the pinned devkitPro devkitPPC container.
#
# Nothing from devkitPro is installed on the host: the container image *is* the
# toolchain. The image is pinned by digest so repeated builds use identical
# tools. Any arguments are passed straight through to make, e.g. `./build.sh clean`.
set -euo pipefail

IMAGE="${DEVKITPPC_IMAGE:-docker.io/devkitpro/devkitppc@sha256:04bab308c032848c1ca5a09c02b4aaa4d505efd7996aab05b9a4eb15231b2868}"
# Prefer Apple's container CLI, then podman, then docker; CONTAINER_ENGINE overrides.
ENGINE="${CONTAINER_ENGINE:-}"
if [ -z "$ENGINE" ]; then
	for candidate in container podman docker; do
		if command -v "$candidate" >/dev/null 2>&1; then
			ENGINE="$candidate"
			break
		fi
	done
fi
: "${ENGINE:?no container engine found; install podman or docker, or set CONTAINER_ENGINE}"

src="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
name="$(basename "$src")"

# The Makefile derives TARGET from $(notdir $(CURDIR)), so mount the project
# under a directory whose name matches the program name (wiimote -> wiimote.dol).
"$ENGINE" run --rm \
	--volume "$src:/work/$name" \
	--workdir "/work/$name" \
	"$IMAGE" \
	make "$@"

if [ -f "$src/$name.dol" ]; then
	printf '\n==> %s\n' "$src/$name.dol"
	if command -v shasum >/dev/null 2>&1; then
		shasum -a 256 "$src/$name.dol"
	fi
fi
