#!/bin/bash
# The automated baseline of the running port, read-only (from the laptop, phone on USB): scripts/baseline.sh [--no-wake]
# Prints the sections of docs/baseline/2026-12-16.md, each fact after the command ("$ ...") that produced it, so a
# later run can be compared line by line. Takes about 4 minutes (60 s restart window, 20 s GPU samples, 2 x 60 s
# battery samples). Writes only /tmp/baseline-* and /tmp/nf.txt on the phone (M1's /tmp) and removes them at the end.
# Changes nothing on the phone, except: section 6 runs `power-shell wakeup` once if the panel is off, for a screen-on
# battery sample (--no-wake skips it; from M1's shell powermgr refuses it, see section 8). No reboot, no settings.
# Every GPU and battery sample carries the panel state (dpms, backlight brightness): screen on = dpms On.
# MACs and serials are masked (sed) before printing.
cd "$(dirname "$0")/.."
WAKE=1; [ "$1" = --no-wake ] && WAKE=0
mask() { sed -E 's/([0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}/XX:XX:XX:XX:XX:XX/g'; }
phone() { python3 scripts/m0net.py sh "$PRE
$1" "${2:-60}" | mask; }
# Phone-side prelude: c prints a command, then runs it.
PRE='export PATH=/asteroids/bin:/system/bin:$PATH
c() { echo "\$ $*"; eval "$*"; echo; }
st() { awk "{printf \"%.2f\", \$22/100}" /proc/$1/stat; }'

echo "# baseline $(date -u +%FT%TZ) (laptop clock)"
echo
echo "## 0. When"
phone '
c "cut -d\" \" -f1 /proc/uptime"
c "date -u"
c "cut -c1-80 /proc/version"
c "cat /sys/class/power_supply/battery/capacity /sys/class/power_supply/battery/status"
c "ls /tmp/keepawake.pid 2>&1; ps -A -o pid,args | grep -c \"power-shell wakeup\""
' 20

echo "## 1. Boot (kernel seconds, this boot)"
phone '
c "grep -E \"hmos-m1:|hmos-prep: (started|done)\" /data/local/tmp/dmesg-handoff.txt | grep -v \"modprobe .* failed\" | cut -c1-110"
c "tail -1 /data/local/tmp/dmesg-handoff.txt | cut -c1-110"
c "cat /data/local/tmp/asteroids-boot.log"
echo "\$ process start times (field 22 of /proc/PID/stat, 100 Hz)"
for n in ueventd hilogd samgr foundation render_service com.ohos.sceneboard; do
    p=$(pidof $n | cut -d" " -f1); echo "$n pid=$p start=$([ -n "$p" ] && st $p)"; done
echo
c "dmesg | head -1 | cut -c1-14"
c "dmesg | grep -o \"audit([0-9.]*:[0-9]*)\" | tail -1"
c "dmesg | grep -c \"avc:  denied\""
' 30

echo "## 2. Services"
echo '$ scripts/health.sh'
scripts/health.sh 2>&1 | mask
echo
echo '$ scripts/missing-services.sh'
scripts/missing-services.sh 2>&1 | mask
echo
phone '
c "ls -la /data/log/faultlog/temp /data/log/faultlog/faultlogger /data/log/faultlog/hilog 2>&1 | grep -v \"^total\""
c "ls /dev/unix/socket/hisysevent /hmos-root/dev/unix/socket/hisysevent 2>&1"
snap() { for d in /proc/[0-9]*; do n=$(cat $d/comm 2>/dev/null) && [ "$(cat $d/cmdline 2>/dev/null | head -c1)" ] && echo "$n ${d#/proc/}"; done | grep -v -E "^(sh|sort|sleep|cat|grep|awk|head|nc|busybox) " | sort; }
echo "\$ restarts: same name, one pid at both ends of a 60 s window, different pid (shell tools left out)"
snap > /tmp/baseline-ps1; sleep 60; snap > /tmp/baseline-ps2
for n in $(cut -d" " -f1 /tmp/baseline-ps1 | uniq -u); do
    b=$(grep "^$n " /tmp/baseline-ps2 | cut -d" " -f2); [ "$(echo "$b" | wc -w)" = 1 ] || continue
    a=$(grep "^$n " /tmp/baseline-ps1 | cut -d" " -f2); [ "$a" != "$b" ] && echo "restarted: $n $a -> $b"
done
echo "processes: $(wc -l < /tmp/baseline-ps1) then $(wc -l < /tmp/baseline-ps2)"
comm -23 /tmp/baseline-ps1 /tmp/baseline-ps2 | cut -d" " -f1 | sort | uniq -c | sort -rn | head -8 | sed "s/^/  gone pid of: /"
comm -13 /tmp/baseline-ps1 /tmp/baseline-ps2 | cut -d" " -f1 | sort | uniq -c | sort -rn | head -8 | sed "s/^/  new pid of: /"
rm -f /tmp/baseline-ps1 /tmp/baseline-ps2 /tmp/nf.txt
echo
' 120

echo "## 3. Memory"
phone '
c "grep -E \"^(MemTotal|MemFree|MemAvailable|Buffers|Cached|AnonPages|Shmem|SwapTotal|SwapFree|CmaTotal|CmaFree):\" /proc/meminfo"
c "cat /proc/swaps; ls -d /sys/block/zram* 2>&1"
c "cat /proc/sys/vm/swappiness /proc/sys/vm/min_free_kbytes"
c "nsenter -t 1 -m -- grep cgroup /proc/mounts"
c "nsenter -t 1 -m -- ls -F /dev/memcg | grep /"
echo "\$ memory and cpuset cgroup of app processes (uid >= 20000000), and their oom_score_adj"
for d in /proc/[0-9]*; do u=$(awk "/^Uid:/{print \$2}" $d/status 2>/dev/null); [ "${u:-0}" -ge 20000000 ] 2>/dev/null || continue
    echo "mem=$(grep memory: $d/cgroup | cut -d: -f3) cpuset=$(grep cpuset: $d/cgroup | cut -d: -f3)"; done | sort | uniq -c
for d in /proc/[0-9]*; do u=$(awk "/^Uid:/{print \$2}" $d/status 2>/dev/null); [ "${u:-0}" -ge 20000000 ] 2>/dev/null && cat $d/oom_score_adj; done | sort -n | uniq -c | tr -s " \n" " "; echo; echo
c "for f in /proc/pressure/*; do echo \$f; cat \$f; done"
c "ps -A -o pid,args | grep -E \"memmgr|lmkd|kswapd\" | grep -v grep"
c "dmesg | grep -c -i -E \"out of memory|oom-kill|killed process|lowmemorykiller\""
c "chroot /hmos-root /system/bin/hilog -x 2>/dev/null | grep -c \"memmgrservice/MM: NotifyAppStateChanged has not been initialized\""
c "chroot /hmos-root /system/bin/hilog -x 2>/dev/null | grep -c -i -E \"memmgrservice.*(kill|reclaim)\""
' 60

echo "## 4. GPU"
phone '
K=/sys/class/kgsl/kgsl-3d0
c "cat $K/gpu_model; readlink $K/devfreq"
c "cat $K/devfreq/governor $K/devfreq/available_governors"
c "cat $K/devfreq/available_frequencies"
c "cat $K/devfreq/min_freq $K/devfreq/max_freq $K/min_clock_mhz $K/max_clock_mhz"
c "cat $K/default_pwrlevel $K/min_pwrlevel $K/max_pwrlevel $K/thermal_pwrlevel $K/num_pwrlevels $K/idle_timer $K/force_clk_on"
echo "\$ 20 samples, 1 s apart: uptime cur_freq gpuclk gpu_busy_percentage dpms brightness"
for i in $(seq 20); do echo "$(cut -d" " -f1 /proc/uptime) $(cat $K/devfreq/cur_freq) $(cat $K/gpuclk) $(cat $K/gpu_busy_percentage | tr -d " ") $(cat /sys/class/drm/card0-DSI-1/dpms) $(cat /sys/class/backlight/panel0-backlight/brightness)"; sleep 1; done
echo
c "cat $K/devfreq/trans_stat"
' 60

echo "## 5. CPU"
phone '
echo "\$ per cpufreq policy: cpus governor cur min max cpuinfo_max"
for p in /sys/devices/system/cpu/cpufreq/policy*; do echo "$(basename $p) cpus=$(cat $p/related_cpus | tr " " ,) $(cat $p/scaling_governor) cur=$(cat $p/scaling_cur_freq) min=$(cat $p/scaling_min_freq) max=$(cat $p/scaling_max_freq) hwmax=$(cat $p/cpuinfo_max_freq)"; done
echo
echo "\$ nsenter -t 1 -m: /dev/cpuset groups: cpus, procs"
nsenter -t 1 -m -- sh -c "for d in /dev/cpuset/*/; do echo \$(basename \$d) \$(cat \$d/cpuset.cpus) \$(wc -l < \$d/cgroup.procs); done"
echo
c "nsenter -t 1 -m -- ls -F /dev/cpuctl | grep / | tr \"\\n\" \" \"; echo"
c "ls -d /sys/class/thermal/thermal_zone* | wc -l"
echo "\$ hottest 5 thermal zones (millidegrees C, type)"
for z in /sys/class/thermal/thermal_zone*; do echo "$(cat $z/temp 2>/dev/null) $(cat $z/type)"; done | sort -rn | head -5
echo
' 30

echo "## 6. Power at idle"
P='
B=/sys/class/power_supply/battery
echo "\$ 60 samples, 1 s apart, of $B/current_now (uA; positive = into the battery: on USB it reads the charge current) and the panel (dpms)"
for i in $(seq 60); do echo "$(cat /sys/class/drm/card0-DSI-1/dpms) $(cat $B/current_now)" >> /tmp/baseline-i; sleep 1; done
awk "{n[\$1]++; s[\$1]+=\$2; if (!(\$1 in lo) || \$2<lo[\$1]) lo[\$1]=\$2; if (\$2>hi[\$1]) hi[\$1]=\$2}
     END {for (k in n) printf \"screen %s: %d samples, mean %d mA, min %d mA, max %d mA\\n\", (k==\"On\" ? \"on\" : \"off\"), n[k], s[k]/n[k]/1000, lo[k]/1000, hi[k]/1000}" /tmp/baseline-i
rm -f /tmp/baseline-i
echo "status=$(cat $B/status) charge_type=$(cat $B/charge_type) usb_online=$(cat /sys/class/power_supply/usb/online) v=$(($(cat $B/voltage_now)/1000)) mV capacity=$(cat $B/capacity)% temp=$(cat $B/temp)"
c "cat /sys/power/suspend_stats/success /sys/power/suspend_stats/fail"
'
phone "echo '--- panel as found'; $P" 90
if [ $WAKE = 1 ]; then
    phone '[ "$(cat /sys/class/drm/card0-DSI-1/dpms)" = On ] && echo "panel already on" || { c "chroot /hmos-root /system/bin/power-shell wakeup"; sleep 2; }
c "cat /sys/class/drm/card0-DSI-1/dpms /sys/class/backlight/panel0-backlight/brightness"' 20
    phone "[ \"\$(cat /sys/class/drm/card0-DSI-1/dpms)\" = On ] || { echo '--- panel still off: no screen-on sample'; exit 0; }
echo '--- after power-shell wakeup'; $P" 90
fi

echo "## 7. Radios (state only)"
phone '
c "for r in /sys/class/remoteproc/*; do echo \$(cat \$r/name) \$(cat \$r/state); done"
c "ip -o link show wlan0 | cut -d\" \" -f2,3,9; cat /sys/class/net/wlan0/operstate"
c "dmesg | grep -c \"wlan: .*scan found\"; dmesg | grep \"wlan: .*scan found\" | tail -1 | grep -o \"scan found [0-9]* bss\""
c "ls /sys/class/bluetooth 2>&1"
c "grep -E \"bluetooth:\" /data/local/tmp/asteroids-boot.log | sed -E \"s/address [^)]*/address masked/\""
c "pidof bluetooth_service native_bt_hdi_publisher"
c "ls /sys/bus/iio/devices | tr \"\\n\" \" \"; echo; wc -c < /data/local/tmp/sensor-check.txt"
c "chroot /hmos-root /system/bin/param get bootevent.sheng_sensor_hdi.ready"
' 30

echo "## 8. Known gaps: the token checks"
phone '
c "chroot /hmos-root /system/bin/hidumper -ls 2>&1 | head -3"
sleep 1
c "chroot /hmos-root /system/bin/hilog -x 2>/dev/null | grep -E \"hidumper_service/DumperService: (HasDumpPermission|Request)#\" | tail -2 | cut -c19-"
c "chroot /hmos-root /system/bin/hilog -x 2>/dev/null | grep -E \"powermgr/(ATM|PowerUtils|PowerSuspend):\" | tail -3 | cut -c19-"
c "chroot /hmos-root /system/bin/hilog -x 2>/dev/null | grep -c \"PowerSuspend: WakeupDevice failed, System permission intercept\""
echo "\$ holding the screen on: what a token-carrying caller would use"
c "grep -A18 \"\\\"asteroids_dump\\\"\" /hmos-root/system/etc/init/asteroids-desktop.cfg | grep -E \"uid|apl|disabled|permission|ohos\" | tr -s \" \""
c "ls /data/local/tmp/asteroids-dump.sh 2>&1"
c "ls /data/app/el1/0/database/com.ohos.settingsdata/entry/rdb/ | tr \"\\n\" \" \"; echo"
c "ls /tmp/baseline-* /tmp/nf.txt 2>&1"
' 60
