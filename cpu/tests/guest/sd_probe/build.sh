#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build the SD card fixture inside the pinned devkitPro container.
set -euo pipefail

# The pinned build image (IMAGE) and a container engine (ENGINE).
. "$(git -C "$(dirname "${BASH_SOURCE[0]}")" rev-parse --show-toplevel)/tools/container/env.sh"

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

"$ENGINE" run --rm \
	--volume "$here":/work/sd_probe \
	--workdir /work/sd_probe \
	"$IMAGE" \
	make

ls -l "$here/sd_probe.dol" "$here/sd_probe.elf"
