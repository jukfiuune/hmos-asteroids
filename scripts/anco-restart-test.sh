#!/bin/sh
# Live test of gaps.md Q16: kills the Android container's init while one of its apps is frozen and measures how long
# Android needs to come back by itself. It never thaws anything. CLOSES EVERY OPEN ANDROID APP. In M1's root shell:
#   ./port put scripts/anco-restart-test.sh /data/local/tmp/anco-restart-test.sh
#   ./port sh 'sh /data/local/tmp/anco-restart-test.sh [rounds, default 3]' 600
# The container must be up, with an Android app opened and left (Home) a minute ago, so the guest has frozen some.
# If the guest never comes back (a kernel without freezer-killed-tasks.patch): sh /data/local/tmp/anco-restart-test.sh thaw
F=/proc/1/root/sys/fs/cgroup/freezer
up() { cut -d' ' -f1 /proc/uptime; }
since() { echo "$(up) $1" | awk '{printf "%.1f", $1 - $2}'; }
init() { pgrep -f '^/system/bin/init second_stage' | head -1; }
prop() { nsenter -t $1 -m -u -i -n -p -- /system/bin/getprop $2 2>/dev/null; }
# Frozen groups with processes: "<group> <pid> <name>", the guest's (g) or HarmonyOS's own (h). After a suspend
# a frozen group reads FREEZING (6.6's resume), its processes still don't run.
groups() {
    find $F/ -name freezer.state | while read -r s; do
        case "$(cat $s 2>/dev/null)" in FROZEN|FREEZING) ;; *) continue ;; esac
        d=${s%/freezer.state}
        for p in $(cat $d/cgroup.procs 2>/dev/null); do
            if grep -q '::/isulad/' /proc/$p/cgroup 2>/dev/null; then k=g; else k=h; fi
            [ $k = $1 ] && echo "${d#$F/} $p $(tr '\0' ' ' < /proc/$p/cmdline 2>/dev/null | cut -d' ' -f1)"
        done
    done
}
if [ "$1" = thaw ]; then
    groups g | while read -r d p n; do echo "thaw $d ($n)"; echo THAWED > $F/$d/freezer.state; done; exit
