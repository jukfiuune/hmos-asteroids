#!/bin/bash
# The background-app freezer, from the laptop (phone on USB), read-only: scripts/freezer-check.sh (also run by health.sh)
#   - kstate (netlink unit 30) loaded, which build (prep.d/15-kstate.sh), and its two clients: the suspend manager
#     (mask 24: signals and binder calls to frozen apps) and lowpower_manager (mask 80: calls into the frozen container)
#   - "netlink channel is not init" from lowpower_manager in the live hilog (its channel failed to come up)
#   - apps killed while frozen at launch: LIFECYCLE_TIMEOUT logs with IS_FROZEN = 1 since boot (a relaunch that was
#     not thawed: kstate's one-way binder report missing or ignored)
#   - container pause attempts (lowpower_manager's Pre-Freeze lines; each fails with -205 here, docs/gaps.md Q7)
# Each line starts with ok or a "!" for something to look at.
cd "$(dirname "$0")/.."
python3 scripts/m0net.py sh '
ok() { echo "ok  freezer: $*"; }
bad() { echo "!   freezer: $*"; }
if grep -q "^kstate " /proc/modules; then
    v=$(cat /sys/module/kstate/version 2>/dev/null)
    ok "kstate loaded (${v:-vendor_boot build, no version}); events: binder $(cat /sys/module/kstate/parameters/binder_events) (one-way $(cat /sys/module/kstate/parameters/oneway_events 2>/dev/null || echo n/a)), signal $(cat /sys/module/kstate/parameters/signal_events)"
    [ -n "$v" ] || bad "kstate is vendor_boot'"'"'s old build: frozen apps are not thawed on relaunch"
else
    bad "kstate not loaded: no app is frozen or thawed through the kernel channel"
fi
c=$(dmesg | grep -a "kstate: port" | tail -4)
echo "$c" | grep -q "mask 24" && ok "suspend manager registered (mask 24)" || bad "suspend manager not registered with kstate (dmesg rotated?)"
echo "$c" | grep -q "mask 80" && ok "lowpower_manager registered (mask 80)" || bad "lowpower_manager not registered with kstate (dmesg rotated?)"
H=/data/local/tmp/freezer-check.hilog
chroot /hmos-root /system/bin/hilog -x 2>/dev/null > $H
n=$(grep -c "netlink channel is not init" $H); [ "$n" = 0 ] && ok "no \"netlink channel is not init\" in the live log" || bad "lowpower_manager: \"netlink channel is not init\" x$n in the live log"
n=$(grep -c "perform Pre-Freeze action" $H); [ "$n" = 0 ] && ok "no container pause attempts in the live log" || bad "container pause attempts in the live log: $n (they fail: docs/gaps.md Q7)"
rm -f $H
up=$(cut -d. -f1 /proc/uptime); k=0
for f in /data/log/eventlog/LIFECYCLE_TIMEOUT-*.log; do
    [ -f "$f" ] || continue
    [ $(( $(date +%s) - $(stat -c %Y "$f") )) -lt $up ] || continue
    grep -q "IS_FROZEN = 1" "$f" && k=$((k + 1)) && bad "killed while frozen at launch: $(sed -n "s/^PACKAGE_NAME = //p" "$f" | head -1) ($(basename "$f"))"
done
[ $k = 0 ] && ok "no app killed while frozen at launch since boot"
' 120
