#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build every Wii and Wii U artifact inside the pinned build image
# (tools/container).
#
# This is the devkitpro CI job as a script so it can also be run by hand:
#   . tools/container/env.sh
#   "$ENGINE" run --rm -v "$PWD":/work -w /work "$IMAGE" tools/ci-devkitpro.sh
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
(
	cd tools/wiiprogs/gx_raw_triangle
	make clean
	make
)

# Wii U: wut + CMake, same pinned image.
for program in gx2_triangle gx2_replay cpu_probe priv_probe codegen_probe recomp_probe fp_probe vwii_probe vm_test launcher; do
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

# Unmodified-libogc regression: build the fixture with devkitPPC, then run it
# through a native host build. It must reach main, finish ES_GetTitleID and
# execute the fixture's successful sc exit.
(
	cd cpu/tests/guest/libogc_probe
	make clean
	make
)
(
	cd cpu/tests/guest/wpad_input
	make clean
	make
)
(
	cd cpu/tests/guest/bte_init
	make clean
	make
)
(
	cd cpu/tests/guest/isfs_probe
	make clean
	make
)
(
	cd cpu/tests/guest/sd_probe
	make clean
	make
)
# REL loader: build the freestanding test module, pack it into a REL, then
# build the probe that links it guest-side.
(
	cd tools/wiiprogs/rel_probe
	bash generate.sh
	make clean
	make
)
(
	cd tools/wiiprogs/gx_libogc_textured
	make clean
	make
)
(
	cd tools/wiiprogs/file_manager
	make clean
	make
)
cmake -S cpu -B cpu/build-ci -DCMAKE_BUILD_TYPE=Debug >/dev/null
cmake --build cpu/build-ci -j"$(nproc)"
ctest --test-dir cpu/build-ci --output-on-failure
probe_output="$(cpu/build-ci/run_guest \
	cpu/tests/guest/libogc_probe/libogc_probe.dol 5000000 0x80001000)"
printf '%s\n' "$probe_output"
grep -F 'mem[0x80001004] = 0x00000000' <<<"$probe_output" >/dev/null
grep -F 'mem[0x80001008] = 0x00000001' <<<"$probe_output" >/dev/null
grep -F 'mem[0x8000100C] = 0x00000002' <<<"$probe_output" >/dev/null

# The WPAD vIOS probe exercises the host input model through the IPC mailbox.
wpad_output="$(WII_WPAD_BUTTONS=0808 WII_WPAD_ACCEL=11,-22,33 \
	cpu/build-ci/run_guest cpu/tests/guest/wpad_input/wpad_input.dol \
	5000000 0x80001000)"
printf '%s\n' "$wpad_output"
grep -F 'mem[0x80001004] = 0x00000000' <<<"$wpad_output" >/dev/null
grep -F 'mem[0x80001008] = 0x00000808' <<<"$wpad_output" >/dev/null
grep -F 'mem[0x8000100C] = 0x00000808' <<<"$wpad_output" >/dev/null

# libbte brings up the emulated Bluetooth controller: core init, the vendor
# patch upload and scan setup must return 0. The stored link key read returns
# the number of keys read: 1, the virtual remote's, which run_guest pairs.
bte_output="$(cpu/build-ci/run_guest cpu/tests/guest/bte_init/bte_init.dol \
	60000000 0x80001000)"
printf '%s\n' "$bte_output"
grep -F 'mem[0x80001000] = 0x00000000' <<<"$bte_output" >/dev/null
grep -F 'mem[0x80001004] = 0x00000000' <<<"$bte_output" >/dev/null
grep -F 'mem[0x80001008] = 0x00000000' <<<"$bte_output" >/dev/null
grep -F 'mem[0x8000100C] = 0x00000001' <<<"$bte_output" >/dev/null

# ISFS through /dev/fs on a temporary host NAND: every step must pass ([0] and
# [1] zero), and CONF must read the generated SYSCONF (English, speaker 0x58).
isfs_output="$(cpu/build-ci/run_guest cpu/tests/guest/isfs_probe/isfs_probe.dol \
	5000000 0x80001000)"
printf '%s\n' "$isfs_output"
grep -F 'mem[0x80001000] = 0x00000000' <<<"$isfs_output" >/dev/null
grep -F 'mem[0x80001004] = 0x00000000' <<<"$isfs_output" >/dev/null
grep -F 'mem[0x80001008] = 0x00000001' <<<"$isfs_output" >/dev/null
grep -F 'mem[0x8000100C] = 0x00000058' <<<"$isfs_output" >/dev/null

