#!/bin/sh
# Read-only check of the Android container (anco) on the phone: each patch and boot step from docs/anco.md, whether it
# is applied and whether it shows its effect. Runs in M1's root shell:
#   ./port put scripts/anco-check.sh /data/local/tmp/anco-check.sh && ./port sh 'sh /data/local/tmp/anco-check.sh' 120
R=/hmos-root
G=$(pgrep -f '^/system/bin/init second_stage' | head -1)
E="nsenter -t $G -m -u -i -n -p --"
say() { printf '%-28s %s\n' "$1" "$2"; }
bytes() { od -An -tx1 -j $(($2)) -N $3 "$1" | tr -d ' \n'; }

echo "== container"
say "guest init" "${G:-none}"
# A guest that died with a frozen app stayed as a dead init under lxc-start until someone thawed the app (gaps.md Q16);
# the kernel has freezer-killed-tasks.patch for that since then.
say "dead guest's frozen apps" "$(grep -q ' wake_frozen_dying$' /proc/kallsyms && echo "released by the kernel" || echo "! kernel without freezer-killed-tasks.patch (gaps.md Q16)")"
for l in $(pgrep lxc-start); do for c in $(pgrep -P $l); do
    [ -z "$(tr -d '\0' < /proc/$c/cmdline 2>/dev/null)" ] && [ -d /proc/$c ] && sleep 5 && [ -d /proc/$c ] &&
        say "dead guest" "! init $c died and still waits for its processes (gaps.md Q16)"
done; done
[ -n "$G" ] || exit 0
say "boot_completed" "$($E /system/bin/getprop sys.boot_completed)"
say "isulad cgroup" "$(ls -d /proc/1/root/sys/fs/cgroup/unified/isulad/*/ 2>/dev/null | wc -l) container(s)"
say "start phase" "$(chroot $R /system/bin/param get hmos_fusion_mgr.container.start.phase 2>/dev/null)"
say "image version" "$(grep -o '"ImageVersion":[^,]*' /data/service/el1/public/hmos_fusion_manager/version.json 2>/dev/null)"
# The brokers forward HarmonyOS calls into the guest over binder (bms_broker for app queries and launches,
# anco_service_broker for the rest). A call the guest never answers holds AMS (StartAbility waits on bms_broker) and
# Files' "open with" of an APK shows nothing; the brokers' watchdogs fire after 20 s. Any outgoing transaction of
# theirs still outstanding 5 s later is reported as STUCK with its target.
brokers() { for n in bms_broker anco_service_broker; do for p in $(pgrep -f "^(/system/bin/)?$n\$"); do
    grep 'outgoing transaction' /sys/kernel/debug/binder/proc/$p 2>/dev/null | sed "s|^ *|$n |"; done; done | sort; }
brokers > /data/local/tmp/anco-b0; sleep 5; brokers > /data/local/tmp/anco-b1
stuck=$(grep -xF -f /data/local/tmp/anco-b0 /data/local/tmp/anco-b1 2>/dev/null); rm -f /data/local/tmp/anco-b0 /data/local/tmp/anco-b1
if [ -n "$stuck" ]; then
    printf '%s\n' "$stuck" | while read -r l; do t=$(echo "$l" | sed -n 's/.* to \([0-9]*\):.*/\1/p')
        say "broker round-trip" "STUCK $l -> $(cat /proc/$t/comm 2>/dev/null)"; done
else
    say "broker round-trip" "ok (no broker call outstanding for 5 s)"
