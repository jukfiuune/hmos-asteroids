#!/bin/bash
# User storage, from the laptop (phone on USB), read-only: scripts/storage-check.sh (also run by scripts/health.sh)
#   - /mnt/data in init's namespace (prep.d/40-data.sh; without it storage_daemon's per-user dirs and mounts fail)
#   - init_main_user's result on this boot (sdc, in the kernel log while it lasts), and the early-service aborts on
#     /dev/urandom that made it wait 20 s (prep.d/50-devices.sh)
#   - storage_daemon's per-user folders (/mnt/user/100/..., /mnt/data/100) and the media FUSE mount
#   - Docs reachable at both sandbox sources, and which mechanism provides each (storage_daemon or booted.sh)
#   - sharefs loaded and mounted at /mnt/share/100 with BMS's appids (stage 1)
#   - app-to-app share (docs/storage.md, "Sharing between apps"): apps' el2/distributedfiles (hmdfs merge_view, where
#     Notepad stores what is shared into it) and /dev/dec (sandbox_manager's per-app grant of Docs files)
#   - the file index behind Files' category views and one line per view (gaps.md A10)
# Each line starts with ok or a "!" for something to look at. docs/hmdfs-plan.md, stage 0.
cd "$(dirname "$0")/.."
python3 scripts/m0net.py sh '
I=/proc/1/root
MI=/proc/1/mountinfo
ok() { echo "ok  storage: $*"; }
bad() { echo "!   storage: $*"; }
[ -d $I/mnt/data ] && ok "/mnt/data present" || bad "/mnt/data missing in init'"'"'s namespace"
r=$(dmesg | grep -a "fscrypt cmd: init_main_user" | tail -1 | sed "s/.*fscrypt cmd: //")
t=$(dmesg | grep -a "Execute command \"init_main_user" | tail -1 | sed "s/.*took //")
case "$r" in
    *success*) ok "init_main_user: success${t:+, took $t}";;
    "") ok "init_main_user: not in the kernel log any more (rotated)";;
    *) bad "init_main_user: $r${t:+, took $t}";;
esac
a=$(grep -l "random_device failed to open /dev/urandom" $(ls -t /data/log/faultlog/temp/cppcrash-* 2>/dev/null | head -30) 2>/dev/null |
    while read f; do [ $(( $(date +%s) - $(stat -c %Y $f) )) -lt $(cut -d. -f1 /proc/uptime) ] && echo $f; done | wc -l)
[ "$a" = 0 ] && ok "no /dev/urandom aborts since boot" || bad "$a processes aborted on /dev/urandom since boot"
miss=""
for d in mnt/user/100/nosharefs/appdata/el1/base mnt/user/100/nosharefs/appdata/el2/base mnt/user/100/currentUser/filemgr \
         mnt/user/100/currentUser/other mnt/data/100 mnt/hmdfs/100/account; do
    [ -d $I/$d ] || miss="$miss /$d"
done
[ -z "$miss" ] && ok "per-user folders present" || bad "per-user folders missing:$miss"
grep -q " /mnt/user/100/nosharefs/appdata/el1/base " $MI && ok "appdata el1 bound (storage_daemon)" ||
    bad "appdata el1 not bound at /mnt/user/100/nosharefs/appdata/el1/base"
grep -q " /mnt/data/100/media_fuse/Photo .* fuse" $MI && ok "media FUSE mounted" || bad "media FUSE not mounted at /mnt/data/100/media_fuse/Photo"
if grep -q "^sharefs " /proc/modules; then
    m=$(grep " /mnt/share/100 " $MI | grep " - sharefs ")
    a=$(ls /sys/kernel/config/sharefs 2>/dev/null | wc -l)
    [ -n "$m" ] && ok "sharefs at /mnt/share/100 ($(echo "$m" | sed "s/.* - sharefs [^ ]* //"); $a bundle appids in /config/sharefs)" ||
        bad "sharefs loaded but /mnt/share/100 is not a sharefs mount"
    o=$(stat -c %u $I/mnt/share/100/com.droi.tong 2>/dev/null)
    case "$o" in 20000000|"") bad "sharefs: com.droi.tong shown as uid ${o:-?} (no appid from BMS)";; *) ok "sharefs: bundle dirs owned per app (com.droi.tong uid $o)";; esac
elif [ -e /data/asteroids/no-sharefs ]; then ok "sharefs off (/data/asteroids/no-sharefs)"
else bad "sharefs not loaded (/asteroids/modules/sharefs.ko)"; fi
grep -q " /config .* - configfs " /proc/$(pidof foundation | cut -d" " -f1)/mountinfo && ok "configfs visible to foundation (system sandbox)" ||
    bad "foundation sees no configfs at /config (BMS cannot write bundle ids)"
