#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build a nightly: Tucuxi Dev as it would be published, laid out like the SD
# card, in build-nightly/<name>/. .github/workflows/nightly.yml runs it.
#
#   tools/nightly.sh name     # only print the name
#   tools/nightly.sh          # build
#
# The name, tucuxi-nightly-<date>-<hash>, is that of the commit: its day (UTC)
# and the first 8 digits of its hash. The menu shows "nightly-<hash>".
set -euo pipefail

repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
commit="$(git -C "$repo" rev-parse HEAD)"
hash="${commit:0:8}"
day="$(TZ=UTC git -C "$repo" show -s --date=format-local:%Y%m%d --format=%cd HEAD)"
name="tucuxi-nightly-$day-$hash"

case "${1:-}" in
name) echo "$name"; exit 0 ;;
"") ;;
*) echo "usage: nightly.sh [name]" >&2; exit 2 ;;
esac

# The name promises exactly that commit.
if [ -n "$(git -C "$repo" status --porcelain --untracked-files=no)" ]; then
	echo "nightly.sh: there are uncommitted changes; use tools/dev-build.sh" >&2
	exit 1
fi

TUCUXI_VERSION="nightly-$hash" TUCUXI_RECOMPILER=1 "$repo/tools/dev-build.sh"

stage="$repo/build-nightly/$name"
rm -rf "$stage"
docs="$stage/wiiu/vm/docs/nightly"
mkdir -p "$stage/wiiu/apps" "$docs"
for bundle in launcher_dev vm_test_dev; do
	cp "$repo/build-dev/wiiu/apps/$bundle.wuhb" "$stage/wiiu/apps/"
done
cp "$repo/LICENSE" "$repo/THIRD_PARTY.md" "$docs/"
cat > "$docs/VERSION.txt" <<EOF
Tucuxi nightly-$hash
Built from commit $commit
Tucuxi source: https://github.com/tucuxi-emu/tucuxi/tree/$commit
EOF
echo "$stage"
