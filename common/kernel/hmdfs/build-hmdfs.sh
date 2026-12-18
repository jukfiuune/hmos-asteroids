#!/bin/bash
# Builds hmdfs.ko, OpenHarmony's hmdfs (fs/hmdfs of kernel_linux_6.6, pinned by build/fetch-sources.sh at
# $HARMONY_BUILD/ref/ohos-kernel-6.6) with the patches here (H1-H5, H7), CONFIG_HMDFS_FS_PERMISSION on (H6, passed as a
# define: an external build's Kconfig bools don't reach autoconf.h), no ENCRYPTION (no peers), as an external module
# against the phone's kernel build. docs/hmdfs-plan.md, stage 3. In asteroids.img (build/asteroids/kmod.sh).
# Output: $WORK/out-kernel/hmdfs.ko.
set -e
. "$(dirname "$0")/../../../build/env.sh"
. "$(dirname "$0")/../../../build/kernel-env.sh"
SRC=$HB/ref/ohos-kernel-6.6
[ "$(git -C $SRC rev-parse HEAD)" = 05abe5cb2815cc7a2ebb64669a347884db467f6d ] ||
    { echo "$SRC is not at the pinned commit (build/fetch-sources.sh)" >&2; exit 1; }
cd $HB/src
O=$(realpath out/kernel)
B=$WORK/out-kernel/hmdfs-build
rm -rf $B && mkdir -p $B/fs
cp -r $SRC/fs/hmdfs $B/fs/
for p in $COMMON/kernel/hmdfs/*.patch; do patch -s -d $B -p1 < $p; done
make -s -C kernel O=$O M=$B/fs/hmdfs CONFIG_HMDFS_FS=m CONFIG_HMDFS_FS_PERMISSION=y \
    KCFLAGS=-DCONFIG_HMDFS_FS_PERMISSION modules -j10
llvm-strip --strip-debug $B/fs/hmdfs/hmdfs.ko
cp $B/fs/hmdfs/hmdfs.ko $WORK/out-kernel/hmdfs.ko
modinfo -F vermagic $WORK/out-kernel/hmdfs.ko
