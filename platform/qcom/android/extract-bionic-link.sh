#!/bin/bash
# Extracts Android's bionic (libc, libdl, libm from the runtime APEX) and libc++ from Nothing OS's system image into
# $WORK/bionic-link/, the link libraries of everything we build for the Android root (audio, Bluetooth, vibration,
# camera). These come straight from the input images, not from android.img's tree, so the libraries built against
# them can go into android.img in a single pass (build-android-helpers.sh reads them; build-asteroids.sh runs this
# first). Input: $HARMONY_BUILD/android-b/system_b.img (device/asteroids/android/inputs.sha256).
set -e
. "$(dirname "$0")/../../../build/env.sh"
B=$HB/android-b
E=$HB/tools/erofs-utils/bin
(cd $B && grep ' system_b.img$' $DEVICE/android/inputs.sha256 | sha256sum -c --quiet)
T=$WORK/bionic-link.tmp
rm -rf $T && mkdir -p $T
$E/fsck.erofs --no-preserve --extract=$T/system_b $B/system_b.img >/dev/null
unzip -p $T/system_b/system/apex/com.android.runtime.apex apex_payload.img > $T/runtime.img
for f in libc.so libdl.so libm.so; do
    debugfs -R "dump /lib64/bionic/$f $T/$f" $T/runtime.img 2>/dev/null
done
cp $T/system_b/system/lib64/libc++.so $T/
rm -rf $WORK/bionic-link && mkdir -p $WORK/bionic-link
install -m 644 $T/libc.so $T/libdl.so $T/libm.so $T/libc++.so -t $WORK/bionic-link
rm -rf $T
ls -l $WORK/bionic-link
