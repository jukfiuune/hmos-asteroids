#!/asteroids/bin/busybox sh
# On the phone, detached: gesture-start latency. Each run writes "gfx:touch <gesture> <n>" into trace_marker right
# before the injected touch (same clock as the trace), then the gesture, then closes it and waits 2.5 s so every start
# begins from idle (panel back at its idle refresh rate). Small trace: graphic|ace trace points, sched_switch only for
# render_service, SceneBoard and the composer, SDE commit markers, KGSL retirements; plus dmesg's DSI mode sets.
# Output /data/asteroids/gfxstart/<gesture>.trace.gz and <gesture>.modes; ftrace left as found.
#   gfx-start-phone.sh <cc|app|folder> [runs]
G=$1; N=${2:-5}
O=/data/asteroids/gfxstart
T=/sys/kernel/debug/tracing
X=/asteroids/bin/tap
P() { chroot /hmos-root /system/bin/param set "$@" >/dev/null; }
mkdir -p $O; rm -f $O/$G.*
was_on=$(cat $T/tracing_on); was_kb=$(cat $T/buffer_size_kb)
sh /asteroids/boot/wake.sh >/dev/null 2>&1
# Home, leftmost screen, two pages left: the page with the "Top Apps" folder (scripts/gfx-trace-phone.sh).
$X swipe 540 2388 540 1200 150; sleep 1.5
for i in 1 2 3 4; do $X swipe 150 1200 900 1200 200; sleep 1.2; done
$X swipe 900 1200 150 1200 200; sleep 1.2; $X swipe 900 1200 150 1200 200; sleep 3
echo 0 > $T/tracing_on; echo > $T/trace; echo 8192 > $T/buffer_size_kb; echo 0 > $T/events/enable
echo 'prev_comm ~ "RSUni*" || next_comm ~ "RSUni*" || prev_comm == "render_service" || next_comm == "render_service" || prev_comm == "ohos.sceneboard" || next_comm == "ohos.sceneboard" || prev_comm ~ "OS_IPC_*" || next_comm ~ "OS_IPC_*"' \
    > $T/events/sched/sched_switch/filter
for e in sched/sched_switch sde/tracing_mark_write kgsl/adreno_cmdbatch_retired; do echo 1 > $T/events/$e/enable; done
P debug.hitrace.tags.enableflags 824633720832
sleep 1
d0=$(dmesg | tail -1 | cut -d']' -f1 | tr -d '[ ')
echo 1 > $T/tracing_on
i=1; while [ $i -le $N ]; do
    echo "gfx:touch $G $i" > $T/trace_marker
    case $G in
    cc)     $X swipe 960 15 960 1300 200; sleep 1.5; $X swipe 540 2300 540 900 200 ;;
    app)    $X 162 2295 60; sleep 2; $X swipe 540 2388 540 1500 150 ;;
    folder) $X 930 960 60; sleep 1.5; $X swipe 2 1200 400 1200 150 ;;
    esac
    sleep 3.5; i=$((i + 1))
done
echo 0 > $T/tracing_on
P debug.hitrace.tags.enableflags 0
echo 0 > $T/events/enable; echo 0 > $T/events/sched/sched_switch/filter
dmesg | awk -v d=$d0 '{t=$0; sub(/^\[ */,"",t); sub(/\].*/,"",t); if (t+0 > d+0) print}' | grep -E 'dsi_display_set_mode|send_refreshrate' > $O/$G.modes
cat $T/trace | gzip > $O/$G.trace.gz
echo > $T/trace; echo $was_kb > $T/buffer_size_kb; echo $was_on > $T/tracing_on
echo done > $O/$G.done
