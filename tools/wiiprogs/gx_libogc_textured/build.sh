#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build the libogc textured GX fixture inside the pinned devkitPro container.
set -euo pipefail

# The pinned build image (IMAGE) and a container engine (ENGINE).
. "$(git -C "$(dirname "${BASH_SOURCE[0]}")" rev-parse --show-toplevel)/tools/container/env.sh"

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
name="$(basename "$here")"

"$ENGINE" run --rm \
	--volume "$here":/work/"$name" \
	--workdir /work/"$name" \
	"$IMAGE" \
	make

ls -l "$here/$name.dol" "$here/$name.elf"
