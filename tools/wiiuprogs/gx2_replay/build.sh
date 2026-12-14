#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build the fixed-shader GX2 replay inside the pinned devkitPro container.
set -euo pipefail

# The pinned build image (IMAGE) and a container engine (ENGINE).
. "$(git -C "$(dirname "${BASH_SOURCE[0]}")" rev-parse --show-toplevel)/tools/container/env.sh"

src="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
name="$(basename "$src")"
root="$(cd "$src/../../.." && pwd)"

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
	--volume "$root:/work" \
	--workdir "/work/tools/wiiuprogs/$name" \
	"$IMAGE" \
	bash -lc 'cmake -S . -B build \
		-DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/wut/share/wut.toolchain.cmake" \
		-DCMAKE_BUILD_TYPE=Release && \
		cmake --build build -j"$(nproc)"'

printf '\n==> %s\n' "$src/build/$name.rpx"
printf '==> %s\n' "$src/build/$name.wuhb"
