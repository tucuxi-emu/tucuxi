#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build the Phase 1 guest smoke test with the pinned devkitPro container.
set -euo pipefail

IMAGE="${DEVKITPPC_IMAGE:-docker.io/devkitpro/devkitppc@sha256:04bab308c032848c1ca5a09c02b4aaa4d505efd7996aab05b9a4eb15231b2868}"
# Prefer Apple's container CLI, then podman, then docker; CONTAINER_ENGINE overrides.
ENGINE="${CONTAINER_ENGINE:-}"
if [ -z "$ENGINE" ]; then
	for candidate in container podman docker; do
		if command -v "$candidate" >/dev/null 2>&1; then
			ENGINE="$candidate"
			break
		fi
	done
fi
: "${ENGINE:?no container engine found; install podman or docker, or set CONTAINER_ENGINE}"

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
