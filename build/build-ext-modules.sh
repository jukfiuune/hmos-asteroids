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
# A full run (no arguments) is skipped when the module sources, the kernel build and these scripts are unchanged.
. "$(dirname "$0")/step.sh"
STEP_SRC="build/build-ext-modules.sh build/kernel-env.sh device/asteroids/vibrator/hapticdrv-chip-init.patch
    platform/qcom/wifi/icnss2-no-dms-mac.patch"
STEP_GIT="src/kernel src/kernel-modules src/device"
STEP_EXT="src/out/kernel/arch/arm64/boot/Image.gz src/out/kernel/Module.symvers src/out/kernel/drivers/misc/haptic"
STEP_OUT="src/out/kernel/drivers/misc/haptic/hapticdrv.ko src/out/kernel-modules"
[ $# -gt 0 ] || step_skip ext-modules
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
# hapticdrv.ko as vendor_boot ships it: rebuilt as an external module (M=) from the patched source
# (hapticdrv-chip-init.patch, applied by fetch-sources.sh), over the in-tree build build-kernel.sh leaves in the same
# place, a different binary. This is the only step that builds it.
if [ $# -eq 0 ]; then
    P=$DEVICE/vibrator/hapticdrv-chip-init.patch
    git -C $K apply --check -R $P 2>/dev/null || git -C $K apply $P
    (cd $K && make -s O=../out/kernel M=drivers/misc/haptic -j10 modules)
    echo "OK   hapticdrv (external, patched)"
fi
[ $# -gt 0 ] || step_done ext-modules
