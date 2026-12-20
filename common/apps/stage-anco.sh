#!/bin/bash
# Stages the Android container's preset package on the phone (laptop; the phone booted to HarmonyOS or M1, reached
# with ./port): build-anco-preset.sh's output from the build PC into /data/asteroids/anco, which prep.d/65-anco.sh reads
# each boot. A wiped userdata needs this again (65-anco.sh logs "anco: skipped" while it is missing); nothing else does.
#   preset/opt/virt_service/rgm_hmos/  anco_hmos.img, config.zip, compatible_version_in.json (the preset package)
#   anco_hmos.part                     the "partition" the rgm engine installs the image into (a copy, looped)
#   rvt.img                            the OTA's verified-boot root table (looped read-only)
# The image is 1.2 GB: it goes once, compressed and in pieces (scripts/put-big.sh, ~830 MB; resumable), and is copied
# on the phone. Files already in place with the right hash are left alone, so a rerun only finishes what's missing.
# Then stage-anco-gapps.sh (optional) and stage-droitong.sh, and one reboot. scripts/anco-stage.sh runs all three.
#   stage-anco.sh [--check] [preset dir on the PC]   (relative to BUILD_ROOT; default fw/bre-al80/anco-preset)
# --check only compares the phone's files with the package's SHA256SUMS: exit 0 when all five are in place, 3 when
# something is missing or different (listed), and writes nothing. A normal run that finds everything in place stops
# there too.
set -e
cd "$(dirname "$0")/../.."
CHECK=; [ "$1" = --check ] && { CHECK=1; shift; }
SRC=${1:-fw/bre-al80/anco-preset}
. scripts/conf.sh
T=$(mktemp -d)
trap 'rm -rf $T' EXIT
D=/data/asteroids/anco
P=$D/preset/opt/virt_service/rgm_hmos
pc_get $T $SRC/SHA256SUMS
have=$(./port sh "cd $P 2>/dev/null && sha256sum anco_hmos.img config.zip compatible_version_in.json 2>/dev/null
    cd $D 2>/dev/null && sha256sum rvt.img 2>/dev/null
    [ -f $D/anco_hmos.part ] && echo \"\$(sha256sum < $D/anco_hmos.part | cut -d' ' -f1)  anco_hmos.part\"" 600)
miss=
for f in anco_hmos.img config.zip compatible_version_in.json rvt.img anco_hmos.part; do
    h=$(grep " ${f/.part/.img}\$" $T/SHA256SUMS | cut -d' ' -f1)
    grep -q "^$h  $f\$" <<< "$have" || miss="$miss $f"
done
if [ -z "$miss" ]; then echo "stage-anco: in place (preset, anco_hmos.part, rvt.img match SHA256SUMS)"; exit 0; fi
echo "stage-anco: missing or different on the phone:$miss"
[ -n "$CHECK" ] && exit 3
pc_get $T $SRC/{anco_hmos.img,config.zip,compatible_version_in.json,rvt.img}
(cd $T && sha256sum -c --quiet SHA256SUMS)
./port sh "mkdir -p $P"
for f in config.zip compatible_version_in.json rvt.img; do
    grep -q "^$(grep " $f\$" $T/SHA256SUMS | cut -d' ' -f1)  $f\$" <<< "$have" && continue
    if [ $f = rvt.img ]; then ./port put $T/$f $D/$f | tail -1; else ./port put $T/$f $P/$f | tail -1; fi
done
scripts/put-big.sh $T/anco_hmos.img $P/anco_hmos.img
IMG=$(grep ' anco_hmos.img$' $T/SHA256SUMS | cut -d' ' -f1)
r=$(./port sh "[ \"\$(sha256sum < $D/anco_hmos.part 2>/dev/null | cut -d' ' -f1)\" = $IMG ] ||
    { cp $P/anco_hmos.img $D/anco_hmos.part && sync; }
    [ \"\$(sha256sum < $D/anco_hmos.part | cut -d' ' -f1)\" = $IMG ] && echo PART-OK; ls -la $D $P" 900)
echo "$r"
case "$r" in *PART-OK*) ;; *) echo "stage-anco: anco_hmos.part does not match" >&2; exit 1 ;; esac
echo "staged; reboot to install"
