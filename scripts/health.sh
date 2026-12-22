#!/bin/bash
# One look at whether the phone's pieces are up (from the laptop, phone on USB): scripts/health.sh
#   - the remote processors (ADSP, modem, Wi-Fi, CDSP: off unless a camera is open) and the Android-side helpers (lib.sh's respawn restarts them:
#     their exits since boot are counted from the boot log)
#   - HarmonyOS's services for audio, Bluetooth, sensors, vibration and the camera; accessibility and the folders of gaps H2 pass 2
#   - audio: the PAL server's failed writes and the VDI's lost links and recoveries
#   - boot completed (set by init itself) and any boot event still missing, the display-wake fallback
#   - native crashes since boot, and anything a test left running (the camera test root)
#   - the AI PQ scaler kept from loading (no OpenCL; gaps A12)
#   - screen recording: the encoder's RGBA input and libyuv in place (gaps L17)
#   - cellular: asteroids_atd's QMI registrations, SIM, registration and modem-state (scripts/cellular-check.sh)
#   - user storage: /mnt/data, init_main_user, per-user folders, media FUSE, Docs at both sandbox sources (scripts/storage-check.sh)
#   - the app freezer: kstate and its two clients, lowpower_manager's channel, apps killed while frozen at launch (scripts/freezer-check.sh)
#   - thermal: zones, HDI, policy active, actuators linked and writable, mismatches, the shutdown test switch, last action
#   - the keyboard: Celia running, its HAP (donor or bound copy), enabled languages and their dictionaries, IME crash logs
#   - auto-rotate and auto-brightness: msdp after the motion HDI, the light sensor seen, the declared sensor list (L20, L21)
#   - display: the composer's scanout route, queued commits and direct-scanout failures (hilog)
#   - the GPU shader cache: Turnip's pipeline disk cache set for render_service and filled
#   - SocPerf: the moved ext boosts and power-mode limits bound, clusters not capped below their tops
#   - mounts: the mount table under 3000 entries (gaps F9); /dev/null a character device (gaps F10)
#   - UBWC: the scan-out buffer compressed, no fallback marker (gaps L15)
#   - the Android container staged on /data and prepared this boot (gaps Q1, ./port anco-stage)
#   - the Android container build identity: the guest reports the configured fingerprint (gaps Q8)
#   - the Android container properties all plain ASCII (gaps Q13)
#   - Huawei customisation: devmodel/vendorcountry taken, region layer listed, our model and corner radius kept, a
#     default theme activated, none of the region's nine apps installed from its packages (gaps A9, A11)
#   - the build flavor of asteroids.img (dev or user) and M1's
#   - trusted_ring_service out on purpose, dcm_service's expected timeout, huks_service never waiting it out (gaps H8)
#   - USB: usbguard running and the debug functions bound, the file-transfer HDIs registered, dropped or failed gadget changes (gaps I7, I10-I12)
# Each line starts with ok or a "!" for something to look at.
cd "$(dirname "$0")/.."
python3 scripts/m0net.py sh '
export PATH=/asteroids/bin
T=/data/local/tmp
ok() { echo "ok  $*"; }
bad() { echo "!   $*"; }
check() { if [ -n "$2" ]; then ok "$1: $2"; else bad "$1: not running"; fi; }
echo "up $(cut -d. -f1 /proc/uptime) s, battery $(cat /sys/class/power_supply/battery/capacity)%"
# The build flavor (build/flavor.py): asteroids.img is dev while the asteroids_hsh config exists; const.debuggable.
# M1 is dev whenever this runs: a user init_boot has no shell to run it from.
[ -e /asteroids/init/asteroids-dev.cfg ] && f=dev || f=user
ok "flavor: asteroids.img $f, const.debuggable=$(chroot /hmos-root /system/bin/param get const.debuggable 2>/dev/null | tr -d "[:space:]"), M1 dev"
for r in /sys/class/remoteproc/*; do
    n=$(sed "s/.*remoteproc-//" $r/name); s=$(cat $r/state)
    case $n:$s in cdsp:offline|*:running) ok "$n $s";; *) bad "$n $s";; esac
done
# Helpers in the Android root, by the library each preloads (or its command line).
pre() {
    for x in $(pgrep -f linker64); do
        tr "\0" "\n" < /proc/$x/environ 2>/dev/null | grep -q "^LD_PRELOAD=.*$1" && echo $x
    done | head -1
}
check "PAL server (audio)" "$(pre libsheng_pal_server)"
check "audioadsprpcd" "$(pgrep -f "audioadsprpcd audiopd" | head -1)"
check "Bluetooth bridge" "$(pre libsheng_bt_bridge)"
check "sscrpcd (sensors)" "$(pgrep -f "sscrpcd sensorspd" | head -1)"
check "RichTap (vibration)" "$(pre libasteroids_richtap)"
check "camserver (camera)" "$(pre libcamserver)"
for s in audio_server native_audio_hdi_publisher bluetooth_service native_bt_hdi_publisher sensors \
        native_vibrator_hdi_publisher camera_host; do
    check "$s" "$(pidof $s | cut -d" " -f1)"
done
# Donor configs added in gaps H2 pass 2 (docs/framework.md): accessibility (SA 801) and the folders the jobs-only ones make.
check "accessibility (SA 801)" "$(pidof accessibility | cut -d" " -f1)"
m=
for d in service/el1/public/screenlock service/el1/public/barrierfree app/el1/public/aot_compiler/ark_cache \
        app/el1/0/aot_compiler/ark_profile service/el1/public/eth service/el1/public/vpn \
        service/el0/public/for-all-app/musl_namespace_config service/el1/public/companiondeviceauth; do
    [ -d /hmos-root/data/$d ] || m="$m $d"
done
[ -z "$m" ] && ok "H2 pass 2 folders made by their donor jobs" || bad "H2 pass 2 folders missing (gaps H2):$m"
r=$(grep -c "exited (" $T/asteroids-boot.log 2>/dev/null)
if [ "${r:-0}" = 0 ]; then ok "no helper restarts"; else
    bad "helper restarts: $(grep "exited (" $T/asteroids-boot.log | awk "{print \$2}" | sort | uniq -c | tr -s " \n" " ")"
    grep "exited (" $T/asteroids-boot.log | tail -3 | sed "s/^/      /"
fi
w=$(tail -200 $T/pal-server.txt 2>/dev/null | grep -c "op=3 rc=-")
[ "$w" = 0 ] && ok "audio writes going through" || bad "audio: $w of the PAL server last 200 lines are failed writes"
l=$(grep -c "SHENG_AUDIO_LINK_LOST\|SHENG_AUDIO_RECOVER" $T/sheng-audio-server.txt 2>/dev/null)
[ "${l:-0}" = 0 ] && ok "audio link steady" || { bad "audio link lost/recovered $l times:"; grep "LINK_LOST\|RECOVER" $T/sheng-audio-server.txt | tail -4 | sed "s/^/      /"; }
up=$(cut -d. -f1 /proc/uptime); now=$(date +%s)
c=$(for f in /data/log/faultlog/temp/cppcrash-* /data/log/faultlog/faultlogger/cppcrash-*; do
        [ -f "$f" ] || continue; t=$(stat -c %Y "$f"); [ $((now - t)) -lt $up ] && basename "$f"; done | sort -u)
[ -z "$c" ] && ok "no native crashes since boot" || bad "native crashes since boot, by process: $(for f in $c; do
    grep -h -o "\"PNAME\":\"[^\"]*\"" /data/log/faultlog/*/$f 2>/dev/null | head -1 | cut -d\" -f4; done | sort | uniq -c | tr -s " \n" " ")"
