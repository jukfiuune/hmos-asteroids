#!/bin/bash
# Idle power, as docs/baseline/2026-12-16.md section 6 (60 samples 1 s apart), with the USB side added because the
# phone is on USB: 60 s screen on at the home screen (held on, untouched), then 60 s screen off. Each sample:
# usb current/voltage and battery current/voltage; system power ~ USB in minus battery charge (relative only, and
# only between runs in the same charging state: the charger's losses count as system power, so compare the
# battery mA columns first).
#   scripts/gfx-idlepower.sh [label]     -> recordings/gfx/idle-<stamp>-<label>.txt and a two-line summary
set -e
cd "$(dirname "$0")/.."
OUT=recordings/gfx/idle-$(date +%Y%m%d-%H%M%S)-${1:-run}.txt
S="python3 scripts/m0net.py"
sample='U=/sys/class/power_supply/usb; Y=/sys/class/power_supply/battery; for i in $(seq 1 60); do
    echo "$(cat $U/current_now $U/voltage_now $Y/current_now $Y/voltage_now | tr "\n" " ")$(cat /sys/class/drm/card0-DSI-1/dpms)"; sleep 1; done'
./port hsh 'power-shell wakeup; power-shell timeout -o 600000' >/dev/null
$S sh "/asteroids/bin/tap swipe 540 2388 540 1200 150" 10 >/dev/null
sleep 5
{ echo "# screen on"; $S sh "$sample" 120; } > "$OUT"
./port hsh 'power-shell timeout -r; power-shell suspend' >/dev/null
sleep 5
{ echo "# screen off"; $S sh "$sample" 120; } >> "$OUT"
# Wake up again, and check: a wakeup right after the off period can be dropped (2026-12-17: the panel stayed off).
for i in 1 2 3 4 5; do
    ./port hsh 'power-shell wakeup' >/dev/null
    sleep 2
    [ "$($S sh 'cat /sys/class/drm/card0-DSI-1/dpms' 10)" = On ] && break
done
python3 - "$OUT" <<'EOF'
import sys, statistics
part = None; d = {}
for l in open(sys.argv[1]):
    if l.startswith("#"):
        part = l[2:].strip(); d[part] = []; continue
    f = l.split()
    if len(f) >= 5:
        d[part].append((int(f[0]) * int(f[1]) - int(f[2]) * int(f[3])) / 1e12)
for k, v in d.items():
    print(f"{k}: n={len(v)} system ~{statistics.mean(v):.2f} W (sd {statistics.pstdev(v):.2f})")
EOF
echo "$OUT"
