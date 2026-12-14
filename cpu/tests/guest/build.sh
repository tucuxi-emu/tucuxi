#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build the Phase 1 guest smoke test with the pinned devkitPro container.
set -euo pipefail

# The pinned build image (IMAGE) and a container engine (ENGINE).
. "$(git -C "$(dirname "${BASH_SOURCE[0]}")" rev-parse --show-toplevel)/tools/container/env.sh"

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
		powerpc-eabi-as -o ipc.o ipc.S
		powerpc-eabi-ld -T link.ld -e _start -o ipc.elf ipc.o
		elf2dol ipc.elf ipc.dol
		powerpc-eabi-as -o irq.o irq.S
		powerpc-eabi-ld -T link.ld -e _start -o irq.elf irq.o
		elf2dol irq.elf irq.dol
	'

ls -l "$here/start.elf" "$here/start.dol" "$here/ipc.elf" "$here/ipc.dol" "$here/irq.elf" "$here/irq.dol"