# AI PQ scaler (gaps A12): kept from loading (no OpenCL) unless /data/asteroids/vpe-scale allows it.
L=/hmos-root/system/lib64/libdisplay_aipq_advanced_scale.so
if [ -e /data/asteroids/vpe-scale ]; then bad "AI PQ scaler ALLOWED (/data/asteroids/vpe-scale): no OpenCL, wallpaper sets abort video_processing_service (gaps A12)"
elif [ -f $L ] && [ ! -s $L ]; then ok "AI PQ scaler off (no OpenCL; gaps A12)"
else bad "AI PQ scaler not kept out: $L is not the empty file (gaps A12)"; fi
# Screen recording (gaps L17): the encoder takes the RGBA of the recorder and converts it to NV12 on the CPU, with libyuv
# (the plain-C fallback is about twice as slow); both pieces in place means the libyuv path loads.
O=/hmos-root/vendor/lib64/passthrough/indirect/libOMX_Core.z.so; Y=/hmos-root/system/lib64/chipset-sdk/libyuv.z.so
if ! grep -q "RGB input converted to NV12 by libyuv" $O 2>/dev/null; then bad "screen recording: the OMX encoder has no RGBA input (recorder fails; gaps L17)"
elif [ ! -f $Y ]; then bad "screen recording: libyuv missing, RGBA converted in plain C (slower; gaps L17)"
else ok "screen recording: RGBA input converted to NV12 by libyuv on the CPU (workaround, gaps L17)"; fi
# Display release fences (gaps L19): the composer hands back the retire fence; a deadlock between render_service and a
# commit shows as kgsl syncpoint deadlock or SDE plane input-fence timeout lines.
C=/hmos-root/vendor/lib64/libdisplay_composer_vdi_impl.z.so
d=$(dmesg | grep -c "possible gpu syncpoint deadlock"); t=$(dmesg | grep -c "sde_plane_wait_input_fence.*ms timeout")
if ! grep -q "no retire fence" $C 2>/dev/null; then bad "display release fence: the composer is not the retire-fence build (gaps L19)"
elif [ "$d" != 0 ] || [ "$t" != 0 ]; then bad "display fences: $d kgsl syncpoint deadlock and $t plane input-fence timeout lines in the kernel log (gaps L19)"
else ok "display fences: no syncpoint deadlock or plane input-fence timeout (gaps L19)"; fi
# Overlay composition (gaps L6): container-app layers go on display planes instead of render_service GPU redraw,
# whose image cache never lets them go. On by default; /data/asteroids/ubwc/ov-off is the kill switch, ov-pair holds
# test values. With the overlay on, the Turnip orphan release (the L6 workaround, the L18 faults) stays off unless
# /data/asteroids/ubwc/l6-release exists; the memory render_service imports then shows whether the leak is back.
U=/data/asteroids/ubwc; V=/hmos-root/vendor/lib64/passthrough/vulkan.hvgr_v200.so
p=$(cat $U/ov-pair 2>/dev/null)
if ! grep -q "ov-nomixed" $C 2>/dev/null; then bad "overlay composition: the composer is not the overlay build (gaps L6)"
elif [ -e $U/ov-off ]; then bad "overlay composition OFF by the kill switch $U/ov-off (container apps leak through GPU redraw; gaps L6)"
elif [ -n "$p" ] && [ "$p" != 2 ]; then bad "overlay composition: test value $p in $U/ov-pair (remove the file; gaps L6)"
else ok "overlay composition on (kill switch $U/ov-off; gaps L6)"; fi
RS=$(pidof render_service); m=$(awk "\$6==\"ion\"{s+=\$3} END{printf \"%d\", s/1048576}" /sys/kernel/debug/kgsl/proc/$RS/mem 2>/dev/null)
if ! grep -q "l6-release" $V 2>/dev/null; then ok "L6 orphan release: always on (Turnip without the switch; gaps L6, L18)"
elif [ -e $U/l6-release ]; then bad "L6 orphan release ON by $U/l6-release (kgsl faults of L18 expected; gaps L6)"
elif [ "${m:-0}" -gt 1024 ]; then bad "L6 orphan release off but render_service holds ${m} MB of imports (leak back? gaps L6)"
else ok "L6 orphan release off, render_service imports ${m:-?} MB (gaps L6)"; fi
# Boot completed: HarmonyOS init sets it once the boot events of every installed service (etc/bootevents.txt) reported.
BL=/asteroids/etc/bootevents.txt
bp() { chroot /hmos-root /system/bin/param get "$1" 2>/dev/null | tr -d " \n"; }
if [ -f $BL ]; then
    m=$(while read -r e s c; do [ "$(bp $e)" = true ] || echo "$e($s)"; done < $BL | tr "\n" " ")
    if [ "$(bp bootevent.boot.completed)" = true ]; then
        bt=$(bp ohos.boot.time.boot.completed); ok "boot completed at $((${bt:-0} / 1000000)) s, $(grep -c . $BL) boot events"
    else bad "boot completed not set"; fi
    [ -z "$m" ] || bad "boot events missing: $m"
    grep -q "boot completed NOT set" $T/asteroids-boot.log && bad "$(grep "boot completed NOT set" $T/asteroids-boot.log | tail -1 | cut -d" " -f2-)"
    grep -q "(fallback)\|display still off" $T/asteroids-boot.log && bad "display needed the wake fallback: $(grep "fallback\|display still off" $T/asteroids-boot.log | tail -1 | cut -d" " -f3-)"