# hmdfs local mode (prep.d/42-hmdfs.sh, docs/hmdfs-plan.md stage 3): storage_daemon mounts account (as the donor, with
# no_delete_name=.remote_share), non_account and the cloud view; BMS writes the appid of each bundle to /config/hmdfs.
if grep -q "^hmdfs " /proc/modules; then
    for m in account:no_delete_name=.remote_share non_account:merge_enable cloud:merge_disable; do
        o=$(grep " /mnt/hmdfs/100/${m%%:*} hmdfs " /proc/1/mounts | head -1)
        case "$o" in
            *"${m#*:}"*) ok "hmdfs: /mnt/hmdfs/100/${m%%:*} mounted ($(echo "$o" | cut -d" " -f4 | tr , "\n" | grep -E "^(insensitive|merge_enable|merge_disable|no_delete_name=.*)$" | tr "\n" " "))";;
            "") bad "hmdfs: /mnt/hmdfs/100/${m%%:*} not mounted";;
            *) bad "hmdfs: /mnt/hmdfs/100/${m%%:*} mounted without ${m#*:}";;
        esac
    done
    a=$(ls /sys/kernel/config/hmdfs 2>/dev/null | wc -l)
    [ -d $I/mnt/hmdfs/100/account/merge_view/data ] && [ -d $I/mnt/hmdfs/100/account/cloud_merge_view/files ] &&
        ok "hmdfs: merge_view and cloud_merge_view present; $a bundle appids in /config/hmdfs" ||
        bad "hmdfs: merge_view/data or cloud_merge_view/files missing ($a appids in /config/hmdfs)"
    o=$(stat -c %u $I/mnt/hmdfs/100/account/merge_view/data/com.huawei.hmos.notepad 2>/dev/null)
    case "$o" in 20000000|"") bad "hmdfs: Notepad folder in merge_view owned by ${o:-?} (no appid from BMS)";;
        *) ok "hmdfs: app folders in merge_view owned per app (Notepad uid $o)";; esac
elif [ -d $I/mnt/hmdfs/100/account/merge_view/data ]; then
    ok "app el2/distributedfiles backed: merge_view is the local tree bound by prep.d/42-hmdfs.sh (hmdfs off: FALLBACK, gaps.md A6)"
else bad "app el2/distributedfiles is an empty root dir (no hmdfs merge_view): apps cannot save there, the Notepad share-in saves nothing (gaps.md A6)"; fi
[ -c $I/dev/dec ] && ok "/dev/dec: dec.ko (stand-in, gaps.md A7) owner $(stat -c %u $I/dev/dec); ioctls by command: $(cat /sys/module/dec/parameters/stats 2>/dev/null)" ||
    bad "no /dev/dec: a Docs URI grant gives no access, the app reads Docs by file mode only; 0660 files fail (DroiTong APK, Notepad: EACCES) (gaps.md A7)"
for p in sharefs nosharefs; do
    U=/mnt/user/100/$p/docs/currentUser
    # Mounts stacked at $U on the visible path only: with the root shared (M1), the storage_daemon self-bind of the docs
    # dir puts a shadow copy of each mount under it too, which no process sees.
    n=$(awk -v D=${U%/*} -v U=$U "{ par[\$1] = \$2; mp[\$1] = \$5 }
        END { for (i in mp) if (mp[i] == D) atd[i] = 1
              for (i in atd) if (par[i] in atd) cov[par[i]] = 1
              for (i in atd) if (!(i in cov)) cur = i
              n = 0; do { f = 0; for (i in mp) if (mp[i] == U && par[i] == cur) { n++; cur = i; f = 1; break } } while (f)
              print n }" $MI)
    if [ -d $I$U/Download ]; then
        case "$p:$n" in
            nosharefs:1) f=$(grep " $U " $MI | head -1 | sed "s/.* - \([^ ]*\) .*/\1/")
                ok "Docs at $p: storage_daemon'"'"'s bind ($f)";;
            sharefs:2) f=$(grep " $U " $MI | head -1 | sed "s/.* - \([^ ]*\) .*/\1/")
                ok "Docs at $p: booted.sh'"'"'s bind over storage_daemon'"'"'s $f mount (same Docs; sharefs has no override, gaps.md A7)";;
            sharefs:1) f=$(grep " $U " $MI | head -1 | sed "s/.* - \([^ ]*\) .*/\1/")
                [ "$f" = sharefs ] && ok "Docs at $p: storage_daemon'"'"'s sharefs view (apps other than owner and group by DEC grant, gaps.md A7)" ||
                    ok "Docs at $p: one $f mount (booted.sh made the path: storage_daemon made none)";;
            *:1) ok "Docs at $p: one bind (booted.sh made the path: storage_daemon made none)";;
            *) bad "Docs at $p: $n mounts stacked";;
        esac
    else bad "Docs not reachable at $U ($n mounts)"; fi
done
# Writes through the apps view of Docs (sharefs patch 0004): a browser download is a create in Download/<bundle>.
# Root makes and removes a probe file in Download through the view; it is created as the lower folder owner.
V=$I/mnt/user/100/sharefs/docs/currentUser/Download
if grep -q " /mnt/user/100/sharefs/docs/currentUser .* - sharefs " $MI; then
    f=$V/.storage-check-probe
    if echo probe > $f 2>/dev/null; then
        o=$(stat -c %u:%g $f); rm -f $f
        [ -e $f ] && bad "Docs view: probe created as $o but not removed (unlink through sharefs)" ||
            ok "Docs view: create and delete work (new files owned $o, as the folder owner $(stat -c %u:%g $V))"
    else bad "Docs view: cannot create in Download through sharefs (no write ops: browser downloads fail, gaps.md A7)"; fi
