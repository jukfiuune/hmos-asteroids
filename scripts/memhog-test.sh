#!/bin/bash
# Memory-pressure test (laptop side), gaps.md D1-D4: opens stock apps from the home screen so they sit in the
# background, then fills memory with common/stress/memhog.c down to a floor and holds it there
# (common/stress/memhog-run.sh), and reports who was killed, by whom, and which apps came back warm.
#   scripts/memhog-test.sh [-l label] [floor_mb] [hold_s]      (defaults 300 MB, 60 s)
# Output: recordings/memhog/<stamp>/ (the phone's files and summary.txt). The phone must be unlocked (no PIN) on the
# first home-screen page. memhog itself is built by build/asteroids/tools.sh; for a run before that, build it with
# the SDK clang and put it at /data/asteroids/memhog.bin (MEMHOG=<local binary>).
set -e
cd "$(dirname "$0")/.."
LABEL=; [ "$1" = -l ] && { LABEL=$2; shift 2; }
FLOOR=${1:-300}; HOLD=${2:-60}
OUT=recordings/memhog/$(date +%Y%m%d-%H%M%S); mkdir -p "$OUT"; echo "${LABEL:-unlabelled}" > "$OUT/label"
S="python3 scripts/m0net.py"
[ -n "$MEMHOG" ] && $S put "$MEMHOG" /data/asteroids/memhog.bin >/dev/null && $S sh "chmod 755 /data/asteroids/memhog.bin" 10 >/dev/null
$S sh "[ -x /data/asteroids/memhog.bin ] || cp /asteroids/bin/memhog /data/asteroids/memhog.bin" 10 >/dev/null
$S put common/stress/memhog-run.sh /data/asteroids/memhog-run.sh >/dev/null
./port hsh 'power-shell wakeup; power-shell timeout -o 900000' >/dev/null
T=/asteroids/bin/tap
home="$T swipe 540 2385 540 1500 120; sleep 2"
# Home-screen positions (1080x2392, 2026-12-20 layout): Video, Music; Themes, Gallery, Settings; Phone, Messages,
# Browser. Not AppGallery (sign-in prompts) or Camera.
for app in "video 640 1480" "music 920 1480" "themes 405 1760" "gallery 670 1760" "settings 920 1760" \
           "phone 140 2200" "messages 405 2200" "browser 675 2200"; do
    set -- $app
    echo "open $1"
    $S sh "$home; $T $2 $3; sleep 5; $home" 40 >/dev/null
done
$S sh "nohup /asteroids/bin/busybox sh /data/asteroids/memhog-run.sh $FLOOR $HOLD >/dev/null 2>&1 &" 10 >/dev/null
for i in $(seq 1 $(( (HOLD + 900) / 5 ))); do
    sleep 5
    [ "$($S sh "cat /data/asteroids/memhog/done 2>/dev/null" 10)" = done ] && break
done
$S sh "cd /data/asteroids/memhog && tar -cf /data/asteroids/memhog.tar ." 30 >/dev/null
$S get /data/asteroids/memhog.tar "$OUT/memhog.tar" >/dev/null
tar -xf "$OUT/memhog.tar" -C "$OUT" && rm "$OUT/memhog.tar"
# Relaunch: tap each app again and see whether its process survived (warm) or was started anew (cold).
for app in "video 640 1480" "music 920 1480" "themes 405 1760" "gallery 670 1760" "settings 920 1760" \
           "phone 140 2200" "messages 405 2200" "browser 675 2200"; do
    set -- $app
    $S sh "$home; $T $2 $3; sleep 4; $home" 40 >/dev/null
done
$S sh "for p in /proc/[0-9]*; do a=\$(cat \$p/oom_score_adj 2>/dev/null) || continue; [ \"\$a\" -gt 0 ] 2>/dev/null || continue; echo \"\${p#/proc/} \$a \$(tr '\\0' ' ' < \$p/cmdline | cut -d' ' -f1)\"; done" 30 > "$OUT/apps-relaunched.txt"
./port hsh 'power-shell timeout -r' >/dev/null
python3 - "$OUT" <<'EOF'
import sys, os
d = sys.argv[1]
def load(f):
    r = {}
    for l in open(os.path.join(d, f)):
        p = l.split()
        if len(p) >= 4: r[p[0]] = (int(p[1]), p[3] if len(p) > 3 else p[-1])
        elif len(p) == 3: r[p[0]] = (int(p[1]), p[2])
    return r
b, a, rl = load('apps-before.txt'), load('apps-after.txt'), load('apps-relaunched.txt')
gone = sorted((v[0], v[1]) for k, v in b.items() if k not in a)
hog = [l for l in open(os.path.join(d, 'hog.txt'))]
km = open(os.path.join(d, 'kmsg.txt')).read().splitlines()
mm = open(os.path.join(d, 'hilog-memmgr.txt')).read().splitlines()
def vm(f):
    return {l.split()[0]: int(l.split()[1]) for l in open(os.path.join(d, f))}
v0, v1 = vm('vmstat-before.txt'), vm('vmstat-after.txt')
keys = ['oom_kill', 'pswpout', 'pswpin', 'pgsteal_kswapd', 'pgsteal_direct', 'allocstall_normal', 'zswapd_wakeup',
        'zswapd_reclaimed', 'zswapd_scanned', 'zswapd_medium_press', 'zswapd_critical_press', 'workingset_refault_file']
with open(os.path.join(d, 'summary.txt'), 'w') as s:
    s.write(f"label: {open(os.path.join(d, 'label')).read().strip()}\n")
    s.write(f"hog: {hog[0].strip() if hog else '-'} ... {hog[-1].strip() if hog else '-'}\n")
    s.write(f"processes with adj>0: before {len(b)}, after {len(a)}; gone during the run: {len(gone)}\n")
    for adj, n in gone: s.write(f"  gone adj={adj} {n}\n")
    s.write(f"kernel OOM/lmk lines: {len(km)}\n" + ''.join('  ' + l + '\n' for l in km[:40]))
    s.write(f"memmgr kill lines: {len(mm)}\n" + ''.join('  ' + l[:200] + '\n' for l in mm[:40]))
    s.write('vmstat deltas: ' + ' '.join(f"{k}={v1.get(k, 0) - v0.get(k, 0)}" for k in keys if k in v0 or k in v1) + '\n')
    names_before = {v[1] for v in b.values()}
    warm = [n for n in names_before if n in {v[1] for v in a.values()}]
    s.write(f"relaunch: apps alive after the run (warm on relaunch): {len(warm)} of {len(names_before)}\n")
print(open(os.path.join(d, 'summary.txt')).read())
EOF
echo "$OUT"
