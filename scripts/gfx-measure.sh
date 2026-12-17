#!/bin/bash
# Laptop side of the graphics measurement: for each gesture, runs scripts/gfx-trace-phone.sh on the phone (RUNS
# repetitions), takes render_service's own present timestamps ("composer fps") around it, and copies the result to
# recordings/gfx/<stamp>/<gesture>/. Then scripts/gfx-summary.py on that directory.
#   scripts/gfx-measure.sh [runs] gesture...      e.g. scripts/gfx-measure.sh 5 page cc folder app
# GFX_LIGHT=1: leave the raw trace on the phone (slow link): fps, clocks, power and thread CPU only.
# The phone must be on the home screen, page 1, unlocked. Holds the screen on during the run and restores it after.
set -e
cd "$(dirname "$0")/.."
N=$1; shift
STAMP=$(date +%Y%m%d-%H%M%S)
OUT=recordings/gfx/$STAMP
mkdir -p "$OUT"
S="python3 scripts/m0net.py"
$S put scripts/gfx-trace-phone.sh /data/asteroids/gfx-trace-phone.sh >/dev/null
./port hsh 'power-shell wakeup; power-shell timeout -o 600000' >/dev/null
for g in "$@"; do
    echo "== $g"
    ./port hsh 'hidumper -s RenderService -a "composer fpsClear"' >/dev/null
    $S sh "rm -f /data/asteroids/gfx/$g/done; nohup /asteroids/bin/busybox sh /data/asteroids/gfx-trace-phone.sh $g $N >/dev/null 2>&1 &" 10 >/dev/null
    for i in $(seq 1 120); do
        sleep 2
        [ "$($S sh "cat /data/asteroids/gfx/$g/done 2>/dev/null" 10)" = done ] && break
    done
    ./port hsh 'hidumper -s RenderService -a "composer fps"' > "/tmp/gfx-fps-$g.txt" 120
    mkdir -p "$OUT/$g"
    mv "/tmp/gfx-fps-$g.txt" "$OUT/$g/present.txt"
    if [ -n "$GFX_LIGHT" ]; then
        # Slow link: check the trace on the phone (lock screen, stray app windows), keep only a slice list of
        # render_service's RenderFrame durations, and leave the raw trace behind.
        $S sh "cd /data/asteroids/gfx/$g; grep -q 'OnDraw\[SCBScreenLock' trace.txt && echo lock > INVALID;
               o=\$(grep -o 'OnDraw\[WindowScene_[A-Za-z.]*' trace.txt | sort -u | grep -v -E 'contacts|settings'); [ -n \"\$o\" ] && echo \"\$o\" >> INVALID;
               rm trace.txt" 120 >/dev/null
    fi
    $S sh "cd /data/asteroids/gfx/$g && tar -cf /data/asteroids/gfx/$g.tar ." 60 >/dev/null
    $S get /data/asteroids/gfx/$g.tar "$OUT/$g.tar" >/dev/null
    tar -xf "$OUT/$g.tar" -C "$OUT/$g" && rm "$OUT/$g.tar"
    if [ -f "$OUT/$g/INVALID" ]; then echo "invalid run ($g): $(cat "$OUT/$g/INVALID")" >&2; exit 1; fi
    [ -f "$OUT/$g/trace.txt" ] || { $S sh "rm -rf /data/asteroids/gfx/$g /data/asteroids/gfx/$g.tar" 10 >/dev/null; continue; }
    # A run on the lock screen (e.g. PIN after a restart) measures the wrong thing: stop.
    if grep -q 'OnDraw\[SCBScreenLock' "$OUT/$g/trace.txt"; then
        echo "lock screen was drawn during $g: unlock the phone and run again" | tee "$OUT/$g/INVALID" >&2; exit 1
    fi
    # Only SceneBoard's own surfaces, plus Phone (contacts) for app and Settings for settings, are expected.
    other=$(grep -o 'OnDraw\[WindowScene_[A-Za-z.]*' "$OUT/$g/trace.txt" | sort -u | grep -v -E 'contacts|settings' | tr '\n' ' ')
    if [ -n "$other" ]; then
        echo "unexpected app window during $g: $other" | tee "$OUT/$g/INVALID" >&2; exit 1
    fi
    $S sh "rm -rf /data/asteroids/gfx/$g /data/asteroids/gfx/$g.tar" 10 >/dev/null
done
./port hsh 'power-shell timeout -r' >/dev/null
echo "$OUT"
