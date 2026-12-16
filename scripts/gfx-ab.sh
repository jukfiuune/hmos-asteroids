#!/bin/bash
# Runtime placement experiments for render_service (nothing persists: a reboot undoes each, and each is undone at
# the end of its run anyway). For each config: apply, scripts/gfx-measure.sh RUNS GESTURES..., restore.
#   scripts/gfx-ab.sh <config> [runs] [gestures...]     (default 5 runs; page cc folder app recents search)
# Configs:
#   base        nothing changed
#   uclamp50    uclamp.min 512 (of 1024) on render_service's main thread and every RSUniRenderThread
#   uclamp25    the same at 256
#   cpuset      cpuset graphic-high (render_service's group, init.sched.cfg: 0-7) set to 4-7 (gold + prime)
#   pipeline    WALT's per-task pipeline flag (/proc/sys/walt/sched_pipeline "<tid> 1") on the same threads
#   lowlat      WALT's per-task low-latency flag (/proc/sys/walt/sched_low_latency "<tid> 1") on the same threads
#   rtclamp     /proc/sys/kernel/sched_util_clamp_min_rt_default 1024 (kernel default; stock Android and we set 0)
# uclamp needs /data/local/tmp/uclamp (common/stress/uclamp.c, built static like tap).
set -e
cd "$(dirname "$0")/.."
C=$1; N=${2:-5}; shift; shift || true
G=${*:-page cc folder app recents search}
S="python3 scripts/m0net.py"
RS_THREADS='P=$(pidof render_service); for t in /proc/$P/task/*; do case $(cat $t/comm) in RSUniRender*|render_service) [ "$(cut -d" " -f41 $t/stat)" = 1 ] && basename $t;; esac; done'
NS="nsenter -t 1 -m --"
case $C in
base)     apply=:; restore=: ;;
uclamp50) apply="for t in \$($RS_THREADS); do /data/local/tmp/uclamp \$t 512; done"
          restore="for t in \$($RS_THREADS); do /data/local/tmp/uclamp \$t 0; done" ;;
uclamp25) apply="for t in \$($RS_THREADS); do /data/local/tmp/uclamp \$t 256; done"
          restore="for t in \$($RS_THREADS); do /data/local/tmp/uclamp \$t 0; done" ;;
cpuset)   apply="$NS /system/bin/sh -c 'echo 4-7 > /dev/cpuset/graphic-high/cpuset.cpus'"
          restore="$NS /system/bin/sh -c 'echo 0-7 > /dev/cpuset/graphic-high/cpuset.cpus'" ;;
pipeline) apply="for t in \$($RS_THREADS); do echo \"\$t 1\" > /proc/sys/walt/sched_pipeline; done"
          restore="for t in \$($RS_THREADS); do echo \"\$t 0\" > /proc/sys/walt/sched_pipeline; done" ;;
lowlat)   apply="for t in \$($RS_THREADS); do echo \"\$t 1\" > /proc/sys/walt/sched_low_latency; done"
          restore="for t in \$($RS_THREADS); do echo \"\$t 0\" > /proc/sys/walt/sched_low_latency; done" ;;
rtclamp)  apply="echo 1024 > /proc/sys/kernel/sched_util_clamp_min_rt_default"
          restore="echo 0 > /proc/sys/kernel/sched_util_clamp_min_rt_default" ;;
*) echo "unknown config $C" >&2; exit 2 ;;
esac
$S sh "$apply" 20
echo "applied $C: $($S sh "$RS_THREADS | while read t; do /data/local/tmp/uclamp \$t 2>/dev/null; done; $NS cat /dev/cpuset/graphic-high/cpuset.cpus; cat /proc/sys/kernel/sched_util_clamp_min_rt_default" 20 | tr '\n' ' ')"
trap '$S sh "$restore" 20; echo "restored $C"' EXIT
out=$(./scripts/gfx-measure.sh "$N" $G | tail -1)
echo "$C" > "$out/config"
echo "$out"