else
    bad "no $BL (image older than the boot-events check)"
fi
# The volume bar side and height (device.conf VOLUME_KEY_*, in our hw_defaults.para): the live parameters equal the
# bound file (a const parameter set earlier, or the donor file bound back, would leave the bar on the right).
vd=$(bp const.systemui.volume_key_direction); vt=$(bp const.systemui.volume_key_top_padding)
fd=$(sed -n "s/^const.systemui.volume_key_direction=//p" /hmos-root/sys_prod/etc/param/hw_defaults.para | tr -d " ")
case $vd in *left*) [ "$vd" = "$fd" ] && [ "$vt" != 134 ] && ok "volume bar: $vd, top $vt vp" ||
    bad "volume bar: params $vd/$vt, file $fd";; *) bad "volume bar on the donor side (direction \"$vd\", top $vt)";; esac
# Service exits and crashes since boot, as svc/service-watch.sh logged them (restarts by service, crashes by
# process and signal).
r=$(grep "service-watch: service .* restarted (pid" $T/asteroids-boot.log | awk "{print \$4}" | sort | uniq -c | tr -s " \n" " ")
[ -z "$r" ] && ok "no service restarts" || bad "service restarts: $r"
c=$(grep "service-watch: crash: " $T/asteroids-boot.log | cut -d" " -f4-5 | sort | uniq -c | tr -s " \n" " ")
[ -z "$c" ] || bad "crashes logged: $c"
grep -q "service-watch: watching" $T/asteroids-boot.log || bad "service-watch not running"
# Thermal (active, svc/thermal.sh): every mapped zone found and plausible, the HDI published, the policy loaded; each
# actuator linked to its cooling device and writable by powermgr, its state now; MISMATCH lines (a device not holding
# what the policy asks); the shutdown test switch left on; the last level change and the last action.
if [ -f /asteroids/etc/thermal/sensors.tsv ]; then
    r=$(grep -c "thermal: REFUSED" $T/asteroids-boot.log)
    [ "$r" = 0 ] && ok "thermal: $(grep -c "thermal: map " $T/asteroids-boot.log) zones mapped" ||
        { bad "thermal: $r refused:"; grep "thermal: REFUSED" $T/asteroids-boot.log | cut -d" " -f3- | sed "s/^/      /"; }
    grep -q "^THERMAL_HDI_PUBLISH_RC=0" $T/asteroids-thermal-hdi.txt 2>/dev/null && ok "thermal HDI published" ||
        bad "thermal HDI not published: $(tail -1 $T/asteroids-thermal-hdi.txt 2>/dev/null)"
    p=$(grep "thermal: policy active" $T/asteroids-boot.log | tail -1 | cut -d" " -f3-)
    [ -n "$p" ] && ok "thermal $p" || bad "thermal policy not reported active (svc/thermal.sh not running?)"
    pm=$(cat /hmos-root/system/etc/passwd /system/etc/passwd 2>/dev/null | awk -F: "\$1 == \"powermgr\" { print \$3; exit }")   # this shell may be M1 (HarmonyOS under /hmos-root)
    [ -n "$pm" ] || { bad "thermal: no powermgr uid in HarmonyOS passwd"; pm=none; }
    for a in brightness charge; do
        l=/dev/asteroids-thermal/$a
        if [ -L $l ] && { [ "$(stat -L -c %u $l 2>/dev/null)" = "$pm" ] || stat -L -c %A $l | grep -q "rw-\$"; }; then
            ok "thermal actuator $a: $(readlink $l | sed "s,/cur_state,,; s,.*/,,") at $(cat $l)"
        else bad "thermal actuator $a: not linked or not writable by powermgr"; fi
    done
    [ "$(stat -c %u /dev/asteroids-thermal/shutdown 2>/dev/null)" = "$pm" ] && ok "thermal shutdown request: $(cat /dev/asteroids-thermal/shutdown)" ||
        bad "thermal shutdown request file missing or not writable by powermgr"
    [ -e /dev/asteroids-thermal-shutdown-test ] && bad "thermal shutdown test switch on: a confirmed thermal shutdown is only logged"
    m=$(grep -c "thermal: MISMATCH" $T/asteroids-boot.log)
    [ "$m" = 0 ] || { bad "thermal: $m mismatches:"; grep "thermal: MISMATCH" $T/asteroids-boot.log | tail -3 | cut -d" " -f3- | sed "s/^/      /"; }
    l=$(grep "thermal: .* level [0-9]* -> " $T/asteroids-boot.log | tail -1 | cut -d" " -f3-); [ -n "$l" ] && echo "    last level change: $l"
    l=$(grep -E "thermal: .*(limit (engaged|changed|released)|shutdown|SHUTTING)" $T/asteroids-boot.log | tail -1 | cut -d" " -f3-)
    echo "    last action: ${l:-none since boot}"
