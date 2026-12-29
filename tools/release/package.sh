#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Build the Tucuxi release package (docs/releases/README.md): an SD card
# tree, to be extracted onto the root of the Wii U's SD card, packed as
# tucuxi-<version>.tar.gz, .zip and .7z, with SHA256SUMS.
#
#   tools/release/package.sh [version]        # default: dev-<commit>
#
# The Wii U apps and the sample programs are built in the pinned devkitPro
# image (tools/container/env.sh); LibreShop is the official release,
# downloaded and checked against the hashes below. Packing runs on the
# host and needs tar, zip and 7z (7zz or 7za also work).
#
#   TUCUXI_RELEASE_OUT=<dir>   output folder (default: <repo>/build-release)
#   TUCUXI_RECOMPILER=0        build vm_test without the recompiler
#                              (releases use it, as 0.2.x did)
set -euo pipefail

repo="$(git -C "$(dirname "${BASH_SOURCE[0]}")" rev-parse --show-toplevel)"
. "$repo/tools/container/env.sh"

version="${1:-dev-$(git -C "$repo" rev-parse --short HEAD)}"
case "$version" in
*[!A-Za-z0-9._-]* | "" ) echo "package.sh: bad version '$version'" >&2; exit 1 ;;
esac
out="${TUCUXI_RELEASE_OUT:-$repo/build-release}"
recompiler="${TUCUXI_RECOMPILER:-1}"

# LibreShop (GPL-3.0, https://github.com/OpenShopChannel/libreshop-client).
# 0.2 is the version that runs in Tucuxi: 0.3 stops at "Network
# configuration failed". The binary is the official release; its source is
# shipped beside it, as the GPL asks.
libreshop_version="0.2"
libreshop_zip_url="https://github.com/OpenShopChannel/libreshop-client/releases/download/0.2/libreshop.zip"
libreshop_zip_sha256="1cb5bef26f057151948b7aea4bff6e78d7fb059943b09125289d038155af4199"
libreshop_src_url="https://github.com/OpenShopChannel/libreshop-client/archive/refs/tags/0.2.tar.gz"
libreshop_src_sha256="b5df95fb0c8119df5101fafbbb3621e3fdae62fe686e989f12588f4c5ff85f54"

need() {
	command -v "$1" >/dev/null 2>&1 || { echo "package.sh: $1 is required" >&2; exit 1; }
}
need tar
need zip
need unzip
need curl
need python3
sevenzip=""
for candidate in 7z 7zz 7za; do
	if command -v "$candidate" >/dev/null 2>&1; then
		sevenzip="$candidate"
		break
	fi
done
[ -n "$sevenzip" ] || { echo "package.sh: 7z (or 7zz, 7za) is required" >&2; exit 1; }

sha256() {
	if command -v sha256sum >/dev/null 2>&1; then
		sha256sum "$@"
	else
		shasum -a 256 "$@"
	fi
}

# Download once into the cache and check the hash every time.
fetch() {
	local url="$1" sha="$2" file="$3"
	if [ ! -s "$file" ]; then
		curl -fsSL --retry 3 -o "$file.part" "$url"
		mv "$file.part" "$file"
	fi
	local got
	got="$(sha256 "$file" | cut -d' ' -f1)"
	if [ "$got" != "$sha" ]; then
		echo "package.sh: $file: sha256 $got, expected $sha" >&2
		exit 1
	fi
}

mkdir -p "$out/downloads"

echo "== building the Wii U apps and sample programs"
extra=""
if [ "$recompiler" = "1" ]; then
	extra="-DTUCUXI_RECOMPILER=ON"
fi
"$ENGINE" run --rm \
	--volume "$repo:/work" \
	--workdir /work \
	"$IMAGE" \
	bash -lc "set -e
		for program in vm_test launcher; do
			dir=tools/wiiuprogs/\$program
			extra='-DTUCUXI_VERSION=$version'
			[ \$program = vm_test ] && extra=\"\$extra $extra\"
			cmake -S \$dir -B \$dir/build-release \
				-DCMAKE_TOOLCHAIN_FILE=\$DEVKITPRO/wut/share/wut.toolchain.cmake \
				-DCMAKE_BUILD_TYPE=Release \$extra
			cmake --build \$dir/build-release -j\$(nproc)
		done
		for program in console_demo wpad_test file_manager; do
			# build.sh leaves dependency files with other paths.
			make -C tools/wiiprogs/\$program clean
			make -C tools/wiiprogs/\$program
		done"

echo "== fetching LibreShop $libreshop_version"
fetch "$libreshop_zip_url" "$libreshop_zip_sha256" "$out/downloads/libreshop-$libreshop_version.zip"
fetch "$libreshop_src_url" "$libreshop_src_sha256" \
	"$out/downloads/libreshop-client-$libreshop_version-source.tar.gz"

echo "== assembling the SD card tree"
name="tucuxi-$version"
stage="$out/$name"
rm -rf "$stage"
mkdir -p "$stage/wiiu/apps" "$stage/wiiu/vm/sd/apps" "$stage/wiiu/vm/docs/sources"

