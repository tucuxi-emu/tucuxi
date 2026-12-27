#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build "Tucuxi Dev" and "Tucuxi VM Dev", which are installed beside a release
# (lib/include/vm/build.h), into build-dev/, laid out like the SD card.
#
#   tools/dev-build.sh
#
# TUCUXI_RECOMPILER=0 builds the VM without the recompiler.
set -euo pipefail

repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
. "$repo/tools/container/env.sh"

recompiler=ON
if [ "${TUCUXI_RECOMPILER:-1}" = "0" ]; then
	recompiler=OFF
fi

# Named in every session record; the container cannot ask git in a worktree.
commit="$(git -C "$repo" rev-parse --short HEAD)"
if ! git -C "$repo" diff --quiet HEAD; then
	commit="$commit-changed"
fi

"$ENGINE" run --rm \
	--volume "$repo:/work" \
	--workdir /work \
	"$IMAGE" \
	bash -lc "set -e
		for program in vm_test launcher; do
			dir=tools/wiiuprogs/\$program
			extra=''
			[ \$program = vm_test ] && extra='-DTUCUXI_RECOMPILER=$recompiler -DTUCUXI_COMMIT=$commit'
			cmake -S \$dir -B \$dir/build-dev \
				-DCMAKE_TOOLCHAIN_FILE=\$DEVKITPRO/wut/share/wut.toolchain.cmake \
				-DCMAKE_BUILD_TYPE=Release -DTUCUXI_DEV=ON \$extra
			cmake --build \$dir/build-dev -j\$(nproc)
		done"

apps="$repo/build-dev/wiiu/apps"
mkdir -p "$apps"
for program in vm_test launcher; do
	cp "$repo/tools/wiiuprogs/$program/build-dev/$program.wuhb" "$apps/${program}_dev.wuhb"
done
ls -l "$apps"
