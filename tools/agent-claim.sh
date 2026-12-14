#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Local claim board so concurrent agents do not edit the same area.
#
#   tools/agent-claim.sh list                         show current claims
#   tools/agent-claim.sh claim <area> <agent> [note]  claim an area (fails if taken)
#   tools/agent-claim.sh release <area> <agent>       release your claim
#   tools/agent-claim.sh areas                        list the suggested areas
#
# Claims live in the repository's shared git directory (.git/agent-claims),
# so every worktree on this machine sees the same board and nothing is
# committed. A claim is advisory: it tells other agents to coordinate, it
# does not lock files. Release it when the branch is merged or abandoned.
set -euo pipefail

common="$(git -C "$(dirname "${BASH_SOURCE[0]}")" rev-parse --path-format=absolute --git-common-dir)"
board="$common/agent-claims"
mkdir -p "$board"

usage() {
	sed -n '2,12p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
	exit 2
}

valid_name() {
	[[ "$1" =~ ^[a-z0-9][a-z0-9._-]*$ ]]
}

case "${1:-}" in
list)
	shopt -s nullglob
	claims=("$board"/*.claim)
	if [ ${#claims[@]} -eq 0 ]; then
		echo "no claims"
		exit 0
	fi
	for claim in "${claims[@]}"; do
		printf '%-14s %s\n' "$(basename "$claim" .claim)" "$(cat "$claim")"
	done
	;;
areas)
	cat <<'EOF'
cpu-int       integer interpreter, branches, SPRs (cpu/src/cpu.c)
cpu-fpu       scalar floating point (opcodes 59/63)
cpu-ps        paired single: opcode 4 ALU and psq_* (cpu/src/cpu.c)
cpu-system    supervisor, exceptions, IRQ, memory, loaders
ios           vIOS / cpu/src/ios.c services
wpad          input model and backends
gx-decoder    gxToGx2/ library
gx2-replay    tools/wiiuprogs/gx2_replay and other Wii U targets
vm-lib        lib/ shared Wii U host library (tucuxi_vm)
fixtures      tools/wiiprogs, cpu/tests/guest
run-guest     cpu/tools/run_guest.c
build-ci      CMake, scripts, .forgejo
status-docs   docs/todos.md, docs/progress.json, docs/phase*.md rewrites
EOF
	;;
claim)
	[ $# -ge 3 ] || usage
	area="$2"
	agent="$3"
	note="${4:-}"
	valid_name "$area" && valid_name "$agent" ||
		{ echo "area and agent must be lowercase [a-z0-9._-]" >&2; exit 2; }
	branch="$(git rev-parse --abbrev-ref HEAD 2>/dev/null || echo '?')"
	entry="$agent  branch=$branch  since=$(date -u +%Y-%m-%dT%H:%MZ)  $note"
	# noclobber makes the create atomic: two agents cannot both win.
	if (set -o noclobber; printf '%s\n' "$entry" >"$board/$area.claim") 2>/dev/null; then
		echo "claimed $area: $entry"
	else
		echo "area $area is already claimed: $(cat "$board/$area.claim")" >&2
		exit 1
	fi
	;;
release)
	[ $# -eq 3 ] || usage
	file="$board/$2.claim"
	[ -f "$file" ] || { echo "area $2 is not claimed" >&2; exit 1; }
	owner="$(cut -d' ' -f1 "$file")"
	if [ "$owner" != "$3" ]; then
		echo "area $2 is claimed by $owner, not $3; ask the user before releasing it" >&2
		exit 1
	fi
	rm -f "$file"
	echo "released $2"
	;;
*)
	usage
	;;
esac