fi
# The file index of the category views of Files (Downloads, Audio, Documents...) and recent files query (gaps.md A10):
# file_monitor_service (boot, SA 66070; sa_main names the process after it) scans Docs once into the per-user index
# (/data/service/el2/<user>/file_monitor_service/files_sqlite.db, written by index_insert_service, SA 66074) and follows
# changes with fanotify (a /data-wide mark), resolving each event with open_by_handle_at: CONFIG_FANOTIFY and
# CONFIG_FHANDLE. The per-view counts are checked from the laptop below.
F=$I/data/service/el1/public/file_monitor_service
p=$(for c in /proc/[0-9]*/cmdline; do case "$(tr "\0" " " < $c 2>/dev/null)" in file_monitor_service*) echo $c;; esac; done | head -1)
[ -n "$p" ] && ok "file index: file_monitor_service runs" ||
    bad "file index: file_monitor_service not running (Files category views empty, gaps.md A10)"
for d in $F $I/data/service/el2/public/file_monitor_service/database $I/data/service/el2/public/file_monitor_service/content_share; do
    [ "$(stat -c %u $d 2>/dev/null)" = 1008 ] || bad "file index: $d missing or not user_data_rw (its boot job did not run)"
done
db=$(stat -c %s $I/data/service/el2/100/file_monitor_service/files_sqlite.db 2>/dev/null)
[ -n "$db" ] && ok "file index: user 100 index $db bytes" || bad "file index: no index for user 100 (nothing indexed yet)"
k=$(zcat /proc/config.gz | grep -c -E "^CONFIG_(FANOTIFY|FHANDLE)=y")
[ "$k" = 2 ] && ok "file index: kernel has fanotify and open_by_handle_at (new files follow live)" ||
    bad "file index: kernel lacks CONFIG_FANOTIFY or CONFIG_FHANDLE: the index keeps its first scan, new files stay out of the category views (gaps.md A10)"
# Wallpaper and theme sets (gaps.md A9): SceneBoard refuses them (110012 "not find userThemeList") with no activated theme.
T=$I/data/service/el1/public/themes/100
[ -n "$(find $T/a/system $T/b/system -mindepth 1 2>/dev/null | head -1)" ] && ok "themes: an activated theme for user 100 (wallpaper sets can succeed)" ||
    bad "themes: no activated theme for user 100 (a/system and b/system empty): wallpaper sets fail \"Unable to apply\" (gaps.md A9)"
grep -a "user docs" /data/local/tmp/asteroids-boot.log | sed "s/^/    /"
' 40
# The category views of Files (gaps.md A10), one line each: the files of each view in the index the views query
# (a copy of it, read here with sqlite3), against the same files on disk (Docs, hidden files and folders left out).
if command -v sqlite3 >/dev/null; then
    T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
    for f in files_sqlite.db files_sqlite.db-wal; do
        python3 scripts/m0net.py get /data/service/el2/100/file_monitor_service/$f "$T/$f" >/dev/null 2>&1 || : > "$T/$f"
    done
    disk=$(python3 scripts/m0net.py sh 'cd /data/service/el2/100/hmdfs/account/files/Docs && find . -type f ! -path "*/.*" | tr A-Z a-z' 30)
    view() {  # view <name> <sql condition> <regex for the disk list>
        local i d
        i=$(sqlite3 "$T/files_sqlite.db" "select count(*) from file_info where isFile=1 and path not like '%/Docs/.%' and fileName not like '.%' and ($2);" 2>/dev/null)
        d=$(printf '%s\n' "$disk" | grep -c -E "$3")
        if [ -n "$i" ] && [ "$i" = "$d" ]; then echo "ok  storage: Files view $1: $i files in the index, as on disk"
        else echo "!   storage: Files view $1: ${i:-no index} in the index, $d on disk (gaps.md A10)"; fi
    }
    A="m4a|mp3|aac|flac|wav|ogg|amr|opus"; P="jpg|jpeg|png|gif|webp|heic|heif|bmp"; V="mp4|mkv|mov|3gp|webm|avi"
    D="pdf|doc|docx|xls|xlsx|ppt|pptx|txt|md|epub|rtf|csv"
    sq() { echo "lower(suffix) in ('$(echo $1 | sed "s/|/','/g")')"; }
    view Downloads "path like '%/Docs/Download/%'" "^\./download/"
    view Audio "$(sq $A)" "\.($A)$"
    view Images "$(sq $P)" "\.($P)$"
    view Videos "$(sq $V)" "\.($V)$"
    view Documents "$(sq $D)" "\.($D)$"
else echo "!   storage: Files views: no sqlite3 on this laptop, per-view index counts not checked"; fi
