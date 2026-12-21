#!/bin/sh
# asteroids: memory-pressure run on the phone (M1's shell, busybox), started by scripts/memhog-test.sh:
#   memhog-run.sh <floor_mb> <hold_s> [cap_mb]
# Records which app processes exist before, every second during and after a memhog run (common/stress/memhog.c),
# and who killed what: the kernel OOM killer (kmsg "Out of memory"/"Killed process"), Android's lmkd in the
# container (kmsg "lowmemorykiller"), memmgr (hilog lines of memmgrservice that mention kill). Output in
# /data/asteroids/memhog/: apps-before.txt, apps-after.txt (pid adj rss_kb name), samples.txt, hog.txt, kmsg.txt,
# hilog-memmgr.txt, vmstat-before.txt, vmstat-after.txt. Thermal protection is not touched.
FLOOR=${1:-300}; HOLD=${2:-60}; CAP=${3:-8192}
O=/data/asteroids/memhog
R=/hmos-root
mkdir -p /data/asteroids/memhog
rm -f /data/asteroids/memhog/*.txt /data/asteroids/memhog/done /data/asteroids/memhog/hog.done /data/asteroids/memhog.stop
apps() {  # every process with a positive oom_score_adj: apps and the container's processes
	for p in /proc/[0-9]*; do
		a=$(cat $p/oom_score_adj 2>/dev/null) || continue
		[ "$a" -gt 0 ] 2>/dev/null || continue
		r=$(awk '/VmRSS/{print $2}' $p/status 2>/dev/null)
		n=$(tr '\0' ' ' < $p/cmdline 2>/dev/null | cut -d' ' -f1)
		echo "${p#/proc/} $a ${r:-0} ${n:-?}"
	done | sort -k2n
}
apps > $O/apps-before.txt
cat /proc/vmstat > $O/vmstat-before.txt
KM0=$(dmesg | wc -l)
(timeout $((HOLD + 600)) chroot $R /system/bin/hilog 2>/dev/null | grep -i 'memmgrservice' | grep -iE 'kill' > $O/hilog-memmgr.txt &)
(while [ ! -f $O/hog.done ]; do
	m=$(awk '/MemAvailable/{a=$2}/SwapFree/{s=$2}/SwapTotal/{t=$2}/^Cached/{c=$2}END{print int(a/1024), int((t-s)/1024), int(c/1024)}' /proc/meminfo)
	z=$(awk '/^zswapd_(reclaimed|wakeup)|^pswpout/{printf "%s=%s ", $1, $2}' /proc/vmstat)
	echo "$(cut -d' ' -f1 /proc/uptime) avail_mb/swap_used_mb/cached_mb=$(echo $m | tr ' ' /) apps=$(apps | wc -l) $z" >> $O/samples.txt
	sleep 1
done) &
/data/asteroids/memhog.bin $FLOOR $HOLD -900 64 $CAP > $O/hog.txt 2>&1
sleep 5
touch $O/hog.done
apps > $O/apps-after.txt
cat /proc/vmstat > $O/vmstat-after.txt
dmesg | tail -n +$((KM0 + 1)) | grep -iE 'out of memory|killed process|oom|lowmemorykiller|lmk' > $O/kmsg.txt
echo done > $O/done
