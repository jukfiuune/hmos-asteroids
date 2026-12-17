#!/asteroids/bin/busybox sh
# On the phone (M1's shell): switches the cgroup placement state at runtime, for A/B runs (nothing persists; boot
# recreates the groups as cgroups.sh leaves them). Restarts resource_schedule_service (as cgroups.sh does at boot)
# so it reopens the group files.
#   gfx-cgroup-cfg.sh base           group files root-only as cgroups.sh leaves them (resource_schedule_service's writes
#                                    fail), processes it had placed moved back to the root groups, uclamp.min 0
#   gfx-cgroup-cfg.sh placement      init.sched.cfg's chown/chmod lines applied (what cgroups.sh skips), uclamp.min 0
#   gfx-cgroup-cfg.sh floor <pct>    placement + cpu.uclamp.min <pct> on cpuctl graphic, foreground-app and top-app
#                                    (SceneBoard is in graphic, the focused app in foreground-app)
# Needs /data/asteroids/cgroup-perms-before.txt ("user:group mode path" under /dev, taken before the first change).
M=$1; F=${2:-0}
NS="nsenter -t 1 -m --"
CFG=/hmos-root/system/etc/init/init.sched.cfg
B=/data/asteroids/cgroup-perms-before.txt
uclamp() { for g in graphic foreground-app top-app; do $NS /system/bin/sh -c "echo $1 > /dev/cpuctl/$g/cpu.uclamp.min"; done; }
case $M in
base)
    uclamp 0
    while read -r own mode path; do $NS /system/bin/chown $own /dev/$path; $NS /system/bin/chmod $mode /dev/$path; done < $B
    sb=$(pidof com.ohos.sceneboard)
    for h in cpuset cpuctl; do
        for g in top-app background foreground-app; do
            for p in $($NS cat /dev/$h/$g/cgroup.procs); do $NS /system/bin/sh -c "echo $p > /dev/$h/cgroup.procs" 2>/dev/null; done
        done
        $NS /system/bin/sh -c "echo $sb > /dev/$h/cgroup.procs"
    done ;;
placement|floor)
    grep -o '"\(chown\|chmod\) [^"]*/dev/cpu\(set\|ctl\)[^"]*"' $CFG | tr -d '"' | while read -r op a b c; do
        case $op in chown) $NS /system/bin/chown "$a:$b" "$c" 2>/dev/null ;; chmod) $NS /system/bin/chmod "$a" "$b" 2>/dev/null ;; esac
    done
    if [ $M = floor ]; then uclamp $F; else uclamp 0; fi ;;
*) echo "usage: gfx-cgroup-cfg.sh base|placement|floor <pct>"; exit 2 ;;
esac
P=$(pidof resource_schedule_service); kill $P
for i in $(seq 1 20); do sleep 1; N=$(pidof resource_schedule_service); [ -n "$N" ] && [ "$N" != "$P" ] && break; done
sleep 3
echo "$M $F: rss $P -> $N; top-app tasks owner $($NS stat -c %U /dev/cpuset/top-app/tasks); uclamp.min graphic $($NS cat /dev/cpuctl/graphic/cpu.uclamp.min)"
