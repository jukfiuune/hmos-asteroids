#!/bin/bash
# Stages Google Play for the Android container on the phone (laptop; HarmonyOS running, reached with ./port; after
# stage-anco.sh): build-anco-gapps.sh's trees from the build PC as one read-only EROFS image,
# /data/asteroids/anco/gapps.img, which prep.d/65-anco.sh loop-mounts and binds over the guest's directories each boot.
# An image, not a directory on /data: the guest's package manager takes files with /data's st_dev for ones it may link
# into an install session, and then changed our Play services APK in place (gaps.md Q14). On its own file system it
# copies them, as on a phone whose /system is EROFS.
# Labels: a file the guest image also has keeps that image's label, anything new is a guest system file. They are read
# from /anco_hmos when the container's image is mounted there, else from the staged anco_hmos.part mounted read-only
# for the purpose, so this needs no reboot of its own; without either it stops. Owners are root, times fixed: the same
# trees and labels give the same image. It goes compressed and in pieces (scripts/put-big.sh, ~110 MB). Remove the
# image to go back to a guest without Google Play.
#   stage-anco-gapps.sh [--check]
# First the staged image is compared with the one built here (SHA-256): the same, it stops there ("in place", exit 0).
# --check stops after the comparison either way (3: missing or different) and writes nothing on the phone.
set -e
cd "$(dirname "$0")/../.."
CHECK=; [ "$1" = --check ] && CHECK=1
. scripts/conf.sh
IMG=/data/asteroids/anco/gapps.img
have=$(./port sh "sha256sum < $IMG 2>/dev/null | cut -d' ' -f1" 120 | tr -d '\r\n')
if [ -z "$have" ]; then
    echo "stage-anco-gapps: no $IMG on the phone"
    [ -n "$CHECK" ] && exit 3
fi
# ~1 GB of copies: not /tmp.
export TMPDIR=${TMPDIR:-$HOME/.cache/hmos-anco-stage}; mkdir -p "$TMPDIR"
T=$(mktemp -d)
trap 'rm -rf $T' EXIT
pc_get $T fw/anco-gapps/anco-gapps.tar tools/erofs-utils/bin/mkfs.erofs
mkdir $T/x && tar -xf $T/anco-gapps.tar -C $T/x
(cd $T/x/gapps && find . -mindepth 1 | sed 's|^\./||' | LC_ALL=C sort) > $T/paths.txt
cat > $T/labels.sh <<'L'
while read -r p; do
    l=$(ls -dZ "/anco_hmos/system/$p" 2>/dev/null | cut -d' ' -f1)
    case "$l" in u:object_r:*) ;; *) l=u:object_r:aoco_system_file:s0 ;; esac
    echo "label $l $p"
done < /data/local/tmp/anco-gapps-paths.txt
L
./port put $T/paths.txt /hmos-root/data/local/tmp/anco-gapps-paths.txt > /dev/null
./port put $T/labels.sh /hmos-root/data/local/tmp/anco-gapps-labels.sh > /dev/null
./port sh 'D=/data/asteroids/anco; M=; R=/hmos-root
    if [ ! -d $R/anco_hmos/system ] && [ -f $D/anco_hmos.part ] && [ -d $R/anco_hmos ]; then
        L=$(losetup -f) && losetup -r $L $D/anco_hmos.part && mount -t erofs -o ro $L $R/anco_hmos && M=$L
    fi
    [ -d $R/anco_hmos/system ] && chroot $R /system/bin/sh /data/local/tmp/anco-gapps-labels.sh
    [ -n "$M" ] && { umount $R/anco_hmos; losetup -d $M; }
    rm -f $R/data/local/tmp/anco-gapps-labels.sh $R/data/local/tmp/anco-gapps-paths.txt' 120 |
    tr -d '\r' | sed -n 's/^label //p' > $T/labels.txt
[ "$(wc -l < $T/labels.txt)" = "$(wc -l < $T/paths.txt)" ] ||
    { echo "no guest image to read labels from (stage-anco.sh first), or the link dropped" >&2; exit 1; }
python3 build/tree-tar.py --mtime=1230768000 $T/x/gapps $T/gapps.tar $T/labels.txt . > /dev/null
$T/mkfs.erofs --all-root -T1230768000 -Ua5e70d10-0000-4000-8000-000000000002 --quiet --tar=f $T/gapps.img $T/gapps.tar
want=$(sha256sum < $T/gapps.img | cut -d' ' -f1)
if [ "$have" = "$want" ]; then echo "stage-anco-gapps: in place (gapps.img ${want:0:16})"; exit 0; fi
[ -n "$have" ] && echo "stage-anco-gapps: staged image ${have:0:16} differs from ${want:0:16}"
[ -n "$CHECK" ] && exit 3
# put-big.sh gives the file its name only once its hash is right; a mounted old image lives on until the reboot.
scripts/put-big.sh $T/gapps.img $IMG
./port sh "chmod 444 $IMG; sync"
echo "staged; reboot to bind"
