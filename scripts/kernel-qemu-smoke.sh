#!/bin/bash
# Boots a kernel Image built for the phone on QEMU's arm64 virt board (GKI is generic) with a busybox initramfs that
# exercises the memory manager's kernel side (common/kernel/qemu-smoke-init.sh): a check before flashing a kernel, since
# a kernel that dies before M1's shell can only be recovered with the phone's buttons (docs/boot.md).
#   scripts/kernel-qemu-smoke.sh [Image.gz] [module dir with zram.ko, zsmalloc.ko] [memhog binary]
# Defaults: the build tree's kernel and modules, and memhog built from common/stress/memhog.c with the SDK clang.
set -e
cd "$(dirname "$0")/.."
HB=${HARMONY_BUILD:-$HOME/harmony-build}
IMG=${1:-$HB/src/out/kernel/arch/arm64/boot/Image.gz}
MOD=${2:-}
T=$(mktemp -d); trap 'rm -rf $T' EXIT
mkdir -p $T/root/bin $T/root/mod $T/root/proc $T/root/sys $T/root/dev $T/root/tmp
cp $HB/tools/busybox/x/bin/busybox.static $T/root/bin/busybox
if [ -n "$MOD" ]; then cp $MOD/zram.ko $MOD/zsmalloc.ko $T/root/mod/
else cp $HB/src/out/kernel/drivers/block/zram/zram.ko $HB/src/out/kernel/mm/zsmalloc.ko $T/root/mod/; fi
if [ -n "$3" ]; then cp "$3" $T/root/bin/memhog; else
    N=$HB/ohos/sdk/native
    $N/llvm/bin/clang --target=aarch64-linux-ohos --sysroot=$N/sysroot -O2 -static -fuse-ld=lld common/stress/memhog.c -o $T/root/bin/memhog
fi
install -m 755 common/kernel/qemu-smoke-init.sh $T/root/init
(cd $T/root && find . | cpio -o -H newc --quiet | gzip > $T/initrd.gz)
gzip -dc "$IMG" > $T/Image
timeout 600 qemu-system-aarch64 -M virt,gic-version=3 -cpu max -smp 4 -m 2048 -nographic -no-reboot -kernel $T/Image \
    -initrd $T/initrd.gz -append "console=ttyAMA0 panic=-1 cgroup.memory=nokmem,nosocket cgroup_disable=pressure" |
    tee $T/log | grep -E '^(PASS|FAIL|==|vmstat|force_shrink|zswapd|presure_show|stty|access_token_id)'
! grep -q '^FAIL' $T/log && grep -q '^== DONE' $T/log
