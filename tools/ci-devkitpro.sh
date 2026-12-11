#!/usr/bin/env bash
# Build every Wii and Wii U artifact inside the pinned devkitPro image.
#
# This is the devkitpro CI job as a script so it can also be run by hand:
#   container run --rm -v "$PWD":/work -w /work \
#     docker.io/devkitpro/devkitppc@sha256:... tools/ci-devkitpro.sh
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$root"

# Wii: the Makefile derives its output name from the directory, so run it from
# the project directory and clean first in case a previous mount path left
# dependency files behind.
(
	cd tools/wiiprogs/wiimote
	make clean
	make
)

# Wii U: wut + CMake, same pinned image.
for program in gx2_triangle cpu_probe priv_probe vm_test; do
	(
		cd "tools/wiiuprogs/${program}"
		cmake -S . -B build-ci \
			-DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/wut/share/wut.toolchain.cmake" \
			-DCMAKE_BUILD_TYPE=Release
		cmake --build build-ci -j"$(nproc)"
	)
done

# Phase 1 guest fixture: raw devkitPPC, no wut.
(
	cd cpu/tests/guest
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
)

# Fail loudly if a build silently produced nothing.
test -s tools/wiiprogs/wiimote/wiimote.dol
test -s tools/wiiuprogs/gx2_triangle/build-ci/gx2_triangle.wuhb
test -s tools/wiiuprogs/cpu_probe/build-ci/cpu_probe.wuhb
test -s tools/wiiuprogs/priv_probe/build-ci/priv_probe.wuhb
test -s tools/wiiuprogs/vm_test/build-ci/vm_test.wuhb
test -s cpu/tests/guest/start.dol
test -s cpu/tests/guest/ipc.dol
test -s cpu/tests/guest/irq.dol

echo "devkitPro artifacts built"