# SD card through libogc's SD driver and libfat on a folder-backed card
# (ADR 0012): every step must pass, and after the run the folder must hold
# the guest's changes.
sd_root="$(mktemp -d)"
printf 'hello from the host' >"$sd_root/in.txt"
printf 'abc' >"$sd_root/edit.txt"
printf 'old' >"$sd_root/old.txt"
printf 'gone' >"$sd_root/gone.txt"
sd_output="$(WII_SD_ROOT="$sd_root" cpu/build-ci/run_guest \
	cpu/tests/guest/sd_probe/sd_probe.dol 20000000 0x80001000)"
printf '%s\n' "$sd_output"
grep -F 'mem[0x80001000] = 0x00000000' <<<"$sd_output" >/dev/null
grep -F 'mem[0x80001008] = 0x00000013' <<<"$sd_output" >/dev/null
grep -F 'sd: synced written=3 dirs=2 removed=2 failures=0' <<<"$sd_output" >/dev/null
test "$(cat "$sd_root/edit.txt")" = abcdef
test -f "$sd_root/Renamed File.txt"
test ! -e "$sd_root/old.txt"
test ! -e "$sd_root/gone.txt"
test "$(wc -c <"$sd_root/apps/sdprobe/data.bin")" -eq 40000
rm -rf "$sd_root"

# The file manager, with a Wii Remote's buttons, each pressed for a moment.
files_root="$(mktemp -d)"
run_file_manager() {
	local press="" at=9000000 button
	for button in "$@"; do
		press="$press,$button@$at,0@$((at + 50000))"
		at=$((at + 2500000))
	done
	files_output="$(WII_SD_ROOT="$files_root" WII_IDLE_SKIP=1 WII_WPAD_PRESS="${press#,}" \
		cpu/build-ci/run_guest tools/wiiprogs/file_manager/file_manager.dol 40000000)"
	printf '%s\n' "$files_output"
	grep -F 'halt: sc ' <<<"$files_output" >/dev/null
	grep -F 'unsupported instructions=0' <<<"$files_output" >/dev/null
}
mkdir -p "$files_root/a/inner" "$files_root/b"
head -c 100000 /dev/urandom >"$files_root/a/inner/data.bin"
# + and A copy the folder "a", Down and A open "b", + and A paste, HOME leaves.
run_file_manager 0010 0800 0004 0800 0010 0800 8000
grep -F 'sd: synced written=1 dirs=2 removed=0 failures=0' <<<"$files_output" >/dev/null
cmp "$files_root/a/inner/data.bin" "$files_root/b/a/inner/data.bin"
# +, Up twice and A choose Delete for "a", Up and A confirm it, HOME leaves.
run_file_manager 0010 0008 0008 0800 0008 0800 8000
test ! -e "$files_root/a"
test -f "$files_root/b/a/inner/data.bin"
rm -rf "$files_root"

# REL module: the guest-side linker loads the packed module and _prolog()
# returns the value that proves both data relocations took effect.
rel_output="$(cpu/build-ci/run_guest tools/wiiprogs/rel_probe/rel_probe.dol \
	5000000 0x80001000)"
printf '%s\n' "$rel_output"
grep -F 'mem[0x80001000] = 0x00000000' <<<"$rel_output" >/dev/null
grep -F 'mem[0x80001004] = 0x600D1003' <<<"$rel_output" >/dev/null
grep -F 'mem[0x80001008] = 0x00000004' <<<"$rel_output" >/dev/null
grep -F 'mem[0x8000100C] = 0x00000009' <<<"$rel_output" >/dev/null

