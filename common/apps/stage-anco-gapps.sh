#!/bin/bash
# Stages Google Play for the Android container on the phone (laptop; HarmonyOS running, reached with ./port; after
# stage-anco.sh): build-anco-gapps.sh's trees from the build PC into /data/asteroids/anco/gapps, which prep.d/65-anco.sh
# binds over the guest's directories each boot. Labelled here: a file the guest image also has keeps the image's label,
# anything new is a guest system file. The image's labels are read from /anco_hmos when the container's image is
# mounted there, else from the staged anco_hmos.part mounted read-only for the purpose, so this needs no reboot of its
# own; without either it stops (labelling everything as new would break the guest's directories). The tar goes
# compressed and in pieces (scripts/put-big.sh, ~110 MB). Remove the directory to go back.
#   stage-anco-gapps.sh [--check]
# First the staged tree is compared with the tar (every path, and each file's SHA-256; oat/ left out): the same, it stops there
# ("in place", exit 0). --check stops after the comparison either way (3: missing or different) and writes nothing.
set -e
cd "$(dirname "$0")/../.."
CHECK=; [ "$1" = --check ] && CHECK=1
. scripts/conf.sh
T=$(mktemp -d)
trap 'rm -rf $T' EXIT
pc_get $T fw/anco-gapps/anco-gapps.tar
# The guest's dexopt writes oat/ directories into the bound priv-app trees (the binds are writable): not compared.
X="! -path '*/oat' ! -path '*/oat/*'"
DIG="find gapps $X | LC_ALL=C sort; find gapps -type f $X -exec sha256sum {} + | LC_ALL=C sort -k2"
mkdir $T/x && tar -xf $T/anco-gapps.tar -C $T/x
want=$(cd $T/x && eval "$DIG" | sha256sum | cut -d' ' -f1)
have=$(./port sh "cd /data/asteroids/anco 2>/dev/null && [ -d gapps ] && { $DIG; } | sha256sum | cut -d' ' -f1" 300 | tr -d '\r\n')
if [ "$have" = "$want" ]; then echo "stage-anco-gapps: in place (staged tree matches anco-gapps.tar)"; exit 0; fi
echo "stage-anco-gapps: $([ -n "$have" ] && echo "staged tree differs from" || echo "nothing staged for") anco-gapps.tar"
[ -n "$CHECK" ] && exit 3
scripts/put-big.sh $T/anco-gapps.tar /data/local/tmp/anco-gapps.tar
cat > $T/label.sh <<'L'
cd /data/asteroids/anco
find gapps | while read -r p; do
    ref=/anco_hmos/system/${p#gapps/}
    [ "$p" = gapps ] && ref=/anco_hmos/system
    l=$(ls -dZ "$ref" 2>/dev/null | cut -d' ' -f1)
    case "$l" in u:object_r:*) ;; *) l=u:object_r:aoco_system_file:s0 ;; esac
    chcon "$l" "$p"
done
L
./port put $T/label.sh /data/local/tmp/anco-gapps-label.sh | tail -1
r=$(./port sh 'D=/data/asteroids/anco; M=; R=/hmos-root
    if [ ! -d $R/anco_hmos/system ] && [ -f $D/anco_hmos.part ] && [ -d $R/anco_hmos ]; then
        L=$(losetup -f) && losetup -r $L $D/anco_hmos.part && mount -t erofs -o ro $L $R/anco_hmos && M=$L
    fi
    if [ -d $R/anco_hmos/system ]; then
        rm -rf $D/gapps && tar -xf /data/local/tmp/anco-gapps.tar -C $D &&
            chroot $R /system/bin/sh /data/local/tmp/anco-gapps-label.sh && echo GAPPS-OK &&
            rm -f /data/local/tmp/anco-gapps.tar
    else echo "no guest image to read labels from: stage-anco.sh first"; fi
    [ -n "$M" ] && { umount $R/anco_hmos; losetup -d $M; }
    rm -f /data/local/tmp/anco-gapps-label.sh; sync; du -sh $D/gapps 2>/dev/null' 900)
echo "$r"
case "$r" in *GAPPS-OK*) echo "staged; reboot to bind" ;; *) exit 1 ;; esac
