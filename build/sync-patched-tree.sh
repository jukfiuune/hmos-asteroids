#!/bin/bash
# sync-patched-tree.sh TREE PATCH: makes the git tree TREE hold its HEAD plus the repo's current PATCH (uncommitted, as
# fetch-sources.sh leaves it). fetch-sources.sh applies a patch only when it fetches the tree, so without this a patch
# changed later never reached an existing tree: the build succeeded and shipped the old driver.
# Only files whose content changes are written, so ninja rebuilds just those. A tree that is neither unpatched nor at a
# committed version of PATCH has somebody's edits in it: that stops the build, nothing is overwritten.
set -eo pipefail
T=$1 P=$(realpath "$2")
tmp=$(mktemp -d); trap 'rm -rf $tmp' EXIT
G() { GIT_INDEX_FILE=$tmp/index git -C "$T" "$@"; }
with_patch() { G read-tree HEAD && G apply --cached "$1" 2>/dev/null && G write-tree; }   # the tree HEAD + $1 gives

want=$(with_patch "$P") || { echo "$P doesn't apply to $T's HEAD" >&2; exit 1; }
cp "$(git -C "$T" rev-parse --absolute-git-dir)/index" $tmp/index
G add -A; now=$(G write-tree)
[ $now = $want ] && exit 0

known=
[ $now = "$(git -C "$T" rev-parse 'HEAD^{tree}')" ] && known="no patch"
if [ -z "$known" ]; then
    D=$(dirname "$P") F=$(basename "$P")
    for c in $(git -C "$D" log --format=%h -- "$F"); do
        git -C "$D" show "$c:./$F" > $tmp/old.patch 2>/dev/null || continue
        old=$(with_patch $tmp/old.patch) || continue
        [ $old = $now ] && { known="$F of $c"; break; }
    done
fi
if [ -z "$known" ]; then
    echo "$T: not at any committed version of $(basename "$P"), so it has local edits; not touching it." >&2
    echo "Differences from the current patch:" >&2
    G diff-tree -r --stat $now $want >&2
    exit 1
fi
echo "$T: had $known, now the current $(basename "$P"):" >&2
G diff-tree -r --no-renames --name-status $now $want >&2
G diff-tree -r --no-renames --name-only --diff-filter=D -z $now $want | (cd "$T" && xargs -0r rm -f --)
G read-tree $want
G diff-tree -r --no-renames --name-only --diff-filter=d -z $now $want | G checkout-index -f -z --stdin
