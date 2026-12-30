#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build the disc drive probe inside the pinned devkitPro container.
#
# The same image as the Wii side carries devkitPPC, wut and CMake, so no
# toolchain is installed on the host. Pass `clean` to remove build output.
set -euo pipefail

# The pinned build image (IMAGE) and a container engine (ENGINE).
. "$(git -C "$(dirname "${BASH_SOURCE[0]}")" rev-parse --show-toplevel)/tools/container/env.sh"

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
