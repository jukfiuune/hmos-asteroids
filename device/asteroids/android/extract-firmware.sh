#!/bin/bash
# Copies the firmware asteroids.img and vendor_boot carry from Android's vendor image into $HARMONY_BUILD/fw/vendor/,
# checked against firmware.sha256: the A810 GPU's (gen80300_{gmu,sqe,zap}: Turnip and the kgsl driver), the video
# core's (vpu20_2v.mbn: msm_video) and the speaker amplifier's (tfa98xx.cnt). Nothing's files, so not in the repo.
# The haptics firmware has its own list (vibrator/extract-firmware.sh). Run on the build machine after Android's
# slot b images are in android-b/ (README.md); build-asteroids.sh and assemble-boot.sh run it when the directory is
# missing.
set -e
umask 022
HB=${HARMONY_BUILD:-$HOME/harmony-build}
H=$(cd "$(dirname "$0")" && pwd)
O=$HB/fw/vendor
X=$HB/android-b/xv     # the extracted vendor image, shared with vibrator/extract-firmware.sh
if [ ! -d $X/firmware ]; then
    (cd $HB/android-b && grep ' vendor_b.img$' $H/inputs.sha256 | sha256sum -c --quiet)
    rm -rf $X.new
    $HB/tools/erofs-utils/bin/fsck.erofs --no-preserve --extract=$X.new $HB/android-b/vendor_b.img >/dev/null
    chmod -R u+rwX $X.new && rm -rf $X && mv $X.new $X
fi
rm -rf $O.new && mkdir -p $O.new
for f in $(awk '{print $2}' $H/firmware.sha256); do install -m 644 $X/firmware/$f $O.new/$f; done
(cd $O.new && sha256sum -c --quiet $H/firmware.sha256)
rm -rf $O && mv $O.new $O
echo "vendor firmware in $O"
