#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build the privilege probe inside the pinned devkitPro container.
#
# The same image as the Wii side carries devkitPPC, wut and CMake, so no
# toolchain is installed on the host. Pass `clean` to remove build output.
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

case "${1:-}" in
	clean)
		rm -rf "$src/build"
		echo "cleaned $src/build"
		exit 0
		;;
	"") ;;
	*)
		echo "usage: $0 [clean]" >&2
		exit 2
		;;
esac

"$ENGINE" run --rm \
	--volume "$src:/work/$name" \
	--workdir "/work/$name" \
	"$IMAGE" \
	bash -lc 'cmake -S . -B build \
		-DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/wut/share/wut.toolchain.cmake" \
		-DCMAKE_BUILD_TYPE=Release && \
		cmake --build build -j"$(nproc)"'

printf '\n==> %s\n' "$src/build/$name.rpx"
printf '==> %s\n' "$src/build/$name.wuhb"
if command -v shasum >/dev/null 2>&1; then
	shasum -a 256 "$src/build/$name.rpx" "$src/build/$name.wuhb"
fi
