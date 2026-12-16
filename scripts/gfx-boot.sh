#!/bin/bash
# Boot animation measurement: reboots the phone (HarmonyOS powerctrl, as ./port reboot), starts
# scripts/gfx-boot-phone.sh as soon as M1's link answers, and after the desktop is up collects into
# recordings/gfx/boot-<stamp>/: state.txt and captures (display state every 100 ms), dmesg (display driver lines and
# everything from the first 120 s), render_service's present timestamps ("composer fps"), bootanimation's hilog lines,
# the Vulkan adapter's log, asteroids-boot.log. Needs a go-ahead: it reboots the phone.
set -e
cd "$(dirname "$0")/.."
OUT=recordings/gfx/boot-$(date +%Y%m%d-%H%M%S); mkdir -p "$OUT"
S="python3 scripts/m0net.py"
$S put scripts/gfx-boot-phone.sh /data/asteroids/gfx-boot-phone.sh >/dev/null
$S sh "sync; chroot /hmos-root /system/bin/param set ohos.startup.powerctrl reboot" 8 || true
sleep 8
for i in $(seq 1 120); do
    if up=$($S sh "cut -d' ' -f1 /proc/uptime" 3 2>/dev/null) && [ "${up%.*}" -lt 200 ] 2>/dev/null; then break; fi
    sleep 0.5
done
$S sh "nohup /asteroids/bin/busybox sh /data/asteroids/gfx-boot-phone.sh >/dev/null 2>&1 &" 5 >/dev/null
echo "sampler started at uptime $up"
for i in $(seq 1 150); do sleep 2; [ "$($S sh 'cat /data/asteroids/gfxboot/done 2>/dev/null' 5)" = done ] && break; done
./port hsh 'hidumper -s RenderService -a "composer fps"' > "$OUT/present.txt" 120
$S sh "dmesg > /data/asteroids/gfxboot/dmesg.txt; cp /data/local/tmp/bootanimation-adapter.log /data/local/tmp/asteroids-boot.log /data/asteroids/gfxboot/; chroot /hmos-root /system/bin/hilog -x 2>/dev/null | grep -i -E 'bootanim|BootAnimation' > /data/asteroids/gfxboot/hilog-bootanimation.txt; cd /data/asteroids/gfxboot && tar -cf /data/asteroids/gfxboot.tar ." 60 >/dev/null
$S get /data/asteroids/gfxboot.tar "$OUT/b.tar" >/dev/null
tar -xf "$OUT/b.tar" -C "$OUT" && rm "$OUT/b.tar"
$S sh "rm -rf /data/asteroids/gfxboot /data/asteroids/gfxboot.tar" 10 >/dev/null
echo "$OUT"
