#!/bin/bash
# Copies the partitions that hold data unique to this phone (no firmware download restores them) and each LUN's GPT
# off the phone, from M1's root shell over the USB network (./port sh / get). Run it right after the port's first
# boot, before anything else (docs/flashing.md). It only reads partitions: dd from the block device into
# /data/asteroids/unique on the phone, then each file to the laptop, sha256-checked, then the phone's copies are deleted.
#
#   dump-unique.sh [out dir]      default ~/harmony-secrets/phone-backup/unique-<date>, mode 700
#
# The output is private (IMEI, MACs, calibration, keys): never put it in a git repository or ./port backup.
set -e
R=$(cd "$(dirname "$0")/.." && pwd)
OUT=${1:-$HOME/harmony-secrets/phone-backup/unique-$(date +%Y%m%d-%H%M)}
umask 077
mkdir -p "$OUT"
chmod 700 "$OUT"
P="python3 -I $R/scripts/m0net.py"
# Per partition: why it is here is in docs/flashing.md ("What is unique to this phone").
PARTS="modemst1 modemst2 fsg fsc persist vm-persist devinfo frp keystore misc ssd secdata storsec uefivarstore spunvm
connsec tzsc binfo qmcs cdt ddr apdp apdpb qweslicstore_a qweslicstore_b nt_reserve1 nt_reserve2 nt_log nt_kmsg
nt_uefi logfs"
$P sh 'mkdir -p /data/asteroids/unique && chmod 700 /data/asteroids/unique' >/dev/null
for n in $PARTS; do
    $P sh "for u in /sys/class/block/*/uevent; do grep -q '^PARTNAME=$n\$' \$u && d=/dev/\$(basename \$(dirname \$u)); done
           [ -n \"\$d\" ] && dd if=\$d of=/data/asteroids/unique/$n.img bs=1M 2>/dev/null && sync && echo DUMP-OK" 600 |
        grep -q DUMP-OK || { echo "$n: not dumped (no such partition, or dd failed)" >&2; continue; }
    $P get /data/asteroids/unique/$n.img "$OUT/$n.img"
    $P sh "rm /data/asteroids/unique/$n.img" >/dev/null
done
# Each LUN's GPT: the first 6 and last 5 blocks of 4 KiB (primary and backup header and entries).
for l in a b c d e f; do
    $P sh "s=\$(cat /sys/block/sd$l/size); b=\$((s / 8));
           dd if=/dev/sd$l of=/data/asteroids/unique/gpt-sd$l-head.bin bs=4096 count=6 2>/dev/null
           dd if=/dev/sd$l of=/data/asteroids/unique/gpt-sd$l-tail.bin bs=4096 skip=\$((b - 5)) count=5 2>/dev/null" >/dev/null
    for t in head tail; do
        $P get /data/asteroids/unique/gpt-sd$l-$t.bin "$OUT/gpt-sd$l-$t.bin"
        $P sh "rm /data/asteroids/unique/gpt-sd$l-$t.bin" >/dev/null
    done
done
$P sh 'rmdir /data/asteroids/unique' >/dev/null
cd "$OUT" && sha256sum * > SHA256SUMS && chmod 600 ./*
echo "$(ls | wc -l) files in $OUT; sizes:"
ls -l | awk 'NR > 1 { print $5, $9 }'
