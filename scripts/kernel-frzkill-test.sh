#!/bin/bash
# Boots a phone kernel Image on QEMU's arm64 virt board and checks that a dead container's frozen processes go with it
# (gaps.md Q16, common/kernel/freezer-killed-tasks.patch): common/stress/frzkill.c, its
# cases, its race rounds, and the
# race rounds with system suspend's freezer cycling (pm_test), in three guests side by side, about a minute.
#   scripts/kernel-frzkill-test.sh [Image or Image.gz]
set -e
cd "$(dirname "$0")/.."
HB=${HARMONY_BUILD:-$HOME/harmony-build}
IMG=${1:-$HB/src/out/kernel/arch/arm64/boot/Image.gz}
T=$(mktemp -d); trap 'rm -rf $T' EXIT
mkdir -p $T/root/{bin,proc,sys,dev,tmp}
cp $HB/tools/busybox/x/bin/busybox.static $T/root/bin/busybox
N=$HB/ohos/sdk/native
$N/llvm/bin/clang --target=aarch64-linux-ohos --sysroot=$N/sysroot -O2 -static -fuse-ld=lld common/stress/frzkill.c -o $T/root/bin/frzkill
cat > $T/root/init <<'I'
#!/bin/busybox sh
/bin/busybox --install -s /bin
mknod /dev/null c 1 3; mount -t proc proc /proc; mount -t sysfs sys /sys
mkdir -p /dev/frz; mount -t cgroup -o freezer none /dev/frz
mount -t tmpfs tmpfs /sys/fs/cgroup; mkdir -p /sys/fs/cgroup/unified; mount -t cgroup2 none /sys/fs/cgroup/unified
echo "== kernel $(uname -r)"
if grep -q frzkill.suspend /proc/cmdline; then
    # An init that dies just as suspend starts waits for children suspend has frozen, and suspend for it, until this
    # timeout (20 s by default): 6.6 with or without our patch, so such a failed suspend is only counted.
    echo 1000 > /sys/power/pm_freeze_timeout; echo freezer > /sys/power/pm_test; S=suspend
    while [ ! -e /tmp/stop ]; do echo freeze > /sys/power/state; sleep 0.2; done 2>/tmp/suspend.err &
fi
frzkill $(sed -n 's/.*frzkill.rounds=\([0-9]*\).*/\1/p' /proc/cmdline) $S
touch /tmp/stop; wait
if grep -q frzkill.suspend /proc/cmdline; then
    n=$(cat /sys/power/suspend_stats/success); [ "$n" -gt 2 ] && echo "PASS: $n suspend freezes, $(cat /sys/power/suspend_stats/fail) failed" ||
        echo "FAIL: suspend freezes: $n ($(sort -u /tmp/suspend.err))"
fi
n=$(dmesg | grep -cE 'BUG:|WARNING:|Oops|Kernel panic|blocked for more')
[ "$n" = 0 ] && echo "PASS: no kernel warnings" || { echo "FAIL: $n kernel warnings"; dmesg | grep -A12 -E 'BUG:|WARNING:|Oops|blocked for'; }
echo "== END"
poweroff -f
I
chmod 755 $T/root/init
(cd $T/root && find . | cpio -o -H newc --quiet | gzip > $T/initrd.gz)
case $IMG in *.gz) gzip -dc "$IMG" > $T/Image ;; *) cp "$IMG" $T/Image ;; esac
run() { # log, extra kernel argument
    timeout 110 qemu-system-aarch64 -M virt,gic-version=3 -cpu max,pauth-impdef=on -smp 2 -m 512 -display none -monitor none \
        -serial file:$1 -no-reboot -kernel $T/Image -initrd $T/initrd.gz -append "console=ttyAMA0 panic=-1 loglevel=4 $2" </dev/null
}
run $T/cases.log & run $T/race.log frzkill.rounds=${ROUNDS:-60} &
run $T/suspend.log "frzkill.rounds=15 frzkill.suspend suspend.pm_test_delay=1" & wait
r=0
for l in cases race suspend; do
    echo "--- $l"; tr -d '\r' < $T/$l.log
    if grep -q '^FAIL' $T/$l.log || ! grep -q '^== END' $T/$l.log; then r=1; fi
done
exit $r
