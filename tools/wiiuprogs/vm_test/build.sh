#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build the Phase 2 VM host inside the pinned devkitPro container.
#
# This program compiles the shared cpu/ sources, so the repository root is
# mounted and CMake is pointed at the program subdirectory.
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
repo="$(cd "$here/../../.." && pwd)"
program="tools/wiiuprogs/vm_test"

"$ENGINE" run --rm \
	--volume "$repo:/work" \
	--workdir /work \
	"$IMAGE" \
	bash -lc "cmake -S $program -B $program/build \
		-DCMAKE_TOOLCHAIN_FILE=\$DEVKITPRO/wut/share/wut.toolchain.cmake \
		-DCMAKE_BUILD_TYPE=Release && \
		cmake --build $program/build -j\$(nproc)"

ls -l "$here/build/vm_test.rpx" "$here/build/vm_test.wuhb"
