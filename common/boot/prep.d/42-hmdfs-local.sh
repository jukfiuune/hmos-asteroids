# Apps' hmdfs paths without hmdfs (gaps.md A6, interim until hmdfs local mode, stage 3). On one device, hmdfs's views
# of the account tree are the local tree under /data/service/el2/<user>/hmdfs/account (data/<bundle>, owned by each
# app), so that tree is bound where the views would be:
#   - merge_view: appspawn binds merge_view/data/<bundle> as the app's /data/storage/el2/distributedfiles. Without it
#     the bind fails (errno 2), the app gets an empty root 0711 directory and can't write (Notepad saved nothing
#     shared into it).
#   - device_view/local: @ohos.file.fs access(path, LOCAL) on a distributedfiles path checks
#     /mnt/hmdfs/<user>/account/device_view/local/data/<bundle>/... instead (file_api access_core.cpp); apps see
#     /mnt/hmdfs/<user> through their sandbox. Without it Notepad copies a shared photo in, then finds it "not exist"
#     and drops the note.
#   - non_account/merge_view: the app's /data/storage/el2/auth_groups, from the non_account tree, when there is one.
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
    log "hmdfs: user $u, local tree bound at:${b:- nothing} (interim, gaps.md A6)"
done
