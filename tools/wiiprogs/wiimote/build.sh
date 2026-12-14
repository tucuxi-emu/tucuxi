#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build the wiimote smoke test inside the pinned devkitPro devkitPPC container.
#
# Nothing from devkitPro is installed on the host: the container image *is* the
# toolchain. The image is pinned by digest so repeated builds use identical
# tools. Any arguments are passed straight through to make, e.g. `./build.sh clean`.
set -euo pipefail

# The pinned build image (IMAGE) and a container engine (ENGINE).
. "$(git -C "$(dirname "${BASH_SOURCE[0]}")" rev-parse --show-toplevel)/tools/container/env.sh"

src="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
name="$(basename "$src")"

# The Makefile derives TARGET from $(notdir $(CURDIR)), so mount the project
# under a directory whose name matches the program name (wiimote -> wiimote.dol).
"$ENGINE" run --rm \
	--volume "$src:/work/$name" \
	--workdir "/work/$name" \
	"$IMAGE" \
	make "$@"

if [ -f "$src/$name.dol" ]; then
	printf '\n==> %s\n' "$src/$name.dol"
	if command -v shasum >/dev/null 2>&1; then
		shasum -a 256 "$src/$name.dol"
	fi
fi
