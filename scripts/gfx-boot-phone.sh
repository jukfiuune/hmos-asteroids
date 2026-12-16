#!/asteroids/bin/busybox sh
# On the phone (M1's shell), started by scripts/gfx-boot.sh as soon as M1's link is up after a reboot: until
# SceneBoard has run for 20 s (or 120 s of uptime), every 100 ms one line of display state into
# /data/asteroids/gfxboot/state.txt:
#   uptime bootanimation-pid sceneboard-pid render_service-pid brightness bl_power plane-attached crtc-active fb-id
# and a quarter-size panel capture every 0.5 s into /data/asteroids/gfxboot/cNNN.ppm (with .time = uptime).
O=/data/asteroids/gfxboot
B=/sys/class/backlight/panel0-backlight
S=/sys/kernel/debug/dri/0/state
mkdir -p $O; rm -f $O/*
n=0; scene_since=
while :; do
    up=$(cut -d' ' -f1 /proc/uptime)
    ba=$(pidof bootanimation); sb=$(pidof com.ohos.sceneboard); rs=$(pidof render_service)
    pl=$(grep -A1 '^plane\[' $S 2>/dev/null | grep -q 'crtc=crtc' && echo 1 || echo 0)
    ca=$(grep -A2 '^crtc\[' $S 2>/dev/null | grep -m1 -o 'active=[01]' | cut -d= -f2)
    fb=$(grep -A3 '^plane\[' $S 2>/dev/null | grep -m1 -o 'fb=[0-9]*' | cut -d= -f2)
    echo "$up ${ba:--} ${sb:--} ${rs:--} $(cat $B/brightness) $(cat $B/bl_power) $pl ${ca:--} ${fb:--}" >> $O/state.txt
    if [ $((n % 5)) = 0 ] && [ -x /hmos-root/system/bin/capture_scanout ]; then
        f=$O/c$(printf %03d $((n / 5))).ppm
        chroot /hmos-root /system/bin/capture_scanout $f 4 >/dev/null 2>&1 && echo $up > $f.time
    fi
    n=$((n + 1))
    if [ -n "$sb" ] && [ -z "$scene_since" ]; then scene_since=${up%.*}; fi
    [ -n "$scene_since" ] && [ $((${up%.*} - scene_since)) -ge 20 ] && break
    [ ${up%.*} -ge 120 ] && break
    sleep 0.1
done
echo done > $O/done
