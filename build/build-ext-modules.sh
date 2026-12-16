#!/bin/bash
# Builds the external Qualcomm/Nothing modules (TARGET_KERNEL_EXT_MODULES order from the device BoardConfig)
# against $HARMONY_BUILD/src/out/kernel on the build PC, the way LineageOS's kernel.mk does: each module through its
# own Makefile with KERNEL_SRC, a kernel-relative M and the kernel's O. Outputs land in out/kernel-modules/<module>,
# where the modules' Makefiles find each other's Module.symvers by relative path. TARGET_BOARD_PLATFORM comes from the
# Android build environment there; without it display, audio and others pick the pineapple configs.
# Usage: build-ext-modules.sh [module...]
set -e
. "$(dirname "$0")/env.sh"
. "$(dirname "$0")/kernel-env.sh"
cd $HB/src
K=$(realpath kernel); O=$(realpath out/kernel); MO=$(realpath out)/kernel-modules
LOGS=$(realpath out)/ext-logs; mkdir -p $LOGS
export TARGET_BOARD_PLATFORM=volcano
MODS=${*:-$(sed -n '/^TARGET_KERNEL_EXT_MODULES/,/^$/p' device/BoardConfig.mk | grep -oE '(noth|qcom)/[^ \\]+')}
for m in $MODS; do
    rel=../kernel-modules/$m
    name=$(echo $m | tr / _)
    if make -C $K/$rel KERNEL_SRC=$K M=$rel O=$O OUT_DIR=$O -j10 > $LOGS/$name.log 2>&1; then
        echo "OK   $m ($(find $MO/$m -name '*.ko' | wc -l) ko)"
    else
        echo "FAIL $m: $(grep -m1 -E 'ERROR|error:' $LOGS/$name.log)"; exit 1
    fi
done
# hapticdrv.ko as vendor_boot ships it: built as an external module from the patched source, as build-vibrator.sh
# does (the vibrator component). Once that patch is in the kernel tree, a later build-kernel.sh rebuilds it in-tree
# into the same place, a different binary; the vibrator component is then skipped as unchanged, so it is redone here,
# the step every boot build runs after the kernel.
if [ $# -eq 0 ]; then
    P=$DEVICE/vibrator/hapticdrv-chip-init.patch
    git -C $K apply --check -R $P 2>/dev/null || git -C $K apply $P
    (cd $K && make -s O=../out/kernel M=drivers/misc/haptic -j10 modules)
    echo "OK   hapticdrv (external, patched)"
fi
