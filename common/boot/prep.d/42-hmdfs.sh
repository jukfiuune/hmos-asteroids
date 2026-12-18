# hmdfs (OpenHarmony's fs/hmdfs, local mode; docs/hmdfs-plan.md, stage 3): loaded before HarmonyOS starts, so BMS
# finds /config/hmdfs when it writes each bundle's appid there at boot (merge_view/data/<bundle> is then owned by the
# app) and storage_daemon, with the donor's const.distributed_file_property.enabled=true, mounts each user's
# /data/service/el2/<user>/hmdfs/account and non_account at /mnt/hmdfs/<user>/... with the donor's options. appspawn
# binds merge_view/data/<bundle> as each app's /data/storage/el2/distributedfiles.
# /data/asteroids/no-hmdfs, or hmdfs.ko not loading, falls back to the stage-2 setup (gaps.md A6): the property bound
# false (storage_daemon mounts user storage without hmdfs) and the local tree bound where hmdfs's views would be.
if [ -e /data/asteroids/no-hmdfs ]; then why="/data/asteroids/no-hmdfs"
elif grep -q '^hmdfs ' /proc/modules || insmod $A/modules/hmdfs.ko 2>/tmp/hmdfs-insmod.err; then why=""
else why="hmdfs.ko not loaded: $(cat /tmp/hmdfs-insmod.err)"; fi
if [ -z "$why" ]; then
    log "storage: hmdfs loaded; storage_daemon mounts users' storage with it"
else
    log "storage: hmdfs off ($why); FALLBACK: distributed files off, local tree bound (gaps.md A6)"
    mount --bind $A/etc/distributed_file-off.para $R/system/etc/param/distributed_file.para ||
        log "distributed_file-off.para not bound: storage_daemon will try hmdfs and fail"
    # The local tree where hmdfs's views would be (on one device they are that tree):
    #   - merge_view: appspawn binds merge_view/data/<bundle> as the app's /data/storage/el2/distributedfiles. Without
    #     it the app gets an empty root 0711 directory and can't write (Notepad saved nothing shared into it).
    #   - device_view/local: @ohos.file.fs access(path, LOCAL) on a distributedfiles path checks
    #     /mnt/hmdfs/<user>/account/device_view/local/data/<bundle>/... (file_api access_core.cpp). Without it Notepad
    #     copies a shared photo in, then finds it "not exist" and drops the note.
    #   - non_account/merge_view: the app's /data/storage/el2/auth_groups.
    # M1 shares the root, so these mounts, made here, reach every namespace.
    for a in /data/service/el2/[0-9]*/hmdfs/account; do
        [ -d $a/data ] || continue
        u=${a#/data/service/el2/}; u=${u%%/*}
        b=""
        for v in account/merge_view:account account/device_view/local:account non_account/merge_view:non_account; do
            s=/data/service/el2/$u/hmdfs/${v#*:}; m=$R/mnt/hmdfs/$u/${v%%:*}
            [ -d $s ] || continue
            mkdir -p $m && mount --bind $s $m && b="$b ${v%%:*}"
        done
        log "hmdfs: user $u, local tree bound at:${b:- nothing} (fallback, gaps.md A6)"
    done
fi