fi
# Keyboard (Celia, com.huawei.hmos.inputmethod; docs/apps.md): its process; the donor HAP (expected hash) and whether
# prep.d/25-celia.sh bound the Bulgarian copy over it this boot (and that copy is what init sees); the languages
# Init'"'"'s early mounts after the handoff (M1 shares the root, docs/gaps.md F1): init.sched.cfg'"'"'s cpuset and cpu
# hierarchies, its groups and their owners, in init'"'"'s and samgr'"'"'s namespaces, and configfs for BMS.
S=$(pidof samgr | cut -d" " -f1)
m=""; for h in /dev/cpuset /dev/cpuctl /config; do for t in 1 $S; do grep -q " $h " /proc/$t/mountinfo || m="$m $h@$t"; done; done
g=$(ls -d /proc/1/root/dev/cpuset/*/ 2>/dev/null | wc -l); o=$(stat -c %u /proc/1/root/dev/cpuset/top-app/tasks 2>/dev/null)
if [ -z "$m" ] && [ "$g" -gt 10 ] && [ "$o" = 1000 ]; then ok "early mounts: cpuset, cpuctl, configfs in init and samgr; $g cpuset groups, top-app/tasks owner system, $(wc -l < /proc/1/root/dev/cpuset/top-app/tasks) tasks in top-app"
else bad "early mounts: missing:${m:- none}; $g cpuset groups; top-app/tasks owner ${o:-?} (init.sched.cfg should leave system)"; fi
# seed-celia.sh enabled (Bulgarian is code fil in the patched HAP) and their dictionaries; IME crash logs.
CB=/hmos-root/data/app/el1/100/base/com.huawei.hmos.inputmethod
check "Celia Keyboard" "$(pgrep -f "com.huawei.hmos.inputmethod:inputMethod" | head -1)"
h=$(sha256sum /hmos/system/system/app/CeliaKeyboard/CeliaKeyboard.hap | cut -c1-8)  # the donor system image itself, under any bind
[ "$h" = 13f0e24f ] && ok "Celia donor HAP: expected (13f0e24f)" || bad "Celia donor HAP: $h, not the one the patch is for"
b=$(grep "prep: celia: " $T/asteroids-boot.log | tail -1 | cut -d" " -f4-)
if nsenter -t 1 -m -- /asteroids/bin/busybox grep -q " /system/app/CeliaKeyboard " /proc/self/mountinfo; then
    ok "Celia: patched (Bulgarian) HAP active: $b"
else
    bad "Celia: donor HAP active (no Bulgarian): ${b:-no prep line}"
fi
l=$(grep -o "&quot;language&quot;:&quot;[a-zA-Z_]*" $CB/preferences/setting.xml 2>/dev/null | sed "s/.*;//" | tr "\n" " ")
d=$(cd $CB/files/dict 2>/dev/null && ls -d */*_0/*_0 2>/dev/null | cut -d/ -f1 | tr "\n" " ")
ok "Celia languages: ${l:-none} (fil = Bulgarian); dictionaries: en_us (bundled) ${d}"
for x in $l; do case $x in ru|fil) echo " $d " | grep -q " $x " || bad "Celia: $x enabled without its dictionary";; esac; done
echo " $l " | grep -q " fil " || bad "Celia: Bulgarian not enabled (common/apps/celia/seed-celia.sh)"
c=$(ls /hmos-root/data/log/faultlog/faultlogger/ 2>/dev/null | grep -c inputmethod)
[ "$c" = 0 ] && ok "no IME crash logs" || bad "IME crash logs: $c in /data/log/faultlog/faultlogger"
# Email with Gmail and others allowed (docs/apps.md): whether prep.d/26-email.sh bound the staged copy this boot. Optional: only a
# staged copy that is not bound counts as a fault.
b=$(grep "prep: email: " $T/asteroids-boot.log | tail -1 | cut -d" " -f4-)
if nsenter -t 1 -m -- /asteroids/bin/busybox grep -q " /system/app/AppEmail " /proc/self/mountinfo; then ok "Email: patched HAPs active: $b"
elif [ -d /data/asteroids/email/AppEmail ] && [ ! -f /data/asteroids/no-email ]; then bad "Email: staged but not bound, domains refused: ${b:-no prep line}"
else echo "    Email: donor HAPs active, domains refused: ${b:-no prep line}"; fi
grep -q " /camroot " /proc/mounts && bad "the camera test root is up (sh /data/local/tmp/camtest/camx-test.sh stop)" || ok "no test roots left up"
# The Android container staged on /data (gaps Q1; a wipe loses it, ./port anco-stage puts it back): the preset image,
# its partition and rvt files, the gapps image, DroiTong installed, and the container prepared this boot. Presence
# only; anco-stage compares hashes.
AD=/data/asteroids/anco; m=
for f in preset/opt/virt_service/rgm_hmos/anco_hmos.img anco_hmos.part rvt.img gapps.img; do [ -e $AD/$f ] || m="$m $f"; done
[ -f /data/app/el1/bundle/public/com.droi.tong/entry.hap ] || m="$m DroiTong"
grep -q "anco: container prepared" $T/asteroids-boot.log || m="$m (container not prepared this boot)"
if [ -z "$m" ]; then ok "anco staged: preset, anco_hmos.part, rvt, gapps, DroiTong; container prepared"
else bad "anco staged: missing$m (./port anco-stage)"; fi
# The Android container build identity (gaps Q8): the guest reports the fingerprint of the device identity.prop.
f=$(sed -n "s/^ro\.build\.fingerprint=//p" /asteroids/boot/anco-identity/identity.prop 2>/dev/null)
g=$(pgrep -f "^/system/bin/init second_stage" | head -1)
[ -n "$g" ] && v=$(nsenter -t $g -m -u -i -n -p -- /system/bin/getprop ro.build.fingerprint 2>/dev/null)
if [ -e /data/asteroids/no-anco-identity ]; then echo "    anco identity: off (/data/asteroids/no-anco-identity): ${v:-guest not running}"
elif [ -z "$f" ]; then echo "    anco identity: none configured for this device"
elif [ -z "$g" ]; then bad "anco identity: guest not running"
elif [ "$v" = "$f" ]; then ok "anco identity: guest reports the configured fingerprint ($f)"
else bad "anco identity: guest reports ${v:-nothing}, configured $f (prep line: $(grep "anco: identity" $T/asteroids-boot.log | tail -1 | cut -d" " -f4-))"; fi
# The Android container properties in plain ASCII (gaps Q13): apps put Build values into HTTP headers, and one non-ASCII
# byte there (the no-break spaces of the chip name) made Meta refuse every Instagram request.
if [ -n "$g" ]; then
    na=$(nsenter -t $g -m -u -i -n -p -- /system/bin/getprop 2>/dev/null | LC_ALL=C grep "[^ -~]" | sed "s/\].*//; s/^\[//" | tr "\n" " ")
    hw=$(nsenter -t $g -m -u -i -n -p -- /system/bin/getprop ro.hardware 2>/dev/null)
    if [ -z "$na" ]; then ok "anco props: all ASCII (ro.hardware $hw)"; else bad "anco props with non-ASCII bytes: $na(gaps Q13)"; fi
fi
# L22 refusals survive reboot. Keep the evidence until the offending format has been investigated.
if [ -n "$g" ]; then
    v=/data/asteroids/anco-video
    if [ ! -d "$v" ]; then bad "anco video: missing reject directory (gaps L22)"
    elif ls "$v"/unsupported-* >/dev/null 2>&1; then bad "anco video: refused $(cat "$v"/unsupported-* | tr "\n" ";") (gaps L22)"
    else ok "anco video: no rejected formats recorded (gaps L22)"; fi
fi
# Hardware video decoding (gaps O9, O11): VP9 in the codec list HarmonyOS reads, and the Codec2 service of the Android
# container with the decoder node; the service missing makes media in the guest wait for it.
if [ -e /data/asteroids/no-hcodec-vp9 ]; then echo "    video: hardware VP9 off (/data/asteroids/no-hcodec-vp9)"
elif grep -q "OMX.hisi.video.decoder.vp9" /hmos-root/chip_prod/etc/hdfconfig/hdf_default.hcb 2>/dev/null; then ok "video: VP9 in the hardware codec list (gaps O9)"
else bad "video: no VP9 in the hardware codec list (gaps O9)"; fi
if [ -n "$g" ]; then
    p=$(pgrep -f "vendor.qti.media.c2@1.0-service" | head -1)
    if [ -e /data/asteroids/no-anco-hwcodec ]; then echo "    anco video decoding: software (/data/asteroids/no-anco-hwcodec)"
    elif [ -z "$p" ]; then bad "anco video decoding: the Codec2 service is not running, media in the guest may hang; touch /data/asteroids/no-anco-hwcodec and reboot (gaps O11)"
    elif ! nsenter -t $g -m -- /system/bin/ls /dev/video32 >/dev/null 2>&1; then bad "anco video decoding: no /dev/video32 in the guest (gaps O11)"
    else ok "anco video decoding: Codec2 service running (pid $p) with /dev/video32 (gaps O11)"; fi
fi
# Container sound (gaps L23): anco_audio, started by the job in anco_audio.cfg when the container starts, serves the guest
# audio HAL sockets in this folder; without it the HAL logs "Check module name:anco_audio failed, ret:-522".
if [ -n "$g" ]; then
    U=/hmos-root/data/virt_service/virt_comm/rgm_hmos/uds/anco_audio
    p=$(pgrep -f "^/system/bin/anco_audio" | head -1); s=$(ls $U 2>/dev/null | grep -c "\.sock$")
    if [ -n "$p" ] && [ "$s" -gt 0 ]; then ok "anco audio: anco_audio running (pid $p), $s sockets in uds/anco_audio"
    else bad "anco audio: anco_audio ${p:+running}${p:-not running}, ${s:-0} sockets in uds/anco_audio (gaps L23)"; fi
fi
pgrep -f powerlog-phone >/dev/null && echo "    (powerlog is running)"
' 40
scripts/cellular-check.sh
scripts/storage-check.sh
scripts/freezer-check.sh
# Display: the composer VDI's last periodic submit line (hilog, through asteroids_hsh): the route render_service's
# frames take (DIRECT: its buffer on an SDE plane; CLIENT: a GPU redraw per frame), commits queued behind a pending one
# (busy_total) and direct-scanout failures since composer_host started. Logged only while frames are submitted.
l=$(./port hsh 'hilog -x | grep "ACE5_DISPLAY" | grep "submit frames=" | tail -1' 2>/dev/null | grep -o "route=.*")
case "$l" in
    route=DIRECT*direct_failures=0) echo "ok  display: $l" ;;
    "") echo "    display: no composer submit line in hilog yet (no frames since the log rotated?)" ;;
    *) echo "!   display: $l (docs/display.md)" ;;
