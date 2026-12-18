#!/bin/bash
# Builds dec.ko, our stand-in for HarmonyOS's /dev/dec (dec.c: the per-token path policy table sandbox_manager and
# appspawn fill; sharefs's override mounts ask it), as an external module against the phone's kernel build
# ($HARMONY_BUILD/src/out/kernel), unsigned like kstate.ko. docs/hmdfs-plan.md, stage 2. Output: $WORK/out-kernel/dec.ko.
set -e
. "$(dirname "$0")/../../../build/env.sh"
. "$(dirname "$0")/../../../build/kernel-env.sh"
cd $HB/src
O=$(realpath out/kernel)
B=$WORK/out-kernel/dec-build
rm -rf $B && mkdir -p $B
cp $COMMON/kernel/dec/dec.c $COMMON/kernel/dec/Kbuild $B/
make -s -C kernel O=$O M=$B modules
llvm-strip --strip-debug $B/dec.ko
cp $B/dec.ko $WORK/out-kernel/dec.ko
modinfo -F vermagic $WORK/out-kernel/dec.ko
