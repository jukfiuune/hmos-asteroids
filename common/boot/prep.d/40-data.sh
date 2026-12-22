# Things in /data and the root's RAM directories that HarmonyOS's services expect before they start.
D=/data/local
mkdir -p $D/tmp
# The boot animation's frames, where bootanimation_custom_config.json points.
cmp -s $A/etc/bootpic.zip $D/bootpic.zip || cp $A/etc/bootpic.zip $D/bootpic.zip
# Log files written by services that can't create files in /data/local/tmp themselves, with their owners: the boot
# animation and render_service, the battery and power HDI publishers (power_host), the USB one (usb_host),
# sheng's Wi-Fi category preload, the audio and sensor checks (shell), the bundle installer (system).
for f in bootanimation-adapter.log:0:0:666 render-stderr.log:0:0:666 render-mesa.log:0:0:666 \
         sheng-battery-hdi.txt:3025:3025:600 asteroids-power-hdi.txt:3025:3025:600 asteroids-thermal-hdi.txt:3025:3025:600 asteroids-usb-hdi.txt:3023:3023:600 sheng-wifi-category-v134.txt:0:0:666 \
         audio-check.txt:2000:2000:644 audio-rec.txt:2000:2000:644 rec-mic.wav:2000:2000:644 rec-call.wav:2000:2000:644 \
         sensor-check.txt:2000:2000:644 asteroids-bundle.txt:1000:1000:644 asteroids-install.list:1000:1000:644; do
    IFS=: read n u g m <<E
$f
E
    [ -e $D/tmp/$n ] || : > $D/tmp/$n
    chown $u:$g $D/tmp/$n && chmod $m $D/tmp/$n
done
: > $D/tmp/bootanimation-adapter.log; : > $D/tmp/render-stderr.log; : > $D/tmp/render-mesa.log
# UBWC screen buffers (gaps L15): composer_host (3036) and render_service (group 3036) leave a failed-* marker here
# when the display or Turnip refuses a UBWC buffer; the allocator then hands out linear ones. Markers stay until removed
# by hand (scripts/health.sh shows them). /data/asteroids/no-ubwc turns UBWC off.
mkdir -p /data/asteroids/ubwc && chown 3036:3036 /data/asteroids/ubwc && chmod 0775 /data/asteroids/ubwc
# Android container video (gaps L22): anco_service_broker (5557) leaves unsupported-<format> here when the guest
# queues a buffer format gralloc_priv.cpp does not convert (the frame is lost); scripts/health.sh shows them.
mkdir -p /data/asteroids/anco-video && chown 5557:5557 /data/asteroids/anco-video && chmod 0755 /data/asteroids/anco-video
# User storage without hmdfs: storage_daemon creates children of /storage/media with a plain mkdir.
mkdir -p $R/storage/media && chmod 0711 $R/storage/media
# configfs on /config comes from init.cfg's own pre-init mount: M1 shares the root before the handoff, so it reaches
# the system sandbox, where BMS writes the bundle ids to /config/sharefs (docs/gaps.md F1; until 2026-12-18 mounted here).
# sharefs (OpenHarmony's, /asteroids/modules/sharefs.ko; stage 1): storage_daemon mounts /data/service/el2/<user>/share
# at /mnt/share/<user> with it (each app's /data/storage/el2/share, read-only r/ and read-write rw/ directories of
# files shared to that app). Loaded before HarmonyOS starts, so BMS finds /config/sharefs when it writes each bundle's
# id there (every boot, BundleDataMgr::RestoreUidAndGid); without the ids every bundle directory shows as uid
# <user>*200000. /data/asteroids/no-sharefs turns it off.
# dec.ko: the /dev/dec stand-in (docs/hmdfs-plan.md, stage 2). sandbox_manager (uid sandbox_manager) and appspawn (root)
# push per-app path grants into it; sharefs's Docs view (storage_daemon's override mount) lets other apps in only
# through them. Without the node they log "Mac not enable, default success" and grants change nothing (gaps.md A7).
# Loaded before sharefs, which looks it up per access. /data/asteroids/no-dec keeps it out (Docs then read-only by mode
# for other apps).
if [ -e /data/asteroids/no-dec ]; then log "storage: dec off (/data/asteroids/no-dec)"
elif grep -q '^dec ' /proc/modules || insmod $A/modules/dec.ko 2>/tmp/dec-insmod.err; then
    # M1's hotplug helper is gone by now and ueventd makes the node only later (root 0660 before its rule from
    # ueventd-asteroids.config applies); sandbox_manager checks the node once when it starts: made here, owned by it.
    [ -c /dev/dec ] || mknod /dev/dec c $(tr : ' ' < /sys/class/misc/dec/dev)
    if [ -c /dev/dec ] && chown 3076:3076 /dev/dec && chmod 0660 /dev/dec; then log "storage: dec loaded, /dev/dec for sandbox_manager"
    else log "storage: dec loaded but /dev/dec not usable ($(ls -l /dev/dec 2>&1))"; fi
else log "storage: dec not loaded ($(cat /tmp/dec-insmod.err)); Docs grants change nothing"; fi
if [ -e /data/asteroids/no-sharefs ]; then log "storage: sharefs off (/data/asteroids/no-sharefs); /mnt/share stays a plain directory"
elif grep -q '^sharefs ' /proc/modules; then log "storage: sharefs already loaded"
elif insmod $A/modules/sharefs.ko 2>/tmp/sharefs-insmod.err; then log "storage: sharefs loaded"
else log "storage: sharefs not loaded ($(cat /tmp/sharefs-insmod.err)); /mnt/share stays a plain directory"; fi
# /mnt/data: the donor's init makes it in its first stage, which M1 replaces (M1 puts a fresh tmpfs on the root's /mnt).
# storage_daemon makes /mnt/data/<user> and its children (cloud, media_fuse, hmdfs) and the init cfgs mkdir
# /mnt/data/external and others, none recursively: without it the media FUSE mount, the appdata dirs
# (PrepareAppdataDir stops at /mnt/data/100) and the Android container's HO_MEDIA mount fail (docs/hmdfs-plan.md).
if mkdir -m 0711 $R/mnt/data 2>/dev/null; then log "storage: /mnt/data made"
elif [ -d $R/mnt/data ]; then log "storage: /mnt/data already there"
else log "storage: /mnt/data not made"; fi
# sheng's database key store (libdbkeys.so) keeps each system UID's keys in its own 0700 directory.
K=/data/service/el1/public/database/.sheng-dbkeys
mkdir -p $K && chmod 0711 $K
while IFS=: read -r name pass uid gid rest; do
    case "$uid" in ""|*[!0-9]*) continue;; esac
    [ "$uid" -lt 10000 ] || continue
    mkdir -p $K/$uid && chown $uid:$gid $K/$uid && chmod 0700 $K/$uid
done < $R/system/etc/passwd
