# Our kernel modules, built against $HARMONY_BUILD/src/out/kernel. For vendor_boot (build/assemble-boot.sh): kstate.ko,
# the app freezer's kernel channel (power/kstate.c, loaded before the WLAN driver), and hwlog.ko, stand-ins for
# Huawei's log devices, which the anco container needs (kernel/hwlog/hwlog.c). In the partition, /asteroids/modules:
# kstate.ko again (prep.d/15-kstate.sh loads it in place of vendor_boot's when they differ, so a kstate change ships with
# this partition), and sharefs.ko (OpenHarmony's fs/sharefs, kernel/sharefs/build-sharefs.sh), loaded by prep.d/40-data.sh before the
# handoff so storage_daemon can mount /mnt/share/<user> (docs/hmdfs-plan.md, stage 1), and dec.ko (kernel/dec), the /dev/dec stand-in
# sharefs's Docs view asks for per-app grants (stage 2), loaded just before it, and hmdfs.ko (OpenHarmony's fs/hmdfs,
# kernel/hmdfs/build-hmdfs.sh, local mode), loaded by prep.d/42-hmdfs.sh so storage_daemon mounts users' storage with
# it (stage 3). zram.ko and zsmalloc.ko: the kernel's own (GKI builds them as modules and no image carried them),
# loaded by prep.d/44-zram.sh for the memory manager's swap (gaps.md D2).
SRC="common/power/kstate.c common/power/Kbuild common/power/build-kstate.sh common/kernel/hwlog common/kernel/sharefs common/kernel/dec common/kernel/hmdfs
     build/kernel-env.sh"
EXT="$HB/src/out/kernel/drivers/block/zram/zram.ko $HB/src/out/kernel/mm/zsmalloc.ko $HB/src/out/kernel/Module.symvers $HB/src/out/kernel/include/config/kernel.release $HB/ref/ohos-kernel-6.6/fs/sharefs $HB/ref/ohos-kernel-6.6/fs/hmdfs"
build() {
    bash $COMMON/power/build-kstate.sh >/dev/null
    bash $COMMON/kernel/hwlog/build-hwlog.sh >/dev/null
    bash $COMMON/kernel/sharefs/build-sharefs.sh >/dev/null
    bash $COMMON/kernel/dec/build-dec.sh >/dev/null
    bash $COMMON/kernel/hmdfs/build-hmdfs.sh >/dev/null
    install -D -m 644 $WORK/out-kernel/sharefs.ko $R/modules/sharefs.ko
    install -D -m 644 $WORK/out-kernel/dec.ko $R/modules/dec.ko
    install -D -m 644 $WORK/out-kernel/hmdfs.ko $R/modules/hmdfs.ko
    install -D -m 644 $WORK/out-power/kstate.ko $R/modules/kstate.ko
    install -D -m 644 $HB/src/out/kernel/drivers/block/zram/zram.ko $R/modules/zram.ko
    install -D -m 644 $HB/src/out/kernel/mm/zsmalloc.ko $R/modules/zsmalloc.ko
}
