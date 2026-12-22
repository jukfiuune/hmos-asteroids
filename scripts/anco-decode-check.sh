#!/bin/sh
# Cost of a video playing in an Android container app (gaps O11): software against hardware decoding, or before and after an
# image. Start the video first (full screen, same video, quality and brightness each time), then in M1's root shell:
#   ./port put scripts/anco-decode-check.sh /data/local/tmp/anco-decode-check.sh && ./port sh 'sh /data/local/tmp/anco-decode-check.sh' 60
# Over 30 s (or $1): CPU of the busiest processes and of the whole phone (100 % = one core), battery power, decoder
# interrupts and who holds /dev/video32, memory at both ends, codec metrics (frames dropped as MediaCodec counted them).
# The power line needs the cable out, and M1's shell is on the cable: start it
# detached with its output in a file (setsid sh ... > file 2>&1 &), unplug, replug, read. Only reads. Frames shown and refused buffers: scripts/anco-video-check.sh.
SECS=${1:-30}
case $SECS in ''|0|*[!0-9]*) echo "usage: $0 [seconds]"; exit 2 ;; esac
G=$(pgrep -f '^/system/bin/init second_stage' | head -1)
[ -n "$G" ] || { echo "no container"; exit 1; }
E="nsenter -t $G -m -u -i -n -p --"
D=$(mktemp -d /data/local/tmp/adc.XXXXXX) || exit 1
trap 'rm -rf "$D"' EXIT
B=/sys/class/power_supply/battery
[ -e /data/asteroids/no-anco-hwcodec ] && echo "mode: software (no-anco-hwcodec)" || echo "mode: hardware allowed"
echo "soc $(cat /sys/devices/soc0/soc_id 2>/dev/null), video sku $(cat /sys/devices/platform/soc/aa00000.qcom,vidc/sku_version 2>/dev/null), battery $(cat $B/status 2>/dev/null)"
# pid, name, utime+stime; the name may hold spaces, so split at the last ")".
snap() { cat /proc/[0-9]*/stat 2>/dev/null | awk '{ pid=$1; match($0, /.*\)/); n=substr($0, 1, RLENGTH); sub(/^[0-9]+ \(/, "", n); sub(/\)$/, "", n); gsub(/ /, "_", n)
    split(substr($0, RLENGTH + 2), f, " "); print pid, n, f[12] + f[13] }' > "$1"; }
mem() { awk '/^(MemAvailable|Cached|SwapFree):/ { printf "%s %d MiB  ", $1, $2 / 1024 }' /proc/meminfo; echo; }
irqs() { awk '/vidc|venus|iris/ { for (i = 2; i <= NF && $i ~ /^[0-9]+$/; i++) n += $i } END { print n + 0 }' /proc/interrupts; }
echo "memory before: $(mem)"
q0=$(irqs); awk '/^cpu / { print $2+$3+$4+$7+$8, $5+$6 }' /proc/stat > "$D/c0"; snap "$D/p0"; t0=$(cut -d' ' -f1 /proc/uptime)
i=0; while [ $i -lt "$SECS" ]; do echo "$(cat $B/current_now 2>/dev/null) $(cat $B/voltage_now 2>/dev/null)"; sleep 1; i=$((i + 1)); done > "$D/power"
snap "$D/p1"; awk '/^cpu / { print $2+$3+$4+$7+$8, $5+$6 }' /proc/stat > "$D/c1"; t1=$(cut -d' ' -f1 /proc/uptime); q1=$(irqs)
echo "memory after:  $(mem)"
echo "== CPU over $(awk "BEGIN { print $t1 - $t0 }") s (100 % = one core)"
paste -d' ' "$D/c0" "$D/c1" | awk -v t="$(awk "BEGIN { print $t1 - $t0 }")" '{ printf "whole phone %.0f %%\n", ($3 - $1) / t }'
awk -v t="$(awk "BEGIN { print $t1 - $t0 }")" 'NR == FNR { a[$1 " " $2] = $3; next } (k = $1 " " $2) in a && $3 > a[k] { printf "%6.1f %%  %s (%s)\n", ($3 - a[k]) / t, $2, $1 }' "$D/p0" "$D/p1" | sort -rn | head -14
echo "== power (mean of $SECS readings; only means something unplugged)"
awk 'NF == 2 { c = $1 < 0 ? -$1 : $1; s += c / 1e6 * $2 / 1e6; n++ } END { if (n) printf "%.2f W\n", s / n; else print "not readable" }' "$D/power"
echo "== hardware decoder: $(( (q1 - q0) / SECS )) interrupts a second; /dev/video32 held by:"
ls -l /proc/[0-9]*/fd 2>/dev/null | awk '/^\/proc\// { split($0, a, "/"); p = a[3] } / -> \/dev\/video32$/ { n[p]++ } END { for (p in n) print p, n[p] }' |
    while read -r p n; do echo "  $(tr '\0' ' ' < "/proc/$p/cmdline" | cut -c1-80) ($p): $n open"; done
echo "== guest codecs in use and dropped frames (MediaCodec metrics, newest last)"
$E /system/bin/timeout 8 /system/bin/dumpsys media.metrics 2>/dev/null | grep 'codec' | grep -E 'video/' | tail -4 | cut -c1-900
echo "== service"
$E /system/bin/getprop init.svc.vendor-qti-media-c2-hal-1-0
echo "seccomp kills in the kernel log: $(dmesg | grep -c 'type=1326')"
