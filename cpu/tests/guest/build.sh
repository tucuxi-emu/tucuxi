#!/usr/bin/env bash
# Build the Phase 1 guest smoke test with the pinned devkitPro container.
set -euo pipefail

IMAGE="${DEVKITPPC_IMAGE:-docker.io/devkitpro/devkitppc@sha256:04bab308c032848c1ca5a09c02b4aaa4d505efd7996aab05b9a4eb15231b2868}"
ENGINE="${CONTAINER_ENGINE:-container}"

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

"$ENGINE" run --rm \
	--volume "$here:/work" \
	--workdir /work \
	"$IMAGE" \
	bash -lc '
		set -e
		export PATH="$DEVKITPRO/devkitPPC/bin:$PATH"
		powerpc-eabi-as -o start.o start.S
		powerpc-eabi-ld -T link.ld -e _start -o start.elf start.o
		elf2dol start.elf start.dol
	'

ls -l "$here/start.elf" "$here/start.dol"