esac
# Auto-rotate (gaps L20): msdp looks for the motion HDI once, at its start, so it must start after
# native_motion_hdi_publisher registered it (bootevent.asteroids_motion_hdi.ready=true; asteroids-desktop.cfg).
# Auto-brightness (gaps L21): the display power manager looks for the light sensor once, ~15 s into boot, so the sensor
# HDI serves the declared list at once (sensors.list); asteroids.sensors.declared says whether SSC matched it.
l=$(python3 scripts/m0net.py sh 'P="chroot /hmos-root /system/bin/param get"; st() { cut -d" " -f22 /proc/$1/stat 2>/dev/null; }
    m=$(pidof msdp | cut -d" " -f1); h=$(pidof native_motion_hdi_publisher | cut -d" " -f1)
    echo "$($P bootevent.asteroids_motion_hdi.ready 2>/dev/null | tr -d "[:space:]") ${m:-none} $(st $m) ${h:-none} $(st $h) $($P asteroids.sensors.declared 2>/dev/null | tr -d "[:space:]")"' 20)
set -- $l
if [ "$1" = true ] && [ "$2" != none ] && [ "$4" != none ] && [ "${3:-0}" -ge "${5:-1}" ]; then
    echo "ok  auto-rotate: motion HDI registered, msdp started after it (gaps L20)"
else
    echo "!   auto-rotate: motion HDI ready=${1:-unset}, msdp ${2:-?} (start ${3:-?}), publisher ${4:-?} (start ${5:-?}): msdp may have locked the motion HDI out (gaps L20)"
fi
a=$(./port hsh 'hidumper -s 3308 -a -a' 2>/dev/null | grep -o "Support Ambient Light: [A-Z]*" | head -1)
case "$6:$a" in
    "match:Support Ambient Light: TRUE") echo "ok  auto-brightness: light sensor seen by the display power manager, declared sensor list matches SSC (gaps L21)" ;;
    *) echo "!   auto-brightness: ${a:-no display power dump}, declared list ${6:-unset} (waiting: SSC not up; mismatch: fix asteroids-sensors.list; gaps L21)" ;;
esac
# Turnip's pipeline disk cache (render_service_launcher sets MESA_SHADER_CACHE_DIR): render_service runs with it and
# the cache holds files (empty only before the first frames after a fresh install).
l=$(python3 scripts/m0net.py sh 'p=$(pidof render_service); c=/hmos-root/data/service/el0/render_service/mesa_cache
    tr "\0" "\n" < /proc/$p/environ | grep -q "^MESA_SHADER_CACHE_DIR=" && echo "set $(find $c -type f 2>/dev/null | wc -l) files $(du -sk $c 2>/dev/null | cut -f1) KB"' 20)
case "$l" in
    "set 0 files"*|"") echo "!   GPU shader cache: ${l:-MESA_SHADER_CACHE_DIR not set for render_service} (render_service_launcher)" ;;
    *) echo "ok  GPU shader cache: $l" ;;
esac
# Drawing particles (gaps L14): libasteroids_particles.so arms on the first particle effect after render_service
# starts; it disables itself (DISABLED line) when the donor code differs from the build it was pinned against.
l=$(python3 scripts/m0net.py sh 'f=/hmos-root/data/local/tmp/render-stderr.log; tr "\0" "\n" < /proc/$(pidof render_service)/environ | grep -q "^LD_PRELOAD=.*asteroids_particles" || { echo "not preloaded"; exit; }
    sed -n "$(grep -n RENDER_NATIVE_LAUNCH $f | tail -1 | cut -d: -f1),\$p" $f | grep "ASTEROIDS_PARTICLES" | grep -v "does not support" | tail -1' 20)
case "$l" in
    *"effect done"*|*armed*) echo "ok  particles: ${l#ASTEROIDS_PARTICLES }" ;;
    "") echo "    particles: preloaded, no particle effect since render_service started" ;;
    *) echo "!   particles: ${l#ASTEROIDS_PARTICLES } (gaps L14)" ;;
