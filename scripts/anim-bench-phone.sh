#!/asteroids/bin/busybox sh
# On the phone (M1's shell, outside HarmonyOS), detached: the animation benchmark's phone side. Driven by
# scripts/anim-bench.sh on the laptop; results in /data/asteroids/anim/<gesture>/.
#   anim-bench-phone.sh <gesture> <runs> [trace]
# Every gesture starts and ends on the home screen, on the page with the "Top Apps" folder (settings and scroll: in
# Settings). Each touch is logged (touches.txt: run label uptime, and a "anim:touch" trace marker) so the laptop can
# cut render_service's present timestamps into one animation per touch.
#   app      open Phone from the dock (app-open), home swipe (app-home)
#   recents  swipe up and hold (recents-open), swipe up again (recents-home)
#   cc       Control Center pull-down from the top right (cc-open), swipe up from the bottom (cc-close)
#   shade    notification shade pull-down from the top left (shade-open), swipe up from the bottom (shade-close)
#   folder   open the "Top Apps" folder (folder-open), back gesture (folder-close)
#   page     page slide right and back (page-right, page-left): no blur change, the control
#   scroll   in Settings' main list: fling up (scroll-up), fling down (scroll-down)
#   settings in Settings: into "Sounds & vibration" (settings-in), back gesture (settings-out)
#   lock     power key (lock-off), power key (lock-wake: the lock screen comes back), swipe up (unlock: to the desktop)
#   appfast  Phone, Messages, Browser from the dock, each opened and sent home after 0.6 s (fastopen-N, fasthome-N)
# Per run: render_service's present timestamps (hidumper "composer fps", cleared before the run, so the ~380-record
# ring never overflows) in present.<run>. For the whole gesture: clocks.txt every 50 ms (uptime GPU-Hz busy%
# policy0/4/7-kHz usb-uA usb-uV battery-uA battery-uV), thermal.txt per run (uptime shell soc gpu battery mC,
# brightness cap state, charge cap mA, last thermal level change), GPU trans_stat and CPU time_in_state before/after.
# With "trace": a raw ftrace (graphic|ace trace points, sched_switch, KGSL submissions/retirements, GPU frequency,
# vblank, SDE markers), gzipped. Leaves ftrace as it found it.
G=$1; N=${2:-5}; TR=$3
O=/data/asteroids/anim/$G
T=/sys/kernel/debug/tracing
X=/asteroids/bin/tap
K=/sys/class/kgsl/kgsl-3d0
U=/sys/class/power_supply/usb; Y=/sys/class/power_supply/battery
H=/hmos-root/data/local/tmp
P() { chroot /hmos-root /system/bin/param set "$@" >/dev/null; }
mkdir -p $O; rm -f $O/*
was_on=$(cat $T/tracing_on); was_kb=$(cat $T/buffer_size_kb)

hsh() {  # $1 = command, output to $2: the asteroids_hsh service (as ./port hsh does), which has an access token
    rm -f $H/asteroids-hsh.txt
    printf '%s\necho "__hsh_rc=$?"\n' "$1" > $H/asteroids-hsh.sh
    chroot /hmos-root /system/bin/begetctl start_service asteroids_hsh >/dev/null 2>&1
    i=0; while [ $i -lt 100 ]; do
        grep -q "__hsh_rc=" $H/asteroids-hsh.txt 2>/dev/null && break
        sleep 0.2; i=$((i + 1))
    done
    # Output only to a regular file: busybox cp deletes a destination that is not one, so `cp x /dev/null` replaced
    # /dev/null with a regular file at every gesture run (gaps F10).
    [ -n "$2" ] && cp $H/asteroids-hsh.txt $2 2>/dev/null
}
zone() { for z in /sys/class/thermal/thermal_zone*; do [ "$(cat $z/type)" = "$1" ] && { echo $z/temp; return; }; done; echo /dev/null; }
ZS=$(zone board_ntc); ZC=$(zone cpuss-0); ZG=$(zone gpuss-0); ZB=$(zone battery)
thermal() {
    l=$(grep "thermal: .* level [0-9]* -> " $H/asteroids-boot.log 2>/dev/null | tail -1 | sed 's/.* -> //')
    echo "$(cut -d' ' -f1 /proc/uptime) $(cat $ZS) $(cat $ZC) $(cat $ZG) $(cat $ZB) $(cat /dev/asteroids-thermal/brightness 2>/dev/null) $(cat /dev/asteroids-thermal/charge 2>/dev/null) ${l:-none}" >> $O/thermal.txt
}
snap() {  # $1 = before|after
    cat $K/devfreq/trans_stat > $O/trans_stat.$1
    for p in /sys/devices/system/cpu/cpufreq/policy*; do sed "s,^,${p##*/} ," $p/stats/time_in_state; done > $O/time_in_state.$1
    cut -d' ' -f1 /proc/uptime > $O/uptime.$1
    # boottime - monotonic (they differ after a suspend): render_service's present timestamps are monotonic.
    awk -v u=$(cut -d' ' -f1 /proc/uptime) '/now at/ {printf "%.3f\n", u - $3 / 1e9; exit}' /proc/timer_list > $O/clock_offset
}
touch_() {  # $1 = animation label: logged just before the touch is injected
    echo "$R $1 $(cut -d' ' -f1 /proc/uptime)" >> $O/touches.txt
    echo "anim:touch $1" > $T/trace_marker 2>/dev/null
}
one() {
    case $G in
    app)     touch_ app-open; $X 162 2295 60; sleep 2; touch_ app-home; $X swipe 540 2388 540 1500 150; sleep 2 ;;
    recents) touch_ recents-open; $X swipe 540 2388 540 1600 600; sleep 1.5; touch_ recents-home; $X swipe 540 2388 540 1200 150; sleep 1.5 ;;
    cc)      touch_ cc-open; $X swipe 960 15 960 1300 200; sleep 1.5; touch_ cc-close; $X swipe 540 2300 540 900 200; sleep 1.5 ;;
    shade)   touch_ shade-open; $X swipe 150 15 150 1300 200; sleep 1.5; touch_ shade-close; $X swipe 540 2300 540 900 200; sleep 1.5 ;;
    folder)  touch_ folder-open; $X 930 960 60; sleep 1.5; touch_ folder-close; $X swipe 2 1200 400 1200 150; sleep 1.5 ;;
    page)    touch_ page-right; $X swipe 900 1200 150 1200 200; sleep 1.2; touch_ page-left; $X swipe 150 1200 900 1200 200; sleep 1.2 ;;
    scroll)  touch_ scroll-up; $X swipe 540 1900 540 700 120; sleep 2; touch_ scroll-down; $X swipe 540 700 540 1900 120; sleep 2 ;;
    lock)    touch_ lock-off; $X key 116 80; sleep 2; touch_ lock-wake; $X key 116 80; sleep 1.2
             touch_ unlock; $X swipe 540 2000 540 600 200; sleep 2 ;;
    appfast) for a in 150 410 670; do touch_ fastopen-$a; $X $a 2210 60; sleep 0.6
                 touch_ fasthome-$a; $X swipe 540 2388 540 1500 150; sleep 0.6; done; sleep 1.5 ;;
    settings) touch_ settings-in; $X 405 1874 60; sleep 1.5; touch_ settings-out; $X swipe 2 1200 400 1200 150; sleep 1.5 ;;
    *) echo "unknown gesture $G" > $O/error; echo done > $O/done; exit 1 ;;
    esac
}

