#!/bin/bash
# Celia Keyboard with Bulgarian (sign-celia.sh's output on the build PC) on the phone, for testing (laptop; reached
# with ./port). NOT a working install: see docs/apps.md, "Celia Keyboard languages". The four re-signed packages go to
# /data/asteroids/celia/CeliaKeyboard; --bind mounts that directory over /system/app/CeliaKeyboard in init's mount
# namespace (which appspawn shares), so Celia's next start (it is killed here) runs the patched HAP under its
# existing install record; nothing survives a reboot. BMS refuses the same packages as an update install
# (9568344, "signature verify failed in capability list": install_list_capability.json pins Celia to Huawei's
# signature), so the bind is the only way they run.
#   stage-celia.sh            copy the packages to the phone
#   stage-celia.sh --bind     bind them over /system/app/CeliaKeyboard and restart Celia
#   stage-celia.sh --unbind   undo the bind and restart Celia (back to the donor's HAP)
#   stage-celia.sh --remove   undo the bind and delete the staged copy
set -e
cd "$(dirname "$0")/../../.."
. scripts/conf.sh
D=/data/asteroids/celia/CeliaKeyboard
NS="nsenter -t 1 -m -- /asteroids/bin/busybox"
KILL="pkill -9 -f com.huawei.hmos.inputmethod:inputMethod"
case $1 in
    --bind) ./port sh "$NS mount --bind $D /system/app/CeliaKeyboard && $KILL; $NS ls -l /system/app/CeliaKeyboard"
            exit 0 ;;
    --unbind) ./port sh "$NS umount /system/app/CeliaKeyboard; $KILL; sha256sum /hmos-root/system/app/CeliaKeyboard/*.hap"
              exit 0 ;;
    --remove) ./port sh "$NS umount /system/app/CeliaKeyboard 2>/dev/null && $KILL; rm -rf /data/asteroids/celia; echo removed"
              exit 0 ;;
esac
T=$(mktemp -d)
trap 'rm -rf $T' EXIT
F="CeliaKeyboard.hap previewscanHap.hap clipboardHap-default-release-signed.hap skin-default-release-signed.hsp"
for f in $F; do pc_get $T apps/celia/CeliaKeyboard/$f; done
./port sh "mkdir -p $D.new && chmod 755 /data/asteroids/celia $D.new"
for f in $F; do ./port put $T/$f $D.new/$f | tail -1; done
./port sh "chmod 644 $D.new/*; rm -rf $D; mv $D.new $D; ls -l $D"
