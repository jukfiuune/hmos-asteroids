#!/bin/busybox sh
# Init of scripts/kernel-qemu-smoke.sh's initramfs: boots the phone's kernel Image on QEMU's virt board and exercises
# what the memory manager does (gaps.md D1-D7) and the kernel features of P10-P12. Prints PASS/FAIL lines, then powers off.
/bin/busybox --install -s /bin
mount -t proc proc /proc; mount -t sysfs sys /sys; mount -t devtmpfs dev /dev
echo "== kernel $(uname -r)"
t() { if "$@"; then echo "PASS: $*"; else echo "FAIL: $*"; fi; }
mkdir -p /dev/memcg; mount -t cgroup -o memory none /dev/memcg
for f in memory.app_score memory.name memory.zswapd_single_memcg_param memory.avail_buffers memory.eswap_info \
         memory.zswapd_pressure memory.zswapd_pressure_show memory.zswapd_presure_show memory.zram_wm_ratio \
         memory.force_shrink_anon memory.total_info_per_app; do t test -e /dev/memcg/$f; done
# what memmgr's ReclaimStrategyManager::Init writes to the root memcg
t sh -c 'echo 0 > /dev/memcg/memory.app_score'
t sh -c 'echo root > /dev/memcg/memory.name'
t sh -c 'echo "0 90 60 50" > /dev/memcg/memory.zswapd_single_memcg_param'
for g in perf_critical perf_sensitive 100 100/app_a 100/app_b; do mkdir -p /dev/memcg/$g; done
t sh -c 'echo 300 > /dev/memcg/100/app_a/memory.app_score; echo app_a > /dev/memcg/100/app_a/memory.name'
t sh -c 'echo 800 > /dev/memcg/100/app_b/memory.app_score; echo app_b > /dev/memcg/100/app_b/memory.name'
t test -e /proc/kswapd_monitor
# D7: Huawei's memmgr parses "key value" from presure_show; OpenHarmony's file keeps "key:value"
echo "presure_show: $(tr '\n' '|' < /dev/memcg/memory.zswapd_presure_show)"
t grep -qE '^buffer_size [0-9]+$' /dev/memcg/memory.zswapd_presure_show
t grep -qE '^buffer_size:[0-9]+$' /dev/memcg/memory.zswapd_pressure_show
# P10: the pids controller on its own v1 hierarchy, as appspawn mounts it, and a group per process
t sh -c 'awk "\$1==\"pids\"{e=\$4} END{exit e!=1}" /proc/cgroups'
mkdir -p /dev/pids; t mount -t cgroup -o pids none /dev/pids
mkdir -p /dev/pids/native/smoke; t sh -c 'echo $$ > /dev/pids/native/smoke/cgroup.procs'
t sh -c 'echo $$ > /dev/pids/cgroup.procs'
# P11: binder's /proc/transaction_proc
t test -r /proc/transaction_proc
# P12: a tty ioctl on access_token_id is refused (ENOTTY) without a "magic fail" line
[ -c /dev/access_token_id ] || mknod /dev/access_token_id c $(tr : ' ' < /sys/class/misc/access_token_id/dev) 2>/dev/null
echo "access_token_id: $(cat /sys/class/misc/access_token_id/dev 2>&1) $(dmesg | grep -m1 access_tokenid)"
t test -c /dev/access_token_id
stty -F /dev/access_token_id > /tmp/stty.log 2>&1; echo "stty on access_token_id: $(cat /tmp/stty.log)"
t sh -c '! dmesg | grep -q "magic fail"'
echo "zswapd: $(ps | grep -c '\[zswapd')  lru_gen: $(cat /sys/kernel/mm/lru_gen/enabled)"
# zram as prep.d/44-zram.sh sets it up
t insmod /mod/zsmalloc.ko; t insmod /mod/zram.ko
t sh -c 'echo readonly > /sys/block/zram0/group'
t sh -c 'echo lzo-rle > /sys/block/zram0/comp_algorithm'
t sh -c 'echo 768M > /sys/block/zram0/disksize'
mknod /dev/zram0 b $(cut -d: -f1 /sys/block/zram0/dev) $(cut -d: -f2 /sys/block/zram0/dev) 2>/dev/null
t mkswap /dev/zram0; t swapon /dev/zram0
t sh -c 'echo 30 > /dev/memcg/memory.zram_wm_ratio'
t sh -c 'echo "1200 1150 1250 200" > /dev/memcg/memory.avail_buffers'
# two "apps" in their groups, then pressure from a third allocation
sh -c 'echo $$ > /dev/memcg/100/app_a/cgroup.procs; exec memhog 0 40 0 32 384' > /tmp/a.log &
sh -c 'echo $$ > /dev/memcg/100/app_b/cgroup.procs; exec memhog 0 40 0 32 384' > /tmp/b.log &
sleep 4
memhog 120 15 -900 32 1200 > /tmp/c.log
v() { awk -v k=$1 '$1==k{print $2}' /proc/vmstat; }
echo "vmstat: pswpout $(v pswpout) zswapd_running $(v zswapd_running) medium $(v zswapd_medium_press) critical $(v zswapd_critical_press) oom_kill $(v oom_kill)"
t test "$(v pswpout)" -gt 0
s0=$(v pswpout); t sh -c 'echo 1 > /dev/memcg/100/app_a/memory.force_shrink_anon'
echo "force_shrink_anon: pswpout +$(( $(v pswpout) - s0 ))"
wait
n=$(dmesg | grep -cE 'BUG:|WARNING:|Oops|Kernel panic')
t test "$n" = 0
echo "== DONE"
poweroff -f
