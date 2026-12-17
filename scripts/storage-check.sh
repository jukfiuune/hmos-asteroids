#!/bin/bash
# User storage, from the laptop (phone on USB), read-only: scripts/storage-check.sh (also run by scripts/health.sh)
#   - /mnt/data in init's namespace (prep.d/40-data.sh; without it storage_daemon's per-user dirs and mounts fail)
#   - init_main_user's result on this boot (sdc, in the kernel log while it lasts), and the early-service aborts on
#     /dev/urandom that made it wait 20 s (prep.d/50-devices.sh)
#   - storage_daemon's per-user folders (/mnt/user/100/..., /mnt/data/100) and the media FUSE mount
#   - Docs reachable at both sandbox sources, and which mechanism provides each (storage_daemon or booted.sh)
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
for p in sharefs nosharefs; do
    U=/mnt/user/100/$p/docs/currentUser
    n=$(grep -c " $U " $MI)
    if [ -d $I$U/Download ]; then
        case "$p:$n" in
            nosharefs:1) ok "Docs at $p: storage_daemon'"'"'s bind";;
            sharefs:2) ok "Docs at $p: booted.sh'"'"'s bind over storage_daemon'"'"'s (no sharefs)";;
            *:1) ok "Docs at $p: one bind (booted.sh made the path: storage_daemon made none)";;
            *) bad "Docs at $p: $n mounts stacked";;
        esac
    else bad "Docs not reachable at $U ($n mounts)"; fi
done
grep -a "user docs" /data/local/tmp/asteroids-boot.log | sed "s/^/    /"
' 40
