# Apps' /data/storage/el2/distributedfiles without hmdfs (gaps.md A6, interim until hmdfs local mode, stage 3).
# appspawn binds /mnt/hmdfs/<user>/account/merge_view/data/<bundle> there; hmdfs's merge view of one device is the
# local tree under /data/service/el2/<user>/hmdfs/account (data/<bundle>, owned by each app), so that tree is bound at
# merge_view. Without it the bind fails (errno 2) and the app gets an empty root 0711 directory it can't write: Notepad
# saves nothing shared into it. M1 shares the root, so this mount made here reaches every namespace.
for a in /data/service/el2/[0-9]*/hmdfs/account; do
    [ -d $a/data ] || continue
    u=${a#/data/service/el2/}; u=${u%%/*}
    m=$R/mnt/hmdfs/$u/account/merge_view
    if mkdir -p $m && mount --bind $a $m; then log "hmdfs: user $u merge_view bound to the local tree (interim, gaps.md A6)"
    else log "hmdfs: user $u merge_view not bound: apps' el2/distributedfiles stays empty"; fi
done
