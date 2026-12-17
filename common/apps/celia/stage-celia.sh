#!/bin/bash
# Celia Keyboard with Bulgarian (sign-celia.sh's output on the build PC) on the phone, for testing (laptop; reached
# with ./port; docs/apps.md, "Celia Keyboard languages"). The four re-signed packages go to
# /data/asteroids/celia/CeliaKeyboard with the donor HAP's hash; prep.d/25-celia.sh binds them over
# /system/app/CeliaKeyboard at every boot. --bind does the same at once, in init's mount namespace (which appspawn
# shares), and restarts Celia, which then runs the patched HAP under its existing install record. BMS refuses the
# same packages as an update install (9568344, "signature verify failed in capability list":
# install_list_capability.json pins Celia to Huawei's signature), so the bind is the way they run.
#   stage-celia.sh            copy the packages to the phone (bound from the next boot)
#   stage-celia.sh --bind     bind them over /system/app/CeliaKeyboard and restart Celia
#   stage-celia.sh --unbind   undo the bind and restart Celia (back to the donor's HAP)
#   stage-celia.sh --remove   undo the bind and delete the staged copy (with no copy, boots keep the donor's)
set -e
cd "$(dirname "$0")/../../.."
. scripts/conf.sh
D=/data/asteroids/celia/CeliaKeyboard
NS="nsenter -t 1 -m -- /asteroids/bin/busybox"
# Every bind over the directory (a stale one would keep a deleted copy in place), then Celia restarted.
UNBIND="while $NS grep -q \" /system/app/CeliaKeyboard \" /proc/self/mountinfo; do $NS umount /system/app/CeliaKeyboard || break; done"
KILL="pkill -9 -f com.huawei.hmos.inputmethod:inputMethod"
case $1 in
    --bind) ./port sh "$UNBIND; $NS mount --bind $D /system/app/CeliaKeyboard && $KILL; $NS ls -l /system/app/CeliaKeyboard"
            exit 0 ;;
    --unbind) ./port sh "$UNBIND; $KILL; sha256sum /hmos-root/system/app/CeliaKeyboard/*.hap"
              exit 0 ;;
    --remove) ./port sh "$UNBIND; $KILL; rm -rf /data/asteroids/celia; echo removed"
              exit 0 ;;
esac
T=$(mktemp -d)
trap 'rm -rf $T' EXIT
F="CeliaKeyboard.hap previewscanHap.hap clipboardHap-default-release-signed.hap skin-default-release-signed.hsp"
for f in $F; do pc_get $T apps/celia/CeliaKeyboard/$f; done
# The donor HAP the patch was made from: prep.d/25-celia.sh binds the copy only over that one.
pc "sha256sum donor/pura70proplus-7.0.0.107/x/system/system/app/CeliaKeyboard/CeliaKeyboard.hap" | cut -d' ' -f1 > $T/donor.sha256
./port sh "mkdir -p $D.new && chmod 755 /data/asteroids/celia $D.new"
for f in $F; do ./port put $T/$f $D.new/$f | tail -1; done
./port put $T/donor.sha256 /data/asteroids/celia/donor.sha256 | tail -1
./port sh "$UNBIND; chmod 644 $D.new/* /data/asteroids/celia/donor.sha256; rm -rf $D; mv $D.new $D; ls -l $D"
echo "staged; not bound (stage-celia.sh --bind, or the next boot)"
