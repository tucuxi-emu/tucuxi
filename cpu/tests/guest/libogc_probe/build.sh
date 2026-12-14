#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build the minimal libogc probe inside the pinned devkitPro container.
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

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

"$ENGINE" run --rm \
	--volume "$here":/work/libogc_probe \
	--workdir /work/libogc_probe \
	"$IMAGE" \
	make

ls -l "$here/libogc_probe.dol" "$here/libogc_probe.elf"