esac
# SocPerf ceilings (gaps R1): the donor's ext boosts and power-mode limits are moved to this SoC's tables and bound
# over sys_prod's; unmoved, "power_normal_mode" capped gold and prime below their tops on every screen-on. With the
# screen on and no power-save mode, each cluster's scaling_max_freq is its hardware max.
l=$(python3 scripts/m0net.py sh 'r=/hmos-root/sys_prod/etc; n=0; for f in soc_perf/socperf_boost_config_ext.xml efficiency_manager/socperf_power_config.xml; do grep -q "$r/$f " /proc/mounts && n=$((n+1)); done
    c=""; for p in /sys/devices/system/cpu/cpufreq/policy*; do [ "$(cat $p/scaling_max_freq)" = "$(cat $p/cpuinfo_max_freq)" ] || c="$c ${p##*/}=$(cat $p/scaling_max_freq)"; done
    echo "$n${c:+ capped:$c}"' 20)
case "$l" in
    2) echo "ok  SocPerf: ext boosts and power modes bound; clusters at their hardware max" ;;
    2\ capped:*) echo "    SocPerf: bound;${l#2} (a boost ceiling or power-save mode is active, or the screen is off)" ;;
    *) echo "!   SocPerf: ext boosts/power modes bound: ${l%% *} of 2${l#?} (gaps R1)" ;;
esac
# UBWC screen buffers (gaps L15): the scan-out framebuffer's modifier (debugfs), the off-switch, failure markers.
# With the screen off there is no scan-out framebuffer: then render_service's Turnip log says how many screen buffers it
# imported as UBWC since it started.
l=$(python3 scripts/m0net.py sh 'm=$(grep -A6 "^framebuffer\[" /sys/kernel/debug/dri/0/framebuffer | grep -B3 -A2 "size=1080x2392" | grep -m1 -o "modifier=0x[0-9a-f]*")
    L=/data/local/tmp/render-stderr.log; n=$(sed -n "$(grep -n RENDER_NATIVE_LAUNCH $L | tail -1 | cut -d: -f1),\$p" $L | grep -c "SHENG_UBWC_BIND result=0")
    [ -z "$m" ] && [ "$n" -gt 0 ] && m=imported:$n
    echo "${m:-modifier=none} $([ -e /data/asteroids/no-ubwc ] && echo off) $(ls /data/asteroids/ubwc 2>/dev/null | grep failed- | tr "\n" " ")"' 20)
case "$l" in
    "imported:"*) [ -z "$(echo ${l#* })" ] && echo "ok  UBWC: ${l%% *} screen buffers imported as UBWC by Turnip (screen off: scan-out not read)" ||
        echo "!   UBWC: ${l%% *}, but: ${l#* } (gaps L15)" ;;
    "modifier=0x500000000000001 "*) [ -z "$(echo ${l#* })" ] && echo "ok  UBWC: screen buffers compressed (scan-out modifier QCOM_COMPRESSED)" ||
        echo "!   UBWC: compressed, but: ${l#* } (gaps L15)" ;;
    *" off"*) echo "    UBWC: off (/data/asteroids/no-ubwc): screen buffers linear" ;;
    *failed-*) echo "!   UBWC: fell back to linear: ${l#* }in /data/asteroids/ubwc (gaps L15; remove the marker and restart render_service to retry)" ;;
    *) echo "!   UBWC: scan-out ${l%% *}, no off-switch or marker: screen buffers not compressed (gaps L15)" ;;
esac
# Mount table (gaps F9): HarmonyOS's arkwebcore bundle bind doubles in the shared root on every foundation restart;
# past a few thousand mounts every /proc/mounts reader slows down (65,881 took 96 s to read on 2026-12-19).
l=$(python3 scripts/m0net.py sh 'n=$(timeout 15 wc -l < /proc/self/mountinfo) || n=unreadable; echo "$n $(timeout 15 grep -c arkwebcore /proc/self/mountinfo)"' 40)
case "$l" in
    [0-9]*) n=${l%% *}; if [ "$n" -le 3000 ]; then echo "ok  mounts: $n (arkwebcore ${l#* })"
            else echo "!   mounts: $n, arkwebcore ${l#* }: doubling on foundation restarts, reboot to clear (gaps F9)"; fi ;;
    *) echo "!   mounts: table unreadable within 15 s (gaps F9): reboot to clear" ;;
esac
# The bundle tree private where the spawners bind from it (gaps F9; asteroids-common.cfg's init job, after mksandbox):
# shared, each ArkWeb bundle bind joins /data's peer group and the next one copies itself onto every earlier copy.
l=$(python3 scripts/m0net.py sh 'grep " /data/app/el1/bundle/public " /proc/1/mountinfo | head -1' 10)
case "$l" in
    "") echo "!   mounts: /data/app/el1/bundle/public not a mount of its own: arkwebcore binds double on foundation restarts (gaps F9)" ;;
    *shared:*) echo "!   mounts: /data/app/el1/bundle/public still shared: arkwebcore binds double on foundation restarts (gaps F9)" ;;
    *) echo "ok  mounts: /data/app/el1/bundle/public private (arkwebcore binds stay single, gaps F9)" ;;
esac
# /dev/null (gaps F10): once found as a regular file (an unknown unlink, then a redirect recreated it).
l=$(python3 scripts/m0net.py sh '[ -c /dev/null ] && echo char || ls -la /dev/null' 10)
case "$l" in
    char) echo "ok  /dev/null: character device" ;;
    *) echo "!   /dev/null: not a character device: $l (gaps F10)" ;;
esac
# Memory management (gaps D1-D7): memmgr unpatched (the instruction D1 nopped is back), its reclaim strategy running
# (per-app groups with a score under a user group), its own groups, zram swap, zswapd and MGLRU (D4's reclaim needs
# both), and whether zswapd really reclaimed: once it reported pressure, pswpout and zswapd_reclaimed must have moved.
python3 scripts/m0net.py sh '
NS="nsenter -t 1 -m --"
w=$(dd if=/hmos-root/system/lib64/libmemmgrservice.z.so bs=4 skip=358547 count=1 2>/dev/null | od -An -tx4 | tr -d " ")
case $w in 36003620) echo "ok  memmgr: ReclaimStrategyManager::Init check intact (D1 patch gone)";;
    d503201f) echo "!   memmgr: D1 patch still in libmemmgrservice (Init failure ignored)";; *) echo "!   memmgr: unexpected word $w at the D1 site";; esac
