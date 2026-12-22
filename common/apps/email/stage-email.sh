#!/bin/bash
# The Email app with Gmail and others allowed (sign-email.sh's output on the build PC) on the phone (laptop; reached with
# ./port; docs/apps.md, "Email and Gmail"). The two re-signed packages go to /data/asteroids/email/AppEmail with the
# donor HAPs' hashes; prep.d/26-email.sh binds them over /system/app/AppEmail at every boot. --bind does the same at
# once, in init's mount namespace (which appspawn shares), and stops the app, which runs the patched copy when it is
# next opened.
#   stage-email.sh [build]     copy that build (default domains5) to the phone (bound from the next boot). The copy it
#                              replaces is kept as AppEmail.prev; what is bound now, and the running app, are untouched
#   stage-email.sh --bind      bind the staged copy over /system/app/AppEmail and stop the app
#   stage-email.sh --previous  swap the staged copy with AppEmail.prev, then --bind
#   stage-email.sh --unbind    undo the bind and stop the app (back to the donor's)
#   stage-email.sh --remove    undo the bind and delete both copies (with no copy, boots keep the donor's)
# Accounts and mail are the app's own data and stay in every case. Close the app before the ones that stop it.
set -e
cd "$(dirname "$0")/../../.."
. scripts/conf.sh
D=/data/asteroids/email/AppEmail
NS="nsenter -t 1 -m -- /asteroids/bin/busybox"
UNBIND="while $NS grep -q \" /system/app/AppEmail \" /proc/1/mountinfo; do $NS umount /system/app/AppEmail || break; done"
# The app's processes: com.huawei.hmos.email, email:backup, and com.huawei.hmos.exchange (ExchangeService.hap).
KILL="pkill -9 -f '^com.huawei.hmos.(email|exchange)'"
BIND="[ -f $D/AppEmail.hap ] && [ -f $D/ExchangeService.hap ] || { echo 'nothing staged'; exit; }; $UNBIND; $NS mount --bind $D /system/app/AppEmail && $KILL; $NS sha256sum /system/app/AppEmail/AppEmail.hap $D/AppEmail.hap"
F="AppEmail.hap ExchangeService.hap"
case $1 in
    --bind) ./port sh "$BIND"; exit 0 ;;
    --previous) ./port sh "[ -f $D.prev/AppEmail.hap ] || { echo 'no previous copy'; exit; }; mv $D $D.swap && mv $D.prev $D && mv $D.swap $D.prev; $BIND"
                exit 0 ;;
    --unbind) ./port sh "$UNBIND; $KILL; $NS sha256sum /system/app/AppEmail/AppEmail.hap"; exit 0 ;;
    --remove) ./port sh "$UNBIND; $KILL; rm -rf /data/asteroids/email; echo removed"; exit 0 ;;
    -*) echo "usage: stage-email.sh [build] | --bind | --previous | --unbind | --remove" >&2; exit 2 ;;
esac
T=$(mktemp -d)
trap 'rm -rf $T' EXIT
for f in $F; do pc_get $T apps/email/${1:-domains5}/$f; done
# The donor HAPs the patch was made from: prep.d/26-email.sh binds the copy only over those.
pc "cd donor/pura70proplus-7.0.0.107/x/system/system/app/AppEmail && sha256sum $F" > $T/donor.sha256
./port sh "rm -rf $D.new; mkdir -p $D.new && chmod 755 /data/asteroids/email $D.new"
for f in $F; do ./port put $T/$f $D.new/$f | tail -1; done
./port put $T/donor.sha256 /data/asteroids/email/donor.sha256 | tail -1
# A bind follows its directory when that is renamed. If AppEmail.prev is what is bound (staged twice since the last
# --bind), it stays, and the unused AppEmail goes instead.
./port sh "chmod 644 $D.new/* /data/asteroids/email/donor.sha256; if $NS grep -q '/AppEmail.prev /system/app/AppEmail ' /proc/1/mountinfo; then rm -rf $D; elif [ -d $D ]; then rm -rf $D.prev; mv $D $D.prev; fi; mv $D.new $D; ls -l $D $D.prev"
echo "staged; what runs now is unchanged (stage-email.sh --bind, or the next boot)"
