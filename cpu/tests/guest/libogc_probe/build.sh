#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build the minimal libogc probe inside the pinned devkitPro container.
set -euo pipefail

# The pinned build image (IMAGE) and a container engine (ENGINE).
. "$(git -C "$(dirname "${BASH_SOURCE[0]}")" rev-parse --show-toplevel)/tools/container/env.sh"

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

"$ENGINE" run --rm \
	--volume "$here":/work/libogc_probe \
	--workdir /work/libogc_probe \
	"$IMAGE" \
	make

ls -l "$here/libogc_probe.dol" "$here/libogc_probe.elf"
