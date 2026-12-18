# Once the desktop is up (HarmonyOS init service asteroids_booted, once, on bootevent.boot.completed=true, or from
#   svc/bootevents.sh 120 s after SceneBoard finished if init never set it):
#   - Android's CPU and memory-bus tuning (cpu-tuning.sh): WALT instead of the command line's performance governor.
#   - Wake-on-WLAN triggers on the Wi-Fi device (wifi/wowlan.c): without them every suspend disconnects Wi-Fi, and
#     the driver's teardown aborts the suspend.
#   - Direct scanout back on (route.sh turned it off for the boot animation).
#   - msm_video's decoder and encoder nodes opened up for av_codec_service (media): HarmonyOS's ueventd gives every
#     /dev/video* to camera_host, 0660.
#   - Apps' view of the user's files (/storage/Users/currentUser in their sandboxes, from
#     /mnt/user/100/{sharefs,nosharefs}/docs/currentUser): Huawei's storage_daemon mounts sharefs there, which this
#     kernel lacks, leaving an empty directory (Files showed only the gallery), or makes nothing at all. Both get a bind
#     of the real Docs, the paths made first when storage_daemon hasn't made them within 2 minutes. sharefs would also
#     have limited each app to its own share; a bind shows all of Docs.
#   - The panel on, if it isn't: the boot animation keeps it on until boot completed, so this should find it on.
#     When it is off, it is woken through the power-shell service (powermgr's permission; a root shell hasn't),
#     up to 10 times, and logged as a fallback: until 2026-12-17 a forced boot completed sent a wake powermgr
#     dropped, and this loop was what turned the panel on.
#   - The panel capture loop (capture.sh), unless /data/asteroids/no-capture exists.
#   - A minute later, with SceneBoard still the same process, the running slot marked successful (slot_success), so
#     the bootloader stops spending its retries. HarmonyOS init panics and reboots when SceneBoard keeps crashing, so a
#     slot that gets this far boots.
TAG=after-boot
. /asteroids/boot/lib.sh
# Started by init on boot completed, or by svc/bootevents.sh when init never set it: whichever comes first runs.
[ -e /dev/asteroids-booted ] && { log "already ran this boot"; exit 0; }
: > /dev/asteroids-booted
log "desktop up (boot completed: $(param get bootevent.boot.completed 2>/dev/null | tr -d " \n"))"
sh /asteroids/boot/svc/cpu-tuning.sh
(
    until_ 1200 [ -d /sys/class/ieee80211/phy0 ] && log "$(/asteroids/bin/wowlan 0)"
) &
rm -f /dev/sheng-display-route-mode
chmod 666 $VIDEO_NODES
(
    # Apps' /storage/Users is a sandbox bind of one of two storage_daemon paths (appdata-sandbox.json): sharefs/docs for
    # ordinary apps (FILE_ACCESS_COMMON_DIR), nosharefs/docs for apps with ohos.permission.FILE_ACCESS_MANAGER (gid
    # file_manager) or FILE_CROSS_APP. Files' home page is a UIExtension of com.huawei.hmos.filemanager:sys/commonUI,
    # which takes the nosharefs one. storage_daemon binds Docs at nosharefs (currentUser/filemgr, a plain bind, as on
    # the donor): then nothing is done here. At sharefs it binds currentUser/other, which should be a sharefs mount of
    # Docs; with no sharefs in the kernel that is an empty directory, and Docs is bound over it here (one line each).
    # If storage_daemon made nothing (no /mnt/user: before the /mnt/data and /dev/urandom fixes of hmdfs-plan.md stage
    # 0), after 2 minutes the paths are made here, with the modes of the donor's storage_user_path.json.
    DOCS=/data/service/el2/100/hmdfs/account/files/Docs
    S=/mnt/user/100/sharefs/docs/currentUser
    N=/mnt/user/100/nosharefs/docs/currentUser
    mounted() { grep -q " $1 " /proc/1/mountinfo; }
    mkpath() {  # $1 and its parents up to /mnt, each made 0711 root
        [ -d $1 ] && return 0
        [ $1 = /mnt ] && return 1
        mkpath ${1%/*} && mkdir $1 && chmod 0711 $1
    }
    i=0
    until { mounted $S && mounted $N && [ -d $DOCS ]; } || [ $i -ge 60 ]; do sleep 2; i=$((i + 1)); done
    for U in $S $N; do
        if mounted $U; then how="over storage_daemon's mount of $(grep " $U " /proc/1/mountinfo | tail -1 | cut -d' ' -f4)"
        else how="storage_daemon made no mount in $((i * 2)) s; path made here"; fi
        if [ ! -d $DOCS ]; then log "user docs: $DOCS missing after $((i * 2)) s; $U not mounted"
        elif grep -q " ${DOCS#/data} $U " /proc/1/mountinfo; then log "user docs at $U: already mounted by storage_daemon"  # mountinfo's root is /data's fs
        # storage_daemon's sharefs view of Docs (override mount, our sharefs patch 0003): apps' access decided there by
        # owner, group and DEC grants. Binding ext4 over it would hide that (before stage 2 it was bound over).
        elif grep " $U " /proc/1/mountinfo | grep -q " - sharefs "; then log "user docs at $U: storage_daemon's sharefs view (DEC grants apply)"
        # With hmdfs (prep.d/42-hmdfs.sh, stage 3) storage_daemon binds hmdfs's device_view/local/files/Docs here, as on
        # the donor: the same Docs, through hmdfs (new files owned per hmdfs's rules); binding ext4 over it would bypass that.
        elif grep " $U " /proc/1/mountinfo | grep -q " - hmdfs "; then log "user docs at $U: storage_daemon's hmdfs view"
        elif ! mkpath $U; then log "user docs: mkdir $U failed ($how)"
        elif mount --bind $DOCS $U; then log "user docs mounted at $U ($how)"
        else log "user docs mount at $U failed ($how)"; fi
    done
) &
on() { grep -A1 '^plane\[' /sys/kernel/debug/dri/0/state | grep -q 'crtc=crtc'; }
if on; then log "display on"
else
    for i in 1 2 3 4 5 6 7 8 9 10; do
        /system/bin/begetctl start_service asteroids_display_wake >/dev/null 2>&1
        sleep 3
        on && break
    done
    on && log "display was off after boot completed; on after $i wake(s) (fallback)" || log "display still off after 10 wakes"
fi
[ -e /data/asteroids/no-capture ] || /system/bin/begetctl start_service asteroids_capture >/dev/null 2>&1
scene=$(pidof com.ohos.sceneboard)
sleep 60
if [ -n "$scene" ] && [ "$(pidof com.ohos.sceneboard)" = "$scene" ]; then
    /asteroids/bin/slot_success mark 2>&1 | while read -r l; do log "$l"; done
else
    log "SceneBoard restarted (was '$scene'); slot not marked"
fi
wait
