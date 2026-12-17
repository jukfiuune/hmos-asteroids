# HarmonyOS's scheduling cgroups, in the mount namespace its services run in (HarmonyOS init service asteroids_cgroups,
# once samgr is ready: bootevent.samgr.ready=true).
#
# init.sched.cfg mounts the cpu and cpuset hierarchies on /dev/cpuctl and /dev/cpuset in pre-init, then makes the
# groups resource_schedule_service moves processes into (top-app, foreground, background on cores 0-3...) in init.
# Those mounts stay behind in M1's mount namespace: init's own namespace (where resource_schedule_service and
# hilogd run) and the one most services run in (samgr, foundation, render_service) share the /dev tmpfs but have no
# cgroup mounts, so the init jobs made plain directories, every task stayed in the root group on all cores, and the
# scheduler's moves did nothing. This mounts both hierarchies in both namespaces, replays init.sched.cfg's
# mkdir/write/chown/chmod commands for them once (chown/chmod make the group files writable for the scheduler) (the mounts share one hierarchy), and restarts
# resource_schedule_service, which opens the group files when it starts.
# The commands run in samgr's namespace go by /system/bin: /asteroids isn't there.
TAG=cgroups
. /asteroids/boot/lib.sh
CFG=$HR/system/etc/init/init.sched.cfg
# init makes the group directories in its init stage; usually long done when samgr is ready.
until_ 300 [ -d /dev/cpuset/top-app ] || log "no /dev/cpuset/top-app yet"
[ -f $CFG ] || { log "no init.sched.cfg"; exit 0; }

# The commands for these two hierarchies, one per line ("mkdir /dev/cpuset/top-app", "write /dev/cpuset/top-app/cpuset.cpus
# 0-7", "chown system system /dev/cpuset/top-app/tasks", "chmod 0664 /dev/cpuset/top-app/tasks"). The path is a
# different argument per verb (chown and chmod put the owner or mode first); until 2026-12-17 a pattern that wanted
# the path right after the verb dropped every chown and chmod, so the group files stayed root-only and
# resource_schedule_service (uid ressched) could place no app. Each verb is counted below, so a class that drops out
# shows in the boot log. Paths under /dev/memcg, /dev/blkio and Huawei's own controllers are left alone on purpose.
grep -o '"\(mkdir\|write\|chown\|chmod\) [^"]*"' $CFG | tr -d '"' | awk '
    { p = ($1 == "chown") ? $4 : ($1 == "chmod") ? $3 : $2; all[$1]++ }
    p ~ /^\/dev\/cpu(set|ctl)(\/|$)/ { print; mine[$1]++ }
    END { for (v in all) printf "%s %d/%d ", v, mine[v], all[v] > "/tmp/cgroup-counts" }' > /tmp/cgroup-cmds
# init's namespace and the services' (samgr's).
S=$(ps -ef | grep "[ /]samgr$" | awk '{print $1}' | head -1)
nsenter -t 1 -m /system/bin/rm -rf /dev/cpuset /dev/cpuctl
for t in 1 $S; do
    for h in cpuset:/dev/cpuset cpu:/dev/cpuctl; do
        nsenter -t $t -m /system/bin/sh -c "PATH=/system/bin; grep -q ' ${h#*:} cgroup ' /proc/mounts ||
            { mkdir -p ${h#*:} && mount -t cgroup -o ${h%%:*} none ${h#*:}; }" || log "mount ${h#*:} in $t's namespace failed"
    done
done
n=0; failed=0; same=0; : > /tmp/cgroup-failed; rm -f /tmp/cgroup-unexpected
while read -r op a b c; do
    case $op in
    mkdir) nsenter -t 1 -m /system/bin/mkdir -p "$a" ;;
    write) nsenter -t 1 -m /system/bin/sh -c "PATH=/system/bin; echo '$b' > '$a'" 2>/dev/null ;;  # Kirin-only nodes just fail
    chown) nsenter -t 1 -m /system/bin/chown "$a:$b" "$c" 2>/dev/null ;;
    chmod) nsenter -t 1 -m /system/bin/chmod "$a" "$b" 2>/dev/null ;;
    esac || {
        # A refused write that left the wanted value (the root cpuset refuses even an identical value) is not a failure.
        if [ $op = write ] && [ "$(nsenter -t 1 -m /system/bin/cat "$a" 2>/dev/null)" = "$b" ]; then same=$((same + 1))
        else failed=$((failed + 1)); echo "$op $a $b $c" >> /tmp/cgroup-failed; fi; }
    n=$((n + 1))
done < /tmp/cgroup-cmds
# Failures by class. Expected: nodes only Huawei's kernel has (2026-12-17: cgroup_id 24, cpu.boost 28,
# cpu.timer_slack_* 39, cpu.top_task 2, load.smartio_group 1 = 94 of the 96 then counted; one more was a
# refused write whose value was already there). Anything else is listed in full: e.g. a
# cpuset.cpus value refused because a CPU was offline at that moment (key-background 0-4 stayed 0-3 on 2026-12-17).
classes=$(awk '{ p = ($1 == "chown") ? $4 : ($1 == "chmod") ? $3 : $2; n = p; sub(/.*\//, "", n)
    if (n ~ /^(cgroup_id|cpu\.boost|cpu\.timer_slack_.*|cpu\.top_task|load\.smartio_group)$/) { sub(/timer_slack_.*/, "timer_slack_*", n); c[n]++ }
    else print "UNEXPECTED: " $0 > "/tmp/cgroup-unexpected" }
    END { for (k in c) printf "%s %d ", k, c[k] }' /tmp/cgroup-failed)
[ -s /tmp/cgroup-unexpected ] && while read -r l; do log "$l"; done < /tmp/cgroup-unexpected
# Read back what the cpusets ended up with: a refused write leaves the group on other CPUs without saying so.
cpus=$(grep '^write /dev/cpuset/[^ ]*/cpuset.cpus ' /tmp/cgroup-cmds | while read -r op path want; do
    have=$(nsenter -t 1 -m /system/bin/cat "$path" 2>/dev/null)
    [ "$have" = "$want" ] || { g=${path%/cpuset.cpus}; echo "${g##*/} ${have:-?} (wanted $want)"; }
done | tr '\n' ';')
# Replayed/total per verb; failures are nodes this kernel lacks (cpu.boost, cpu.timer_slack_*, Kirin's devfreq).
log "init.sched.cfg: $n commands replayed for cpuset/cpuctl ($(cat /tmp/cgroup-counts)); $same refused but already set;" \
    "$failed failed:" \
    "expected (Huawei-only nodes) ${classes:-none}, unexpected $(wc -l < /tmp/cgroup-unexpected 2>/dev/null || echo 0);" \
    "$(nsenter -t 1 -m /system/bin/find /dev/cpuset -mindepth 1 -maxdepth 1 -type d | wc -l) cpuset groups;" \
    "top-app tasks owner $(nsenter -t 1 -m /system/bin/stat -c %U /dev/cpuset/top-app/tasks)"
[ -n "$cpus" ] && log "UNEXPECTED: cpuset.cpus not as written: $cpus"
# The scheduler opened the old plain files at start: a new one opens the groups (init restarts it).
p=$(ps -ef | grep "[r]esource_schedule_service" | awk '{print $1}' | head -1)
# svc/service-watch.sh logs this restart as expected, not as a crash.
[ -n "$p" ] && : > /dev/asteroids-expect-restart.resource_schedule_service && kill $p && log "resource_schedule_service restarted"
