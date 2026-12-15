#!/bin/bash
# Builds hwlog.ko (kernel/hwlog/hwlog.c, stand-ins for Huawei's hwlog devices) against the phone's kernel build on the
# build PC ($HARMONY_BUILD/src/out/kernel), unsigned, as power/build-kstate.sh.
# Output: $WORK/out-kernel/hwlog.ko.
set -e
. "$(dirname "$0")/../../../build/env.sh"
. "$(dirname "$0")/../../../build/kernel-env.sh"
cd $HB/src
O=$(realpath out/kernel)
B=$WORK/out-kernel/hwlog
mkdir -p $B
cp $COMMON/kernel/hwlog/hwlog.c $COMMON/kernel/hwlog/Kbuild $B/
make -s -C kernel O=$O M=$B modules
llvm-strip --strip-debug $B/hwlog.ko
cp $B/hwlog.ko $WORK/out-kernel/hwlog.ko
modinfo -F vermagic $WORK/out-kernel/hwlog.ko
