#!/bin/bash
# The Email app with Gmail allowed (sign-email.sh's output on the build PC) on the phone (laptop; reached with ./port;
# docs/apps.md, "Email and Gmail"). The two re-signed packages go to /data/asteroids/email/AppEmail with the donor
# HAPs' hashes; prep.d/26-email.sh binds them over /system/app/AppEmail at every boot. --bind does the same at once, in
# init's mount namespace (which appspawn shares), and stops the app, which runs the patched copy when it is next opened.
#   stage-email.sh            copy the packages to the phone (bound from the next boot)
#   stage-email.sh --bind     bind them over /system/app/AppEmail and stop the app
#   stage-email.sh --unbind   undo the bind and stop the app (back to the donor's)
#   stage-email.sh --remove   undo the bind and delete the staged copy (with no copy, boots keep the donor's)
# Accounts and mail are the app's own data and stay in every case.
set -e
cd "$(dirname "$0")/../../.."
. scripts/conf.sh
D=/data/asteroids/email/AppEmail
NS="nsenter -t 1 -m -- /asteroids/bin/busybox"
UNBIND="while $NS grep -q \" /system/app/AppEmail \" /proc/1/mountinfo; do $NS umount /system/app/AppEmail || break; done"
# The app's processes: com.huawei.hmos.email, email:backup, and com.huawei.hmos.exchange (ExchangeService.hap).
KILL="pkill -9 -f '^com.huawei.hmos.(email|exchange)'"
F="AppEmail.hap ExchangeService.hap"
case $1 in
    --bind) ./port sh "[ -f $D/AppEmail.hap ] && [ -f $D/ExchangeService.hap ] || { echo 'nothing staged'; exit; }; $UNBIND; $NS mount --bind $D /system/app/AppEmail && $KILL; $NS sha256sum /system/app/AppEmail/AppEmail.hap $D/AppEmail.hap"
            exit 0 ;;
    --unbind) ./port sh "$UNBIND; $KILL; $NS sha256sum /system/app/AppEmail/AppEmail.hap"
              exit 0 ;;
    --remove) ./port sh "$UNBIND; $KILL; rm -rf /data/asteroids/email; echo removed"
              exit 0 ;;
    "") ;;
    *) echo "usage: stage-email.sh [--bind|--unbind|--remove]" >&2; exit 2 ;;
esac
T=$(mktemp -d)
trap 'rm -rf $T' EXIT
for f in $F; do pc_get $T apps/email/AppEmail/$f; done
# The donor HAPs the patch was made from: prep.d/26-email.sh binds the copy only over those.
pc "cd donor/pura70proplus-7.0.0.107/x/system/system/app/AppEmail && sha256sum $F" > $T/donor.sha256
./port sh "rm -rf $D.new; mkdir -p $D.new && chmod 755 /data/asteroids/email $D.new"
for f in $F; do ./port put $T/$f $D.new/$f | tail -1; done
./port put $T/donor.sha256 /data/asteroids/email/donor.sha256 | tail -1
./port sh "$UNBIND; chmod 644 $D.new/* /data/asteroids/email/donor.sha256; rm -rf $D; mv $D.new $D; ls -l $D"
echo "staged; not bound (stage-email.sh --bind, or the next boot)"
