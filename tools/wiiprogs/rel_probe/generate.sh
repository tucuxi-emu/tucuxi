#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build the test REL module and pack it into a REL image.
#
# Runs inside the pinned devkitPro image (tools/rel_probe/build.sh starts it,
# and CI calls it after cd'ing here). It leaves module/module.elf,
# module/module.rel and the generated source/module_rel.c behind.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
export PATH="$DEVKITPRO/devkitPPC/bin:$PATH"

# Freestanding, at address 0, with relocations kept for the packer. Small data
# is off: the REL format's relocation set has no SDA21 type.
powerpc-eabi-gcc -mcpu=750 -meabi -mhard-float -mrvl -DGEKKO \
	-O2 -Wall -ffreestanding -fno-pic -msdata=none -fno-common \
	-fno-zero-initialized-in-bss \
	-c "$here/module/module.c" -o "$here/module/module.o"
powerpc-eabi-ld -T "$here/module/module.ld" -e _prolog --emit-relocs \
	-o "$here/module/module.elf" "$here/module/module.o"

python3 "$here/../../relbuild.py" "$here/module/module.elf" \
	"$here/module/module.rel" --name rel_probe.plf \
	--c-source "$here/source/module_rel.c" --c-symbol module_rel
