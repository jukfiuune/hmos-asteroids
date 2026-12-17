#!/bin/bash
# Sends a large file to the phone over a slow or unreliable link (the phone forwarded over USB/IP: ~170 KB/s, and the
# link has dropped mid-session): xz-compressed (the phone's busybox unxz unpacks it), in 16 MiB pieces, each checked
# by m0net's put, so a dropped link costs one piece. A rerun skips the pieces already on the phone with the right hash.
# The file is unpacked on the phone and its SHA-256 checked against the local one before it takes the final name.
#   put-big.sh <local file> <phone path>
# Pieces are kept on the laptop in $PUT_BIG_CACHE (default ~/.cache/hmos-put-big/<sha256>) until the file is in place.
set -e
cd "$(dirname "$0")/.."
F=$1; DST=$2
[ -f "$F" ] && [ -n "$DST" ] || { echo "usage: put-big.sh <local file> <phone path>" >&2; exit 2; }
SUM=$(sha256sum < "$F" | cut -d' ' -f1)
C=${PUT_BIG_CACHE:-$HOME/.cache/hmos-put-big}/$SUM
P=/data/local/tmp/put-big-${SUM:0:16}
if [ "$(./port sh "sha256sum < '$DST' 2>/dev/null" | cut -d' ' -f1)" = "$SUM" ]; then
    echo "$DST already on the phone (sha256 ok)"; exit 0
fi
if [ ! -f "$C/done" ]; then
    rm -rf "$C" && mkdir -p "$C"
    xz -9 --check=crc32 -T10 -c "$F" | split -b 16M -d -a 3 - "$C/p."
    touch "$C/done"
fi
n=$(ls "$C"/p.* | wc -l)
echo "$F: $(du -b --apparent-size "$F" | cut -f1) bytes, $(cat "$C"/p.* | wc -c) compressed, $n pieces"
./port sh "mkdir -p $P"
have=$(./port sh "cd $P && sha256sum p.* 2>/dev/null" 120)
i=0
for f in "$C"/p.*; do
    i=$((i + 1)); b=${f##*/}; h=$(sha256sum < "$f" | cut -d' ' -f1)
    grep -q "^$h  $b\$" <<< "$have" && continue
    ok=0
    for try in 1 2 3; do
        # A dropped link can leave a send hanging: 16 MiB takes ~100 s at 170 KB/s.
        if timeout 900 ./port put "$f" "$P/$b" > /dev/null; then ok=1; break; fi
        echo "piece $b failed (try $try)" >&2; sleep 15
    done
    [ $ok = 1 ] || { echo "put-big: giving up at $b; rerun to resume" >&2; exit 1; }
    echo "$i/$n $b"
done
r=$(./port sh "cat $P/p.* | unxz > '$DST.part' && [ \"\$(sha256sum < '$DST.part' | cut -d' ' -f1)\" = $SUM ] &&
    mv '$DST.part' '$DST' && sync && rm -rf $P && echo PUT-BIG-OK" 1800)
case "$r" in *PUT-BIG-OK*) ;; *) echo "put-big: unpacked file does not match on the phone: $r" >&2; exit 1 ;; esac
rm -rf "$C"
echo "$F -> $DST (sha256 ok)"
