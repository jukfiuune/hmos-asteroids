#!/bin/bash
# Builds kstate.ko (power/kstate.c, the kstate netlink channel for HarmonyOS's app freezer) against the phone's kernel
# build on the build PC ($HARMONY_BUILD/src/out/kernel), unsigned: the kernel doesn't require signatures
# (MODULE_SIG_FORCE is off) and vendor_boot's other modules are unsigned too.
# Output: $WORK/out-power/kstate.ko.
set -e
. "$(dirname "$0")/../../build/env.sh"
. "$(dirname "$0")/../../build/kernel-env.sh"
cd $HB/src
O=$(realpath out/kernel)
B=$WORK/out-power/kstate
mkdir -p $B
cp $COMMON/power/kstate.c $COMMON/power/Kbuild $B/
make -s -C kernel O=$O M=$B modules
llvm-strip --strip-debug $B/kstate.ko
cp $B/kstate.ko $WORK/out-power/kstate.ko
modinfo -F vermagic $WORK/out-power/kstate.ko