p=$(pidof memmgrservice)
n=$($NS sh -c "ls -d /dev/memcg/[0-9]*/*/ 2>/dev/null | wc -l"); s=$($NS sh -c "cat /dev/memcg/[0-9]*/*/memory.app_score 2>/dev/null" | sort -n | uniq | tr "\n" " ")
[ -n "$p" ] && [ "$n" -gt 0 ] && echo "ok  memmgr reclaim strategy: $n app groups (scores $s)" || echo "!   memmgr reclaim strategy: pid ${p:-none}, $n app groups (D1)"
c=$($NS cat /dev/memcg/perf_critical/cgroup.procs 2>/dev/null | grep -cx "$p")
[ "$c" = 1 ] && echo "ok  memcg groups: perf_critical holds memmgrservice, perf_sensitive $($NS cat /dev/memcg/perf_sensitive/cgroup.procs 2>/dev/null | wc -l) procs (D5)" ||
    echo "!   memcg groups: memmgrservice not in perf_critical ($($NS ls -d /dev/memcg/perf_critical 2>&1)) (D5)"
if grep -q zram0 /proc/swaps; then
    set -- $(cat /sys/block/zram0/mm_stat)
    echo "ok  zram: $(awk "/zram0/{print int(\$3/1024)}" /proc/swaps) MB swap, $(grep -o "\[[^]]*\]" /sys/block/zram0/comp_algorithm), $(($1/1048576)) MB stored in $(($3/1048576)) MB, groups $(cat /sys/block/zram0/group)"
else echo "!   zram: no swap ($([ -e /data/asteroids/no-zram ] && echo "off by /data/asteroids/no-zram" || echo "see prep: zram line")) (D2)"; fi
v() { awk -v k=$1 "\$1==k{print \$2}" /proc/vmstat; }
z=$(pidof zswapd0); g=$(cat /sys/kernel/mm/lru_gen/enabled)
pr=$(( $(v zswapd_medium_press) + $(v zswapd_critical_press) )); out=$(v pswpout); rec=$(v zswapd_reclaimed)
if [ -z "$z" ] || [ $((g & 1)) = 0 ]; then echo "!   zswapd: pid ${z:-none}, lru_gen $g (D4 needs both)"
elif [ $pr -gt 0 ] && { [ "$out" = 0 ] || [ "$rec" = 0 ]; }; then echo "!   zswapd: $pr pressure reports but pswpout $out, zswapd_reclaimed $rec: it does not reclaim (D4)"
else echo "ok  zswapd: wakeups $(v zswapd_running), pressure reports $pr, zswapd_reclaimed $rec, pswpout $out, MGLRU on (D4)"; fi
l=$($NS head -1 /dev/memcg/memory.zswapd_presure_show 2>&1)
case "$l" in "buffer_size "[0-9]*) echo "ok  memmgr killer input: presure_show \"$l\" MB, Huawei format (D7)";;
    *) echo "!   memmgr killer input: presure_show first line \"$l\", memmgr wants \"buffer_size <MB>\" (D7)";; esac
' 30
# memmgr's killer (gaps D7): its buffer read must succeed (no "get buffer failed" left in hilog's ring) and the kills it
# made are counted ("ExecuteKillAction"; memhog-test.sh is the pressure run that should end in them).
k=$(./port hsh 'hilog -x 2>/dev/null | grep -c "get buffer failed"; hilog -x 2>/dev/null | grep -c "ExecuteKillAction"' 2>/dev/null | tr "\n" " ")
set -- $k
[ "${1:-x}" = 0 ] && echo "ok  memmgr killer: buffer reads succeed, ${2:-0} kills in hilog's ring (D7)" ||
    echo "!   memmgr killer: ${1:-?} \"get buffer failed\" lines in hilog's ring, ${2:-?} kills (D7)"
# Kernel features the donor's userspace expects (gaps P10-P12): the pids cgroup appspawn mounts and fills, binder's
# /proc/transaction_proc, and no "access tokenid magic fail" flood in the kernel log.
python3 scripts/m0net.py sh '
NS="nsenter -t 1 -m --"
e=$(awk "\$1==\"pids\"{print \$4}" /proc/cgroups)
n=$($NS sh -c "ls -d /dev/pids/native/*/ 2>/dev/null | wc -l"); a=$($NS sh -c "ls -d /dev/pids/*/*/app_* 2>/dev/null | wc -l")
[ "$e" = 1 ] && [ "$n" -gt 0 ] && echo "ok  pids cgroup: $n native service groups, $a app groups (P10)" ||
    echo "!   pids cgroup: enabled=${e:-absent}, $n native groups, $a app groups (P10)"
[ -r /proc/transaction_proc ] && echo "ok  /proc/transaction_proc: $(wc -l < /proc/transaction_proc) lines (P11)" || echo "!   /proc/transaction_proc missing (P11)"
m=$(dmesg | grep -c "magic fail"); [ "$m" = 0 ] && echo "ok  access_token_id: no \"magic fail\" lines (P12)" || echo "!   access_token_id: $m \"magic fail\" lines in dmesg (P12)"
' 30
# gaps H8: trusted_ring_service left out on purpose (config absent, no start timeout for SA 65936); dcm_service kept,
# its own TEE wait expected (start timeouts for SA 65866 counted); huks_service never waits out a service timeout; the
# kernel log's sysrq lines are hiview's captures, two per dcm timeout at most.
python3 scripts/m0net.py sh '
R=/hmos-root; E=$R/data/log/eventlog
c=$(ls $R/system/etc/init 2>/dev/null | grep -c -E "^trusted_ring_service\.cfg$")
[ "$c" = 0 ] && echo "ok  trusted_ring_service out on purpose (H8)" || echo "!   trusted_ring_service config installed (H8)"
b=$(( $(date +%s) - $(cut -d. -f1 /proc/uptime) )); r=0; d=0; h=0
for f in $E/APP_HICOLLIE-* $E/SERVICE_TIMEOUT*; do
    [ -f "$f" ] && [ "$(stat -c %Y "$f")" -ge "$b" ] || continue
    grep -q "StartSaTimeout_65936" "$f" && r=$((r+1))
    grep -q "StartSaTimeout_65866" "$f" && d=$((d+1))
    grep -q "PROCESS_NAME = huks_service" "$f" && h=$((h+1))
done
[ "$r" = 0 ] && echo "ok  no trusted_ring start timeout this boot (H8)" || echo "!   trusted_ring start timeouts this boot: $r (H8)"
[ "$h" = 0 ] && echo "ok  huks_service: no service timeout this boot (H8)" || echo "!   huks_service service timeouts this boot: $h (H8: keystore waited; check dcm_service is installed)"
s=$(dmesg | grep -c "sysrq: Show")
[ "$s" -le $((2*d)) ] && echo "ok  dcm_service start timeouts: $d (expected, TEE wait), sysrq lines: $s (H8)" ||
    echo "!   sysrq lines: $s, more than dcm_service timeouts explain ($d) (H8: see the eventlog)"