cp "$repo/tools/wiiuprogs/launcher/build-release/launcher.wuhb" "$stage/wiiu/apps/"
cp "$repo/tools/wiiuprogs/vm_test/build-release/vm_test.wuhb" "$stage/wiiu/apps/"
cp "$repo/tools/wiiprogs/console_demo/console_demo.dol" "$stage/wiiu/vm/"
cp "$repo/tools/wiiprogs/wpad_test/wpad_test.dol" "$stage/wiiu/vm/"

files="$repo/tools/wiiprogs/file_manager"
mkdir -p "$stage/wiiu/vm/sd/apps/file_manager"
cp "$files/file_manager.dol" "$stage/wiiu/vm/sd/apps/file_manager/boot.dol"
cp "$files/meta.xml" "$stage/wiiu/vm/sd/apps/file_manager/"

unzip -q "$out/downloads/libreshop-$libreshop_version.zip" -d "$stage/wiiu/vm/sd/apps"
[ -s "$stage/wiiu/vm/sd/apps/libreshop/boot.dol" ] ||
	{ echo "package.sh: libreshop.zip has no libreshop/boot.dol" >&2; exit 1; }

docs="$stage/wiiu/vm/docs"
cp "$repo/docs/install.md" "$docs/README.md"
cp "$repo/docs/configuration.md" "$docs/configuration.md"
cp "$repo/LICENSE" "$docs/LICENSE"
cp "$repo/THIRD_PARTY.md" "$docs/THIRD_PARTY.md"
cp "$out/downloads/libreshop-client-$libreshop_version-source.tar.gz" "$docs/sources/"
tar -xzf "$out/downloads/libreshop-client-$libreshop_version-source.tar.gz" -O \
	"libreshop-client-$libreshop_version/LICENSE" > "$docs/LICENSE-LibreShop.txt"
commit="$(git -C "$repo" rev-parse HEAD)"
if [ -n "$(git -C "$repo" status --porcelain --untracked-files=no)" ]; then
	commit="$commit (with uncommitted changes)"
fi
cat > "$docs/VERSION.txt" <<EOF
Tucuxi $version
Built from commit $commit
vm_test recompiler: $([ "$recompiler" = "1" ] && echo on || echo off)
LibreShop $libreshop_version (official release, sha256 $libreshop_zip_sha256)
Tucuxi source: https://github.com/tucuxi-emu/tucuxi/tree/$(git -C "$repo" rev-parse HEAD)
EOF

echo "== packing"
cd "$out"
rm -f "$name.tar.gz" "$name.zip" "$name.7z" "$name.SHA256SUMS"
# The archives hold the card's contents (wiiu/...), not a top folder, so
# they extract straight onto the card. Fixed order and owner keep the
# tar listing stable from one build to the next.
(cd "$stage" && find wiiu -print | LC_ALL=C sort > "$out/$name.files")
# No user or group names from the build machine: GNU tar and bsdtar
# (macOS) spell this differently.
if tar --version 2>/dev/null | grep -q GNU; then
	owner="--owner=0 --group=0 --numeric-owner"
else
	owner="--uid 0 --gid 0 --uname root --gname root"
fi
# macOS: no ._ files with extended attributes.
export COPYFILE_DISABLE=1
# shellcheck disable=SC2086
tar -C "$stage" --no-recursion $owner -czf "$name.tar.gz" -T "$out/$name.files"
# -X: no extra attributes (owner ids, macOS metadata).
(cd "$stage" && zip -q -X "$out/$name.zip" -@ < "$out/$name.files")
(cd "$stage" && "$sevenzip" a -bd -mx=9 "$out/$name.7z" wiiu >/dev/null)
# The three must hold the same files, and nothing else.
expected="$(cd "$stage" && find wiiu -type f | LC_ALL=C sort)"
for listing in \
	"$(python3 -c 'import sys, tarfile
print("\n".join(sorted(m.name for m in tarfile.open(sys.argv[1]) if m.isfile())))' "$name.tar.gz")" \
	"$(unzip -Z1 "$name.zip" | grep -v '/$' | LC_ALL=C sort)" \
	"$("$sevenzip" l -ba -slt "$name.7z" | awk '/^Path = /{p = substr($0, 8)} /^Attributes = /{if ($3 !~ /^D/) print p}' | LC_ALL=C sort)"; do
	if [ "$listing" != "$expected" ]; then
		echo "package.sh: an archive does not hold the staged files:" >&2
		diff <(echo "$expected") <(echo "$listing") >&2 || true
		exit 1
	fi
done
rm -f "$out/$name.files"
sha256 "$name.tar.gz" "$name.zip" "$name.7z" > "$name.SHA256SUMS"

echo "== done"
ls -l "$out/$name.tar.gz" "$out/$name.zip" "$out/$name.7z"
cat "$out/$name.SHA256SUMS"
