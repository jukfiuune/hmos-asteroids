#!/bin/bash
# Builds the device tree blobs for the boot chain on the build PC, as LineageOS's kernel build does for this device
# (vendor/lineage build/tasks/kernel.mk with BOARD_USES_QCOM_MERGE_DTBS_SCRIPT, TARGET_MERGE_DTBS_WILDCARD *volcano*,
# BOARD_KERNEL_PAGESIZE 4096, from src/device/BoardConfig.mk):
#   1. the kernel's dtbs target over src/kernel-devicetrees (arch/arm64/boot/dts/vendor), with the kernel's own dtc,
#      in a separate output directory configured like out/kernel;
#   2. the top-level vendor/*/*.dtb and *.dtbo (volcano.dtb, the asteroids board overlays) as the base, every DTBO
#      below them as techpacks, merged by merge_dtbs.py with fdtoverlay/fdtoverlaymerge, fdtget/fdtput (tools/aosp-dtc,
#      tools/los-dtc, tools/merge_dtbs.py: fetch-sources.sh tools), in the order of device/asteroids/dtb-merge-order.txt;
#   3. volcano.dtb: the merged *volcano*.dtb files concatenated (one); dtbo.img: mkdtboimg over the merged DTBOs.
# Output: $HARMONY_BUILD/src/out/dtb/{volcano.dtb,dtbo.img}. Needs build/build-kernel.sh first (out/kernel/.config).
set -e
. "$(dirname "$0")/env.sh"
S=$HB/src; T=$HB/tools
OUT=$S/out/dtb; O=$OUT/kernel; M=$OUT/merge
. "$(dirname "$0")/kernel-env.sh"
# Skipped when the device trees, the kernel's config and these scripts are unchanged (build/step.sh).
. "$(dirname "$0")/step.sh"
STEP_SRC="build/build-dtb.sh build/merge-dtbs.py build/kernel-env.sh device/asteroids/dtb-merge-order.txt"
STEP_GIT="src/kernel src/kernel-devicetrees src/device"; STEP_EXT="src/out/kernel/.config"
STEP_OUT="src/out/dtb/volcano.dtb src/out/dtb/dtbo.img"
step_skip dtb

# The tools, built once with the host compiler (gcc 16 warns where these trees use -Werror).
[ -x $T/aosp-dtc/fdtoverlay ] || make -s -C $T/aosp-dtc -j10 NO_PYTHON=1 EXTRA_CFLAGS=-Wno-error dtc fdtget fdtput fdtoverlay >/dev/null
[ -x $T/los-dtc/fdtoverlaymerge ] || make -s -C $T/los-dtc -j10 NO_PYTHON=1 EXTRA_CFLAGS=-Wno-error fdtoverlaymerge >/dev/null
mkdir -p $T/dtc-bin
for t in aosp-dtc/fdtget aosp-dtc/fdtput aosp-dtc/fdtoverlay los-dtc/fdtoverlaymerge; do ln -sfn ../$t $T/dtc-bin/; done

rm -rf $OUT && mkdir -p $O $M/base $M/out
cp $S/out/kernel/.config $O/.config
make -s -C $S/kernel O=$O olddefconfig
make -s -C $S/kernel O=$O -j10 dtbs >/dev/null 2>&1 || make -C $S/kernel O=$O dtbs
# A copy of the vendor tree to merge from (kernel.mk moves the top-level blobs out of it into the base folder).
cp -a $O/arch/arm64/boot/dts/vendor $M/tech
find $M/tech -type f ! -name '*.dtb' ! -name '*.dtbo' -delete
mv $M/tech/*/*.dtb $M/tech/*/*.dtbo $M/base/
# In the order recorded in dtb-merge-order.txt, not the file system's (merge-dtbs.py).
PATH=$T/dtc-bin:$PATH python3 -I $REPO/build/merge-dtbs.py $T/merge_dtbs.py $DEVICE/dtb-merge-order.txt \
    --base $M/base --techpack $M/tech --out $M/out --loglevel warn
cat $(find $M/out -type f -name '*volcano*.dtb' | LC_ALL=C sort) > $OUT/volcano.dtb
mkdtboimg create $OUT/dtbo.img --page_size=4096 $(find $M/out -type f -name '*.dtbo' | LC_ALL=C sort)
ls -l $OUT/volcano.dtb $OUT/dtbo.img
step_done dtb
