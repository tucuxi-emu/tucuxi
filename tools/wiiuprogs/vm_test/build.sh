#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build the Phase 2 VM host inside the pinned devkitPro container.
#
# This program compiles the shared cpu/ sources, so the repository root is
# mounted and CMake is pointed at the program subdirectory.
set -euo pipefail

# The pinned build image (IMAGE) and a container engine (ENGINE).
. "$(git -C "$(dirname "${BASH_SOURCE[0]}")" rev-parse --show-toplevel)/tools/container/env.sh"

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repo="$(cd "$here/../../.." && pwd)"
program="tools/wiiuprogs/vm_test"
extra=""
if [ "${TUCUXI_RECOMPILER:-0}" = "1" ]; then
	extra="-DTUCUXI_RECOMPILER=ON"
fi

"$ENGINE" run --rm \
	--volume "$repo:/work" \
	--workdir /work \
	"$IMAGE" \
	bash -lc "cmake -S $program -B $program/build \
		-DCMAKE_TOOLCHAIN_FILE=\$DEVKITPRO/wut/share/wut.toolchain.cmake \
		-DCMAKE_BUILD_TYPE=Release $extra && \
		cmake --build $program/build -j\$(nproc)"

ls -l "$here/build/vm_test.rpx" "$here/build/vm_test.wuhb"
