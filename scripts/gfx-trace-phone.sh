#!/asteroids/bin/busybox sh
# On the phone (M1's shell, outside HarmonyOS), detached: one transition repeated RUNS times on the home screen, with
# a raw ftrace and counters, into /data/asteroids/gfx/<gesture>/. Driven by scripts/gfx-measure.sh on the laptop.
#   gfx-trace-phone.sh <gesture> [runs]
# Gestures (all start and end on the home screen, on the page with the "Top Apps" folder):
#   page     page slide to the right and back (control: no blur change)
#   cc       Control Center: swipe down from the top right, swipe up to close (blur radius animates)
#   folder   open the "Top Apps" folder, back gesture to close (blur animates)
#   app      open Phone from the dock, swipe up from the bottom edge to go home (app open/close animations)
#   recents  swipe up from the bottom edge and hold (recents), swipe up from the bottom again to go home
#   settings in Settings (opened from the clock page before the trace), into "Sounds & vibration" and back gesture out
#   search   swipe down in the middle of the home screen (global search), two home swipes to close (the first may only drop the keyboard)
# Trace: render_service/ArkUI trace points (graphic|ace tags via trace_marker), sched_switch, KGSL submissions and
# retirements (GPU start/retire timestamps), GPU frequency and power level, drm vblank events, SDE markers.
# Clock samples (clocks.txt, every 50 ms): uptime GPU-Hz busy% policy0/4/7-kHz usb-uA usb-uV battery-uA battery-uV.
# Counters before/after: GPU trans_stat, per-thread CPU time of render_service, composer_host and SceneBoard.
# Leaves ftrace as it found it (tracing_on, buffer size, no events enabled).
G=$1; N=${2:-5}
O=/data/asteroids/gfx/$G
T=/sys/kernel/debug/tracing
X=/asteroids/bin/tap
K=/sys/class/kgsl/kgsl-3d0
U=/sys/class/power_supply/usb; Y=/sys/class/power_supply/battery   # power: USB in, battery (+ = charging)
P() { chroot /hmos-root /system/bin/param set "$@" >/dev/null; }
mkdir -p $O; rm -f $O/*
was_on=$(cat $T/tracing_on); was_kb=$(cat $T/buffer_size_kb)

threads() {  # pid comm tid thread-comm utime stime (ticks) for the three processes
    for n in render_service composer_host com.ohos.sceneboard; do
        p=$(pidof $n) || continue
        for t in /proc/$p/task/*; do
            echo "$n $(basename $t) $(cut -d' ' -f14,15 $t/stat 2>/dev/null) $(tr ' ' _ < $t/comm)"
        done
    done
}
snap() {  # $1 = before|after
    cat $K/devfreq/trans_stat > $O/trans_stat.$1
    threads > $O/threads.$1
    cat /proc/stat | head -9 > $O/procstat.$1
    cut -d' ' -f1 /proc/uptime > $O/uptime.$1
    # boottime - monotonic (they differ after a suspend): render_service's present timestamps are monotonic.
    awk -v u=$(cut -d' ' -f1 /proc/uptime) '/now at/ {printf "%.3f\n", u - $3 / 1e9; exit}' /proc/timer_list > $O/clock_offset
}

one() {
    case $G in
    page)    $X swipe 900 1200 150 1200 200; sleep 1.2; $X swipe 150 1200 900 1200 200; sleep 1.2 ;;
    cc)      $X swipe 960 15 960 1300 200; sleep 1.5; $X swipe 540 2300 540 900 200; sleep 1.5 ;;
    folder)  $X 930 960 60; sleep 1.5; $X swipe 2 1200 400 1200 150; sleep 1.5 ;;
    app)     $X 162 2295 60; sleep 2; $X swipe 540 2388 540 1500 150; sleep 2 ;;
    recents) $X swipe 540 2388 540 1600 600; sleep 1.5; $X swipe 540 2388 540 1200 150; sleep 1.5 ;;
    settings) $X 405 1874 60; sleep 1.5; $X swipe 2 1200 400 1200 150; sleep 1.5 ;;
    search)  $X swipe 540 800 540 1500 200; sleep 1.5; $X swipe 540 2388 540 1200 150; sleep 1; $X swipe 540 2388 540 1200 150; sleep 1.5 ;;
    *) echo "unknown gesture $G" > $O/error; exit 1 ;;
    esac
}

sh /asteroids/boot/wake.sh >/dev/null 2>&1
# Start from the same place every time (a home swipe alone keeps the current page): home swipe, four swipes to the
# right end on the leftmost screen (the services/news feed left of the clock page) from any page, two to the left
# reach the page with the "Top Apps" folder. settings: one more to the right (clock page) and open Settings there.
$X swipe 540 2388 540 1200 150; sleep 1.5
for i in 1 2 3 4; do $X swipe 150 1200 900 1200 200; sleep 1.2; done
$X swipe 900 1200 150 1200 200; sleep 1.2; $X swipe 900 1200 150 1200 200; sleep 1.5
if [ "$G" = settings ]; then $X swipe 150 1200 900 1200 200; sleep 1.5; $X 929 1782 60; sleep 3; fi
echo 0 > $T/tracing_on; echo > $T/trace
echo 16384 > $T/buffer_size_kb
echo 0 > $T/events/enable
for e in sched/sched_switch kgsl/adreno_cmdbatch_retired kgsl/adreno_cmdbatch_submitted kgsl/kgsl_gpu_frequency \
         kgsl/kgsl_pwrlevel drm/drm_vblank_event sde/tracing_mark_write; do
    echo 1 > $T/events/$e/enable
done
P debug.hitrace.tags.enableflags 824633720832   # graphic (bit 38) | ace (bit 39)
sleep 1
( while [ ! -f $O/stop ]; do
    echo "$(cut -d' ' -f1 /proc/uptime) $(cat $K/devfreq/cur_freq) $(cat $K/gpu_busy_percentage | tr -d ' %') $(cat /sys/devices/system/cpu/cpufreq/policy*/scaling_cur_freq | tr '\n' ' ')$(cat $U/current_now $U/voltage_now $Y/current_now $Y/voltage_now | tr '\n' ' ')" >> $O/clocks.txt
    sleep 0.05
  done ) &
snap before
echo 1 > $T/tracing_on
i=0; while [ $i -lt $N ]; do echo "run $((i + 1)) $(cut -d' ' -f1 /proc/uptime)" >> $O/runs.txt; one; i=$((i + 1)); done
echo "end $(cut -d' ' -f1 /proc/uptime)" >> $O/runs.txt
echo 0 > $T/tracing_on
snap after
[ "$G" = settings ] && $X swipe 540 2388 540 1200 150
touch $O/stop
P debug.hitrace.tags.enableflags 0
cat $T/trace > $O/trace.txt
echo 0 > $T/events/enable
echo > $T/trace
echo $was_kb > $T/buffer_size_kb; echo $was_on > $T/tracing_on
echo done > $O/done
