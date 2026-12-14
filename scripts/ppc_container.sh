#!/usr/bin/env sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Open an interactive devkitPPC shell with the repository mounted at /workdir.
# Handy for poking at the toolchain; normal builds should use the per-program
# build.sh, which uses the same image (tools/container/env.sh).
set -eu

repo="$(cd "$(dirname "$0")/.." && pwd)"
# The pinned build image (IMAGE) and a container engine (ENGINE).
. "$repo/tools/container/env.sh"
src="${1:-$repo}"

exec "$ENGINE" run --rm -it \
	--volume "$src:/workdir" \
	--workdir /workdir \
	"$IMAGE" \
	bash