' 30
# Huawei customisation (gaps A9, A11): cust init took devmodel/vendorcountry from the command line (device.conf
# CUST_*), the region layer is in the layer list, our name/model and corner radius kept over the HBN-AL10 and region
# parameter files, a default theme activated for user 100, and none of the region's nine apps installed from the
# region's packages (an installed HAP identical to one in region_comm/china/app) unless /data/asteroids/region-apps
# allows them. The same bundle installed from elsewhere (com.droi.tong was, 2026-12-17, a newer build) is only noted.
python3 scripts/m0net.py sh '
. /asteroids/boot/device.conf
bp() { chroot /hmos-root /system/bin/param get "$1" 2>/dev/null | grep -v "fail!" | tr -d " \n"; }
d=$(bp const.cust.devmodel); v=$(bp const.cust.vendor)/$(bp const.cust.region); l=$(bp const.cust.config_dir_layer)
case "$d $v:$l" in
    "$CUST_DEVMODEL $CUST_VENDORCOUNTRY:"*/sys_prod/variant/region_comm/china*) echo "ok  cust: devmodel $d, $v, region layer in the layer list";;
    *) echo "!   cust: devmodel \"$d\", vendor/region \"$v\", region layer $(echo "$l" | grep -q region_comm && echo in || echo MISSING) (gaps A9)";;
esac
m=$(bp const.product.model); r=$(bp const.product.device_radius); st=$(bp const.telephony.satellite.supported)
case "$m" in "$MODEL_BASE"|"$MODEL_PRO") [ "$r" != 48 ] && [ "$st" != 1 ] && echo "ok  model $m kept, corner radius not the Pura 48, no satellite" ||
    echo "!   corner radius $r / satellite.supported $st: the HBN-AL10 or region file bound back? (gaps A9)";; *) echo "!   const.product.model \"$m\": the HBN-AL10 parameter file won (gaps A9)";; esac
T=/hmos-root/data/service/el1/public/themes/100
[ -n "$(find $T/a/system $T/b/system -mindepth 1 2>/dev/null | head -1)" ] && echo "ok  theme: default theme activated for user 100" ||
    echo "!   theme: none activated for user 100 (wallpaper sets fail; gaps A9)"
RA=/hmos-root/sys_prod/variant/region_comm/china/app; P=/hmos-root/data/app/el1/bundle/public; i=""; o=""
for e in com.droi.tong:DroiTong com.huawei.hmos.fut:FeedbackAssistant com.huawei.hmos.hiskytone:HiSkyTone \
        com.huawei.hmsapp.hiai:HwAIEngine com.huawei.hmos.motiongesture:HwMotionGesture com.huawei.hmos.quickpay:HwQuickPay \
        com.huawei.hmos.newcallingdcsdk:newcallingdcsdk com.huawei.hmos.penglaimodeassistant:PenglaiModeAssistant \
        com.huawei.hmos.skytone:SkyTone; do
    b=${e%%:*}; [ -d $P/$b ] || continue; s=""
    for h in $P/$b/*.hap; do for g in $RA/${e#*:}/*.hap; do cmp -s "$h" "$g" && s=1; done; done
    [ -n "$s" ] && i="$i $b" || o="$o $b"
done
[ -n "$o" ] && echo "    region-named bundles installed from elsewhere (not the region package):$o"
if [ -e /data/asteroids/region-apps ]; then echo "    region apps allowed (/data/asteroids/region-apps): from the region:${i:- none}";
elif [ -z "$i" ]; then echo "ok  region apps kept out (none of the nine installed from the region; gaps A11)";
else echo "!   region apps installed from the region though kept out:$i (gaps A11)"; fi
' 30
# Roams the Wi-Fi firmware authenticates itself (docs/wifi.md, "Roaming"): without the preload in wpa_host, each one ends in
# a disconnect 10 s later. The log's last start line says whether it took hold.
python3 scripts/m0net.py sh '
L=/hmos-root/data/local/tmp/wpa-roam-auth.txt
s=$(grep -E "roam: on$|, off$" $L 2>/dev/null | tail -1)
case "$s" in
    *"roam: on") echo "ok  Wi-Fi: firmware roams handled (authenticated: $(grep -c "roam: authenticated" $L), events not used: $(grep -c "not used" $L))";;
    "") echo "!   Wi-Fi: no wpa-roam-auth.txt (wpa_host not started, or without its preload)";;
    *) echo "!   Wi-Fi: firmware roams not handled: ${s#* }";;
esac
' 30
# USB (docs/usb.md): usbguard (alone changes the gadget this shell runs over), HarmonyOS's USB HDIs and their service.
python3 scripts/m0net.py sh '
T=/data/local/tmp; U=$T/asteroids-usb-hdi.txt
if [ -e /data/asteroids/no-usbguard ]; then echo "!   USB: usbguard kept out by /data/asteroids/no-usbguard: no file transfer"
else
    s=$(/asteroids/bin/usbguard status 2>/dev/null)
    case "$s" in *"bound=1"*) echo "ok  USB: usbguard $s";; "") echo "!   USB: usbguard not answering (debug gadget as M1 made it, no file transfer)";; *) echo "!   USB: $s";; esac
fi
[ -e /sys/kernel/config/usb_gadget/m1/configs/c.1/ncm.usb0 ] || echo "!   USB: debug network function dropped until the next reboot (gaps I12)"
e=$(grep "usbguard: " $T/asteroids-boot.log | grep -E "DID NOT BIND|NOT BACK|STUCK|DEAD-MAN|WORKAROUND" | tail -3)
[ -z "$e" ] && echo "ok  USB: no failed gadget change since boot" || echo "$e" | sed "s/^/!   USB: /"
n=$(grep -c "registered usb.*: 0 " $U 2>/dev/null)
[ "${n:-0}" -ge 3 ] && pidof native_usb_hdi_publisher >/dev/null && echo "ok  USB HDIs registered (device, port, MTP)" || echo "!   USB HDIs: ${n:-0} of 3 registered (see $U)"
r=$(grep -E "REFUSED|NOT SUPPORTED|MISSING|UNKNOWN|GONE|NO USBGUARD" $U 2>/dev/null | tail -3)
[ -z "$r" ] || echo "$r" | sed "s/^/    USB HDI: /"
' 30