fi
bad=0; grep -q ' wake_frozen_dying$' /proc/kallsyms || { echo "! this kernel lacks freezer-killed-tasks.patch"; exit 1; }
I=$(init); [ -n "$I" ] && [ "$(prop $I sys.boot_completed)" = 1 ] || { echo "! no booted guest: open an Android app first"; exit 1; }
wait_frozen() { # seconds: until the guest has frozen an app
    s=$(up); while [ "$(since $s | cut -d. -f1)" -lt $1 ]; do [ -n "$(groups g)" ] && return 0; sleep 0.2; done; return 1
}
groups h > /data/local/tmp/q16-h0; echo "HarmonyOS apps frozen before: $(wc -l < /data/local/tmp/q16-h0)"
r=1
while [ $r -le ${1:-3} ]; do
    if ! wait_frozen 90; then
        # Nothing frozen by the guest itself (no app was opened since it started): freeze one of its processes here.
        p=$(pgrep -f '^(com.android.vending|com.google.android.gms|com.android.systemui)' | head -1)
        [ -n "$p" ] || { echo "! round $r: nothing to freeze"; bad=1; break; }
        mkdir -p $F/Group_q16; echo THAWED > $F/Group_q16/freezer.state
        echo $p > $F/Group_q16/cgroup.procs; echo FROZEN > $F/Group_q16/freezer.state; sleep 1
        echo "round $r: the guest froze nothing in 90 s; frozen by this test: $p $(tr '\0' ' ' < /proc/$p/cmdline)"
    fi
    # CPU ticks over ten half seconds. While the pause is blocked (gaps.md Q7) the guest freezes its apps for each pause
    # attempt and thaws them half a second later, so often there is nothing to count. The guest also thaws an app for a call
    # or an alarm: only steps with the app frozen at both ends count.
    n=0; m=0; i=0; : > /data/local/tmp/q16-t0
    while [ $i -le 10 ]; do
        groups g | while read -r d p x; do echo "$d $p $x $(sed 's/.*) //' /proc/$p/stat | cut -d' ' -f12,13)"; done > /data/local/tmp/q16-t1
        n=$((n + $(awk 'NR == FNR { t[$1 $2] = $4 + $5; next } ($1 $2) in t' /data/local/tmp/q16-t0 /data/local/tmp/q16-t1 | wc -l)))
        m=$((m + $(awk 'NR == FNR { t[$1 $2] = $4 + $5; next } ($1 $2) in t && t[$1 $2] != $4 + $5' /data/local/tmp/q16-t0 /data/local/tmp/q16-t1 | wc -l)))
        mv /data/local/tmp/q16-t1 /data/local/tmp/q16-t0; sleep 0.5; i=$((i + 1))
    done
    echo "round $r: $m of $n half seconds of frozen apps with CPU time used"
    i=0; while groups g > /data/local/tmp/q16-g; [ ! -s /data/local/tmp/q16-g ] && [ $i -lt 300 ]; do sleep 0.2; i=$((i + 1)); done
    [ -s /data/local/tmp/q16-g ] || { echo "! round $r: no app frozen for a minute or more, not killed"; bad=1; break; }
    echo "round $r: $(wc -l < /data/local/tmp/q16-g) frozen Android process(es) at the kill: $(awk '{printf "%s ", $3}' /data/local/tmp/q16-g)"
    L=$(pgrep lxc-start | head -1); k=$(up); kill -9 $I
    while [ -d /proc/$I ] && [ "$(since $k | cut -d. -f1)" -lt 20 ]; do sleep 0.1; done
    [ -d /proc/$I ] && { echo "! round $r: the old init is still there after 20 s: Q16 not fixed (thaw: this script with 'thaw')"; bad=1; break; }
    d=$(since $k); while [ -n "$L" ] && [ -d /proc/$L ] && [ "$(since $k | cut -d. -f1)" -lt 30 ]; do sleep 0.1; done
    l=$(since $k); N=
    while [ "$(since $k | cut -d. -f1)" -lt 90 ]; do N=$(init); [ -n "$N" ] && [ "$N" != "$I" ] && break; N=; sleep 0.2; done
    [ -n "$N" ] || { echo "! round $r: old guest gone in $d s, no new one in 90 s"; bad=1; break; }
    n=$(since $k)
    while [ "$(since $k | cut -d. -f1)" -lt 150 ] && [ "$(prop $N sys.boot_completed)" != 1 ]; do sleep 0.3; done
    [ "$(prop $N sys.boot_completed)" = 1 ] || { echo "! round $r: new init $N, not booted 150 s after the kill"; bad=1; break; }
    echo "round $r: old guest gone $d s, lxc-start gone $l s, new init $n s, boot_completed $(since $k) s after the kill"
    I=$N; r=$((r + 1))
    # The fusion manager reboots the phone after three failed starts in a row; this test makes none, but stop on it.
    [ "$(chroot /hmos-root /system/bin/param get hmos_fusion_mgr.ctl.restart_device 2>/dev/null)" = true ] &&
        { echo "! the fusion manager wants to restart the device"; bad=1; break; }
done
rmdir $F/Group_q16 2>/dev/null
# HarmonyOS's own frozen apps: one that is no longer frozen was thawed by HarmonyOS or ended.
groups h > /data/local/tmp/q16-h1
echo "HarmonyOS apps frozen after: $(wc -l < /data/local/tmp/q16-h1); no longer frozen: $(grep -vxF -f /data/local/tmp/q16-h1 /data/local/tmp/q16-h0 | tr '\n' ';')"
rm -f /data/local/tmp/q16-h0 /data/local/tmp/q16-h1 /data/local/tmp/q16-g /data/local/tmp/q16-t0; [ $bad = 0 ] && echo "== ok" || echo "== FAILED"
exit $bad
