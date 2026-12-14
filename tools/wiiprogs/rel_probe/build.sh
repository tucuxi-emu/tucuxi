#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build the REL loader fixture inside the pinned devkitPro container.
set -euo pipefail

# The pinned build image (IMAGE) and a container engine (ENGINE).
. "$(git -C "$(dirname "${BASH_SOURCE[0]}")" rev-parse --show-toplevel)/tools/container/env.sh"

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(git -C "$here" rev-parse --show-toplevel)"
relative="${here#"$root"/}"

# Mount the repository, not just this project: generate.sh calls the REL
# packer in tools/, and the Makefile still names its output after the project
# directory (make -C keeps CURDIR there).
"$ENGINE" run --rm \
	--volume "$root":/work/repo \
	--workdir /work/repo/"$relative" \
	"$IMAGE" \
	bash generate.sh

"$ENGINE" run --rm \
	--volume "$root":/work/repo \
	--workdir /work/repo/"$relative" \
	"$IMAGE" \
	make

ls -l "$here/rel_probe.dol" "$here/rel_probe.elf" "$here/module/module.rel"
