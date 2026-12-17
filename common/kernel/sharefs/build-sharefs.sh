#!/bin/bash
# Builds sharefs.ko, OpenHarmony's sharefs (fs/sharefs of kernel_linux_6.6, pinned by build/fetch-sources.sh at
# $HARMONY_BUILD/ref/ohos-kernel-6.6) with the patches here, as an external module against the phone's kernel build
# ($HARMONY_BUILD/src/out/kernel), unsigned like kstate.ko and hwlog.ko (MODULE_SIG_FORCE is off).
# docs/hmdfs-plan.md, stage 1. Output: $WORK/out-kernel/sharefs.ko.
set -e
. "$(dirname "$0")/../../../build/env.sh"
. "$(dirname "$0")/../../../build/kernel-env.sh"
SRC=$HB/ref/ohos-kernel-6.6
[ "$(git -C $SRC rev-parse HEAD)" = 05abe5cb2815cc7a2ebb64669a347884db467f6d ] ||
    { echo "$SRC is not at the pinned commit (build/fetch-sources.sh)" >&2; exit 1; }
cd $HB/src
O=$(realpath out/kernel)
B=$WORK/out-kernel/sharefs-build
rm -rf $B && mkdir -p $B/fs
cp -r $SRC/fs/sharefs $B/fs/
for p in $COMMON/kernel/sharefs/*.patch; do patch -s -d $B -p1 < $p; done
make -s -C kernel O=$O M=$B/fs/sharefs CONFIG_SHARE_FS=m modules
llvm-strip --strip-debug $B/fs/sharefs/sharefs.ko
cp $B/fs/sharefs/sharefs.ko $WORK/out-kernel/sharefs.ko
modinfo -F vermagic $WORK/out-kernel/sharefs.ko
