# Things in /data and the root's RAM directories that HarmonyOS's services expect before they start.
D=/data/local
mkdir -p $D/tmp
# The boot animation's frames, where bootanimation_custom_config.json points.
cmp -s $A/etc/bootpic.zip $D/bootpic.zip || cp $A/etc/bootpic.zip $D/bootpic.zip
# Log files written by services that can't create files in /data/local/tmp themselves, with their owners: the boot
# animation and render_service, the battery and power HDI publishers (power_host), sheng's Wi-Fi category preload,
# the audio and sensor checks (shell), the bundle installer (system).
for f in bootanimation-adapter.log:0:0:666 render-stderr.log:0:0:666 render-mesa.log:0:0:666 \
         sheng-battery-hdi.txt:3025:3025:600 asteroids-power-hdi.txt:3025:3025:600 asteroids-thermal-hdi.txt:3025:3025:600 sheng-wifi-category-v134.txt:0:0:666 \
         audio-check.txt:2000:2000:644 audio-rec.txt:2000:2000:644 rec-mic.wav:2000:2000:644 rec-call.wav:2000:2000:644 \
         sensor-check.txt:2000:2000:644 asteroids-bundle.txt:1000:1000:644 asteroids-install.list:1000:1000:644; do
    IFS=: read n u g m <<E
$f
E
    [ -e $D/tmp/$n ] || : > $D/tmp/$n
    chown $u:$g $D/tmp/$n && chmod $m $D/tmp/$n
done
: > $D/tmp/bootanimation-adapter.log; : > $D/tmp/render-stderr.log; : > $D/tmp/render-mesa.log
# User storage without hmdfs: storage_daemon creates children of /storage/media with a plain mkdir.
mkdir -p $R/storage/media && chmod 0711 $R/storage/media
# configfs at the root's /config before the handoff. The donor's init.cfg mounts it in pre-init, but HarmonyOS init
# runs chrooted into this tree while "/" holds an rbind copy of it (M1's handoff), and once init's sandbox code has
# re-entered the namespace (setns) its root is that copy: pre-init's mount, made on this tree, isn't in it. The
# system sandbox (samgr, foundation, bms_broker) then binds an empty /config. BMS can't write the bundle ids to
# /config/sharefs and /config/hmdfs, and storage_daemon.cfg's later mount reaches only init's own view. Mounted
# here, before the rbind, it is in both trees (docs/hmdfs-plan.md, stage 1).
if mount -t configfs -o nodev,noexec,nosuid none $R/config; then log "storage: configfs on /config"
else log "storage: configfs not mounted on /config (BMS's /config/sharefs ids will be missing)"; fi
# sharefs (OpenHarmony's, /asteroids/modules/sharefs.ko; stage 1): storage_daemon mounts /data/service/el2/<user>/share
# at /mnt/share/<user> with it (each app's /data/storage/el2/share, read-only r/ and read-write rw/ directories of
# files shared to that app). Loaded before HarmonyOS starts, so BMS finds /config/sharefs when it writes each bundle's
# id there (every boot, BundleDataMgr::RestoreUidAndGid); without the ids every bundle directory shows as uid
# <user>*200000. /data/asteroids/no-sharefs turns it off.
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