sh /asteroids/boot/wake.sh >/dev/null 2>&1
# Start from the same place every time (a home swipe alone keeps the current page): home swipe, four swipes to the
# right end on the leftmost screen from any page, two to the left reach the page with the "Top Apps" folder.
# settings/scroll: one more to the right (clock page) and open Settings there.
$X swipe 540 2388 540 1200 150; sleep 1.5
for i in 1 2 3 4; do $X swipe 150 1200 900 1200 200; sleep 1.2; done
$X swipe 900 1200 150 1200 200; sleep 1.2; $X swipe 900 1200 150 1200 200; sleep 1.5
case $G in settings|scroll) $X swipe 150 1200 900 1200 200; sleep 1.5; $X 929 1782 60; sleep 3 ;; esac
echo 0 > $T/tracing_on; echo > $T/trace
if [ "$TR" = trace ]; then
    echo 16384 > $T/buffer_size_kb
    echo 0 > $T/events/enable
    for e in sched/sched_switch kgsl/adreno_cmdbatch_retired kgsl/adreno_cmdbatch_submitted kgsl/kgsl_gpu_frequency \
             kgsl/kgsl_pwrlevel drm/drm_vblank_event sde/tracing_mark_write; do
        echo 1 > $T/events/$e/enable
    done
    P debug.hitrace.tags.enableflags 824633720832   # graphic (bit 38) | ace (bit 39)
    sleep 1
fi
( while [ ! -f $O/stop ]; do
    echo "$(cut -d' ' -f1 /proc/uptime) $(cat $K/devfreq/cur_freq) $(cat $K/gpu_busy_percentage | tr -d ' %') $(cat /sys/devices/system/cpu/cpufreq/policy*/scaling_cur_freq | tr '\n' ' ')$(cat $U/current_now $U/voltage_now $Y/current_now $Y/voltage_now | tr '\n' ' ')" >> $O/clocks.txt
    sleep 0.05
  done ) &
snap before
[ "$TR" = trace ] && echo 1 > $T/tracing_on
R=1; while [ $R -le $N ]; do
    thermal
    hsh 'hidumper -s RenderService -a "composer fpsClear"'
    sleep 0.5
    echo "run $R $(cut -d' ' -f1 /proc/uptime)" >> $O/runs.txt
    one
    echo "endrun $R $(cut -d' ' -f1 /proc/uptime)" >> $O/runs.txt
    hsh 'hidumper -s RenderService -a "composer fps"' $O/present.$R
    R=$((R + 1))
done
thermal
echo 0 > $T/tracing_on
snap after
case $G in settings|scroll) $X swipe 540 2388 540 1200 150 ;; esac
touch $O/stop
if [ "$TR" = trace ]; then
    P debug.hitrace.tags.enableflags 0
    cat $T/trace | gzip > $O/trace.txt.gz
    echo 0 > $T/events/enable
fi
echo > $T/trace
echo $was_kb > $T/buffer_size_kb; echo $was_on > $T/tracing_on
echo done > $O/done
