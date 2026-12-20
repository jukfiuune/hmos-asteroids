#!/bin/sh
# asteroids: which zram compressor (gaps.md D2): compresses real app memory with each algorithm the kernel has, on the
# silver cores (0-3, where zswapd and kswapd mostly run) and on one gold core, and reports ratio and speed.
#   zram-algo-bench.sh <bin dir> [mb]      (M1's shell; zram.ko and zsmalloc.ko loaded, zram0 unused)
# <bin dir> holds common/stress/pin.c (CPU pinning; busybox has no taskset) and anondump.c, built static.
# Test data: the resident, non-zero pages of a few stock apps' private anonymous mappings (Gallery, Settings, Music,
# Themes, Browser) via pagemap, in /data/local/tmp/zram-bench.bin (deleted at the end; it never leaves the phone).
# zram stores zero pages without compressing them, so they are left out of the comparison.
PIN=$1/pin; MB=${2:-384}
D=/data/local/tmp/zram-bench.bin
Z=/sys/block/zram0
: > $D
$1/anondump $D $MB $(for n in com.huawei.hmos.photos com.huawei.hmos.settings com.huawei.hmsapp.music \
	com.huawei.hmsapp.thememanager com.huawei.hmos.browser; do pidof $n | cut -d' ' -f1; done) >/dev/null
SZ=$(stat -c %s $D)
echo "data: $((SZ / 1048576)) MB of app anon memory"
B=/dev/block/zram0; [ -b $B ] || B=/dev/zram0
for cpus in f 80; do
	for a in $(cat $Z/comp_algorithm | tr -d '[]'); do
		echo 1 > $Z/reset
		echo $a > $Z/comp_algorithm
		echo $((SZ + 64 * 1048576)) > $Z/disksize
		t0=$(cut -d' ' -f1 /proc/uptime)
		$PIN $cpus dd if=$D of=$B bs=1M oflag=direct 2>/dev/null
		t1=$(cut -d' ' -f1 /proc/uptime)
		$PIN $cpus dd if=$B of=/dev/null bs=1M count=$((SZ / 1048576)) iflag=direct 2>/dev/null
		t2=$(cut -d' ' -f1 /proc/uptime)
		set -- $(cat $Z/mm_stat)
		echo "cpus=$cpus algo=$a ratio=$(awk "BEGIN{printf \"%.2f\", $1/$2}") orig_mb=$(($1 / 1048576)) compr_mb=$(($2 / 1048576)) mem_used_mb=$(($3 / 1048576)) write_mb_s=$(awk "BEGIN{printf \"%.0f\", $SZ/1048576/($t1-$t0)}") read_mb_s=$(awk "BEGIN{printf \"%.0f\", $SZ/1048576/($t2-$t1)}")"
	done
done
echo 1 > $Z/reset
rm -f $D