# Textured GX through libogc: the frame's draws carry generated texture
# coordinates and their state (issue #1), and both textures decode, the CI8
# one through the palette its TLUT load copied into TMEM (issue #6). Texture
# addresses are checked against the fixture's own symbols, as physical
# addresses.
textured_dir=tools/wiiprogs/gx_libogc_textured
textured_output="$(cpu/build-ci/run_guest "$textured_dir/gx_libogc_textured.dol" 20000000)"
printf '%s\n' "$textured_output"
NM="${NM:-$DEVKITPRO/devkitPPC/bin/powerpc-eabi-nm}"
physical() {
	local address
	address="$("$NM" "$textured_dir/gx_libogc_textured.elf" | awk -v s="$1" '$3 == s { print $1 }')"
	printf '0x%08X' $((0x$address & 0x3FFFFFFF))
}
rgb5a3="$(physical s_rgb5a3)"
c8="$(physical s_c8)"
for line in \
	'halt: sc' \
	'gx frame completed=1 last draws=2 vertices=6 dropped=0 flags=0x0' \
	'gx frame v0 clip=(0.000,0.500,-1.000,1.000) rgba=255,0,0,255 tex0=(0.500,0.000,1.000)' \
	'gx frame v1 clip=(-0.500,-0.500,-1.000,1.000) rgba=0,255,0,255 tex0=(0.000,1.000,1.000)' \
	'gx frame v2 clip=(0.500,-0.500,-1.000,1.000) rgba=0,0,255,255 tex0=(1.000,1.000,1.000)' \
	'gx draw 0 primitive=2 first=0 count=3 state=0' \
	'gx draw 1 primitive=2 first=3 count=3 state=1' \
	'gx state 0 stages=1 texgens=1 texcoords=1 channels=1 texmaps=0x01 cull=0 blend=1 src=4 dst=5 ztest=1 zfunc=3 zupdate=1' \
	'gx state 0 stage 0 texture=1 texmap=0 texcoord=0 channel=0 color=15,8,10,15 alpha=7,4,5,7' \
	"gx state 0 map 0 address=$rgb5a3 size=8x8 format=5 wrap=0,0 tlut=0x0/0" \
	'gx state 1 stages=1 texgens=1 texcoords=1 channels=1 texmaps=0x02 cull=0 blend=1 src=4 dst=5 ztest=1 zfunc=3 zupdate=1' \
	'gx state 1 stage 0 texture=1 texmap=1 texcoord=0 channel=0 color=15,8,10,15 alpha=7,4,5,7' \
	"gx state 1 map 1 address=$c8 size=8x4 format=9 wrap=1,1 tlut=0x40000/2" \
	'gx state 0 map 0 texels=FFFFFFFF,FFFFFFFF,FFFFFFFF,FFFFFFFF,FF0000FF,FF0000FF,FF0000FF,FF0000FF' \
	'gx state 1 map 1 texels=000000FF,001000FF,002100FF,003100FF,004200FF,005200FF,006300FF,007300FF' \
	'gx tlut loads=1 copied=1 failed=0'; do
	grep -F -- "$line" <<<"$textured_output" >/dev/null ||
		{ echo "gx_libogc_textured: missing: $line" >&2; exit 1; }
done

# Fail loudly if a build silently produced nothing.
test -s tools/wiiprogs/wiimote/wiimote.dol
test -s tools/wiiprogs/gx_raw_triangle/gx_raw_triangle.dol
test -s tools/wiiuprogs/gx2_triangle/build-ci/gx2_triangle.wuhb
test -s tools/wiiuprogs/gx2_replay/build-ci/gx2_replay.wuhb
test -s tools/wiiuprogs/cpu_probe/build-ci/cpu_probe.wuhb
test -s tools/wiiuprogs/priv_probe/build-ci/priv_probe.wuhb
test -s tools/wiiuprogs/codegen_probe/build-ci/codegen_probe.wuhb
test -s tools/wiiuprogs/recomp_probe/build-ci/recomp_probe.wuhb
test -s tools/wiiuprogs/fp_probe/build-ci/fp_probe.wuhb
test -s tools/wiiuprogs/vwii_probe/build-ci/vwii_probe.wuhb
test -s tools/wiiuprogs/vm_test/build-ci/vm_test.wuhb
test -s tools/wiiuprogs/launcher/build-ci/launcher.wuhb
test -s cpu/tests/guest/start.dol
test -s cpu/tests/guest/ipc.dol
test -s cpu/tests/guest/irq.dol
test -s cpu/tests/guest/libogc_probe/libogc_probe.dol
test -s cpu/tests/guest/wpad_input/wpad_input.dol
test -s cpu/tests/guest/bte_init/bte_init.dol
test -s cpu/tests/guest/isfs_probe/isfs_probe.dol
test -s tools/wiiprogs/rel_probe/rel_probe.dol

echo "devkitPro artifacts built"
