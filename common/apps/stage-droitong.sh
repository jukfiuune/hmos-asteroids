#!/bin/bash
# Installs DroiTong (sign-droitong.sh's output on the build PC) on the phone (laptop; HarmonyOS running, reached with
# ./port): the HAP into /data/local/tmp/asteroids-apps/droitong and that directory listed for asteroids_bundle
# (common/boot/svc/bundle-install.sh, uid system, which runs bm install), which is started here. No reboot needed; the
# container itself needs stage-anco.sh and a reboot. The HAP's debug profile is bound to the phone's UDID
# (tools/asteroids-signing/udid on the build PC): an install refused for its profile means that file is not this phone's.
#   stage-droitong.sh
set -e
cd "$(dirname "$0")/../.."
. scripts/conf.sh
T=$(mktemp -d)
trap 'rm -rf $T' EXIT
pc_get $T apps/droitong-signed.hap
D=/data/local/tmp/asteroids-apps/droitong
./port sh "mkdir -p $D && chmod 755 /data/local/tmp/asteroids-apps $D && rm -f $D/*.hap"
./port put $T/droitong-signed.hap $D/droitong-signed.hap | tail -1
./port sh "chmod 644 $D/droitong-signed.hap; echo $D >> /data/local/tmp/asteroids-install.list;
    : > /data/local/tmp/asteroids-bundle.txt; chroot /hmos-root /system/bin/begetctl start_service asteroids_bundle
    i=0; while [ \$i -lt 60 ] && ! grep -q '^done' /data/local/tmp/asteroids-bundle.txt; do sleep 1; i=\$((i + 1)); done
    cat /data/local/tmp/asteroids-bundle.txt" 90
