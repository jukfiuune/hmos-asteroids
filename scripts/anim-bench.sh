#!/bin/bash
# Animation benchmark (laptop side): every gesture RUNS times on the phone with scripts/anim-bench-phone.sh, then
# scripts/anim-bench-summary.py writes one results file per run of this script:
#   recordings/anim/<stamp>/results.tsv   one row per animation (frames, fps, janks, start latency, ...)
#   recordings/anim/<stamp>/results.md    per animation type: medians over the runs, thermal, GPU and CPU residency
#   scripts/anim-bench.sh [-t] [-l label] runs gesture...   e.g. scripts/anim-bench.sh 5 app recents cc shade scroll
#   -t: also a raw ftrace per gesture (RS RenderFrame, GPU time per submission; heavier, ~2-5 MB per gesture)
#   -l: a label written into results.md (what this run measures, e.g. "base" or "idle_timer 10 ms")
#   -d: add the gestures to an existing run directory (one whose run stopped early) instead of a new one
#   ANIM_DEFAULT="app recents cc shade scroll" when no gesture is given.
# The phone must be unlocked (no PIN) and on the home screen. Holds the screen on during the run and restores it.
set -e
cd "$(dirname "$0")/.."
TRACE=; LABEL=; OUT=
while [ "${1#-}" != "$1" ]; do
    case $1 in -t) TRACE=trace ;; -l) LABEL=$2; shift ;; -d) OUT=$2; shift ;; *) echo "unknown option $1" >&2; exit 2 ;; esac; shift
done
N=$1; shift
set -- ${@:-app recents cc shade scroll}
if [ -z "$OUT" ]; then
    OUT=recordings/anim/$(date +%Y%m%d-%H%M%S)
    mkdir -p "$OUT"
    echo "${LABEL:-unlabelled}" > "$OUT/label"
fi
S="python3 scripts/m0net.py"
$S put scripts/anim-bench-phone.sh /data/asteroids/anim-bench-phone.sh >/dev/null
./port hsh 'power-shell wakeup; power-shell timeout -o 600000' >/dev/null
git rev-parse --short HEAD > "$OUT/git"; git status --short | grep -v "^??" >> "$OUT/git" || true
for g in "$@"; do
    echo "== $g"
    $S sh "rm -rf /data/asteroids/anim/$g; mkdir -p /data/asteroids/anim; nohup /asteroids/bin/busybox sh /data/asteroids/anim-bench-phone.sh $g $N $TRACE >/dev/null 2>&1 &" 10 >/dev/null
    for i in $(seq 1 300); do
        sleep 2
        [ "$($S sh "cat /data/asteroids/anim/$g/done 2>/dev/null" 10)" = done ] && break
    done
    $S sh "cd /data/asteroids/anim/$g && tar -cf /data/asteroids/anim/$g.tar ." 60 >/dev/null
    mkdir -p "$OUT/$g"
    for try in 1 2 3; do $S get /data/asteroids/anim/$g.tar "$OUT/$g.tar" >/dev/null && break; sleep 5; done
    tar -xf "$OUT/$g.tar" -C "$OUT/$g" && rm "$OUT/$g.tar"
    $S sh "rm -rf /data/asteroids/anim/$g /data/asteroids/anim/$g.tar" 10 >/dev/null
    [ -f "$OUT/$g/error" ] && { cat "$OUT/$g/error" >&2; exit 1; }
    if [ -f "$OUT/$g/trace.txt.gz" ]; then
        # A run on the lock screen, or with a stray app window, measures the wrong thing.
        # The apps a gesture opens itself are expected: app opens Phone (contacts), appfast Phone, Messages (mms) and
        # Browser; lock shows the lock screen.
        ok='contacts|settings'; [ $g = appfast ] && ok="$ok|mms|browser"; [ $g = lock ] && ok="$ok|SCBScreenLock"
        bad=$(zcat "$OUT/$g/trace.txt.gz" | grep -o 'OnDraw\[\(SCBScreenLock\|WindowScene_[A-Za-z.]*\)' | sort -u |
              grep -v -E "$ok" | tr '\n' ' ')
        [ -n "$bad" ] && { echo "unexpected window during $g: $bad" | tee "$OUT/$g/INVALID" >&2; exit 1; }
    fi
done
./port hsh 'power-shell timeout -r' >/dev/null
python3 scripts/anim-bench-summary.py "$OUT"
echo "$OUT"