fi
# The container pause is blocked, a kept workaround (docs/gaps.md Q7): the first pause after boot freezes the guest,
# fails, and 65-anco.sh's watcher thaws the cgroup behind lxc, whose state stays FROZEN, so lowpower_manager's later
# pauses (every ~6 s with no Android app in front) are refused at once (iSulad -205) and the guest keeps running.
# "!" if the guest's cgroup is frozen at two looks 10 s apart (a pause that went through: nothing resumes it yet).
C=$(ls -d /proc/1/root/sys/fs/cgroup/unified/isulad/*/ 2>/dev/null | head -1)
f0=$(grep -c "frozen 1" ${C}cgroup.events 2>/dev/null); sleep 10; f1=$(grep -c "frozen 1" ${C}cgroup.events 2>/dev/null)
# The refusals are isulad's lines (C05938 RGM_ENGINE_PLUGIN "Pause container <id> failed -205"), dictionary-format logs
# whose text hilog looks up in /data/log/dict (dirs 0754 hiview:log). Read as root they print; read without that access
# (as uid shell, ./port hsh) each prints "OpenUuidFile fail, unknown log" and the count would read 0 whatever happens:
# then, or when hilog gives nothing, the count is "not measurable" instead.
chroot $R /system/bin/hilog -x > /data/local/tmp/anco-hx 2>/dev/null
n=$(grep -c "Pause container .* failed -205" /data/local/tmp/anco-hx)
un=$(grep -E "/(isulad|hmos_fusion_manager|resource_schedule_service)/" /data/local/tmp/anco-hx | grep -c "OpenUuidFile fail")
hl=$(grep -c . /data/local/tmp/anco-hx); il=$(grep -c "/isulad/" /data/local/tmp/anco-hx)
since=$(head -1 /data/local/tmp/anco-hx | cut -c1-14)
rm -f /data/local/tmp/anco-hx
if [ "$f0$f1" = 11 ]; then
    say "container pause" "! guest frozen for 10 s or more: a pause went through and nothing resumes it (gaps.md Q7)"
elif [ "$un" -gt 0 ] || [ "$hl" -eq 0 ]; then
    say "container pause" "guest running; refused attempts not measurable ($un isulad/fusion/lowpower lines unreadable (OpenUuidFile fail), $hl lines from hilog)"
elif [ "$n" -gt 0 ]; then
    say "container pause" "ok: blocked (lxc state FROZEN, guest running; $n refused attempts in the live log)"
else
    say "container pause" "ok: guest running, no refused attempt in the live log (since $since, $il other isulad lines); first thaw: $(grep "first pause" /data/local/tmp/asteroids-boot.log 2>/dev/null | tail -1 | cut -c1-80)"
fi

echo "== 65-anco.sh"
grep ' prep: anco' /data/local/tmp/asteroids-boot.log 2>/dev/null | sed 's/^/  /'
say "preset overlay" "$(grep -c " $R/sys_prod overlay" /proc/mounts) mount(s); $(ls $R/sys_prod/opt/virt_service/rgm_hmos 2>/dev/null | tr '\n' ' ')"
say "loops" "$(losetup -a | grep -c /data/asteroids/anco)"
say "guest fingerprint" "$($E /system/bin/getprop ro.build.fingerprint)"
say "guest model/brand" "$($E /system/bin/getprop ro.product.model) / $($E /system/bin/getprop ro.product.brand)"
say "guest hwkeymaster" "$($E /system/bin/getprop ro.tee.anco.hwkeymaster.enbale)"
say "guest binder nodes" "$($E /system/bin/sh -c 'ls -l /dev/binder /dev/hwbinder' 2>&1 | awk '{print $5$6}' | tr '\n' ' ')"
say "guest /sys/fs/cgroup" "$($E /system/bin/sh -c 'grep " /sys/fs/cgroup " /proc/mounts' | awk '{print $4}' | cut -d, -f1)"
say "gapps (Play) pkgs" "$($E /system/bin/pm list packages 2>/dev/null | grep -c -E 'com.google.android.gms$|com.android.vending$|com.google.android.gsf$')/3"
EP=$R/system/lib64/librgm_engine_plugin_server.z.so
say "engine plugin bind" "$(grep -c librgm_engine_plugin_server /proc/mounts) mount(s); label $(chroot $R /system/bin/ls -Z /system/lib64/librgm_engine_plugin_server.z.so 2>/dev/null | cut -d' ' -f1)"
say "engine plugin bytes" "5ba98=$(bytes $EP 0x5ba98 4) 219e5=$(bytes $EP 0x219e5 4) (patched: 35008052, 504f5354)"
P=$(pgrep -f rgm_engine_plugin | head -1)
say "engine process maps" "$(grep librgm_engine_plugin_server /proc/$P/maps 2>/dev/null | awk '{print $5}' | sort -u | tr '\n' ' ') (bind inode $(stat -c %i $EP))"
say "freeze watcher" "$(pgrep -f 'inotifyd - .*cgroup.events' | wc -l) running; thaws logged: $(wc -l < /data/local/tmp/anco-thaw.txt 2>/dev/null || echo 0)"

echo "== hwlog.ko"
say "module" "$(grep -c '^hwlog ' /proc/modules) loaded"
say "nodes" "$(ls -l $R/dev/hwlog_jank $R/dev/hwlog_exception $R/dev/hwlog_dubai 2>&1 | awk '{print $5$6}' | tr '\n' ' ')"
H=$(pgrep -x hiview_anco | head -1)
say "hiview_anco cpu" "pid ${H:-none} $(cut -d' ' -f14,15 /proc/$H/stat 2>/dev/null) ticks (utime stime)"

echo "== 85-anco-adreno.sh / GPU"
say "anco_spec overlay" "$(grep -c "$R/vendor/anco_spec/vendor" /proc/mounts) mount(s)"
say "guest libgui bind" "$($E /system/bin/sh -c 'grep -c "/system/lib64/libgui.so" /proc/mounts')"
say "libgui same as ours" "$([ "$($E /system/bin/sha256sum /system/lib64/libgui.so | cut -d' ' -f1)" = "$(sha256sum /asteroids/anco/system/lib64/libgui.so | cut -d' ' -f1)" ] && echo yes || echo no)"
n=0; for p in $(ls /proc | grep -E '^[0-9]+$'); do grep -q "::/isulad/" /proc/$p/cgroup 2>/dev/null || continue
    ls -l /proc/$p/fd 2>/dev/null | grep -q kgsl-3d0 && n=$((n + 1)); done
say "guest procs with kgsl" "$n"
say "guest GLES driver" "$($E /system/bin/getprop ro.hardware.egl) / vulkan $($E /system/bin/getprop ro.hardware.vulkan)"
say "host gralloc_priv" "$(grep -h -o '/[^ ]*libgralloc_priv[^ ]*' /proc/[0-9]*/maps 2>/dev/null | sort -u | tr '\n' ' ')mapped by: $(grep -l libgralloc_priv /proc/[0-9]*/maps 2>/dev/null | cut -d/ -f3 | while read p; do cat /proc/$p/comm; done | sort -u | tr '\n' ' ')"

echo "== fusion manager patch"
F=$R/system/lib64/libhmos_fusion_manager.z.so
# patch-insns.py's addresses are virtual: compare the whole file with the patched build (7.0.0.107 donor + patch).
say "sha256" "$(sha256sum $F | cut -c1-16) (patched build: f227d900eac77546, donor: 7045bfc815f84195)"

echo "== vril"
say "anco_vrild" "$(pgrep -f anco_vrild | head -1)"
say "guest operator/data" "$($E /system/bin/getprop gsm.operator.alpha) / $($E /system/bin/getprop gsm.network.type)"
tail -n 3 /data/local/tmp/anco-vril.txt 2>/dev/null | sed 's/^/  /'
