#!/system/bin/sh
# docs-backup.sh save|restore|verify <user tree> <backup dir>: copy of a tree with owners, modes, times and xattrs,
# before a change that may re-own or relabel it (stage 2 sharefs writes, stage 3 hmdfs). Runs as root on the phone.
#   save:    <backup dir>/tree (toybox cp -a --preserve=a: owners, modes, times, xattrs; toybox tar has no --xattrs)
#            + manifest (uid gid mode size sha256 xattrs per path)
#   restore: the tree back from <backup dir>/tree over <user tree> (files made since are left; listed by verify)
#   verify:  the live tree against the manifest: differences printed, exit 1 if any
set -e
op=$1; T=$2; B=$3
manifest() { (cd "$1" && find . -print | sort | while IFS= read -r p; do
    s=$(stat -c '%u %g %a %s' "$p"); h=-; [ -f "$p" ] && h=$(sha256sum "$p" | cut -c1-16)
    echo "$s $h $p $($XA get "$p")"; done); }
XA=${XA:-/data/local/tmp/xa}        # static helper: a path's xattrs as one line (toybox has no getfattr)
DIFF="/asteroids/bin/busybox diff" # HarmonyOS's toybox has no diff
case $op in
save)    mkdir -p "$B/tree"; /system/bin/cp -a --preserve=a "$T"/. "$B/tree/"; manifest "$T" > "$B/manifest"
         echo "saved $(wc -l < "$B/manifest") entries, $(du -sh "$B" | cut -f1)";;
restore) /system/bin/cp -a --preserve=a "$B/tree"/. "$T/"
         # cp leaves xattrs added since the save (hmdfs's user.hmdfs.*): each path's set made exactly the saved one
         (cd "$B/tree" && find . -print | while IFS= read -r p; do $XA sync "$B/tree/$p" "$T/$p" || echo "xattrs: $p"; done)
         echo "restored from $B";;
verify)  manifest "$T" > "$B/manifest.now"; if $DIFF "$B/manifest" "$B/manifest.now"; then echo "tree matches"; else exit 1; fi;;
*) echo "usage: $0 save|restore|verify <tree> <backup dir>"; exit 2;;
esac
