#!/usr/bin/env bash
# Give an agent its own git worktree and branch, with submodules initialized.
#
#   tools/agent-worktree.sh <agent> <topic> [base]   create
#   tools/agent-worktree.sh list                     show worktrees
#   tools/agent-worktree.sh remove <agent> <topic>   delete a merged worktree
#
# The branch is <agent>/<topic> (e.g. hermes/ps-alu) cut from base (default
# main). The worktree lives beside the main checkout in
# ../WiiToWiiU-worktrees/<agent>-<topic>, so the main checkout stays on main
# and every agent has its own files, build directories and branch.
set -euo pipefail

root="$(git -C "$(dirname "${BASH_SOURCE[0]}")" rev-parse --show-toplevel)"
# Always anchor on the main checkout, even when called from inside a worktree.
common="$(git -C "$root" rev-parse --path-format=absolute --git-common-dir)"
main_checkout="$(dirname "$common")"
trees="$(dirname "$main_checkout")/$(basename "$main_checkout")-worktrees"

usage() {
	sed -n '2,11p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
	exit 2
}

valid_name() {
	[[ "$1" =~ ^[a-z0-9][a-z0-9._-]*$ ]]
}

case "${1:-}" in
list)
	git -C "$main_checkout" worktree list
	exit 0
	;;
remove)
	[ $# -eq 3 ] || usage
	path="$trees/$2-$3"
	[ -d "$path" ] || { echo "no worktree at $path" >&2; exit 1; }
	# git refuses to remove a worktree with initialized submodules unless
	# forced, and --force would also discard work; so check cleanliness here.
	if [ -n "$(git -C "$path" status --porcelain --ignore-submodules=none)" ]; then
		echo "worktree $path has uncommitted changes; commit or discard them first" >&2
		git -C "$path" status --short >&2
		exit 1
	fi
	git -C "$main_checkout" worktree remove --force "$path"
	echo "removed $path (branch $2/$3 kept; delete it with git branch -d once merged)"
	exit 0
	;;
"" | -h | --help)
	usage
	;;
esac

[ $# -ge 2 ] && [ $# -le 3 ] || usage
agent="$1"
topic="$2"
base="${3:-main}"
valid_name "$agent" && valid_name "$topic" ||
	{ echo "agent and topic must be lowercase [a-z0-9._-]" >&2; exit 2; }

branch="$agent/$topic"
path="$trees/$agent-$topic"
mkdir -p "$trees"

if git -C "$main_checkout" show-ref --verify --quiet "refs/heads/$branch"; then
	git -C "$main_checkout" worktree add "$path" "$branch"
else
	git -C "$main_checkout" worktree add -b "$branch" "$path" "$base"
fi

# Submodules come from the LAN Forgejo server; reuse the main checkout's
# clones as a local reference so this is fast and works offline when possible.
for sub in gxToGx2 vIOS; do
	ref="$main_checkout/.git/modules/$sub"
	if [ -d "$ref" ]; then
		git -C "$path" submodule update --init --reference "$ref" -- "$sub" ||
			echo "warning: could not initialize $sub" >&2
	else
		git -C "$path" submodule update --init -- "$sub" ||
			echo "warning: could not initialize $sub" >&2
	fi
done

echo
echo "worktree: $path"
echo "branch:   $branch (from $base)"
echo "next:     cd $path && tools/check.sh"
echo "claim:    tools/agent-claim.sh claim <area> $agent \"what you are doing\""
