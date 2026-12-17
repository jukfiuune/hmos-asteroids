# Our kernel modules, built against $HARMONY_BUILD/src/out/kernel. For vendor_boot (build/assemble-boot.sh): kstate.ko,
# the app freezer's kernel channel (power/kstate.c, loaded before the WLAN driver), and hwlog.ko, stand-ins for
# Huawei's log devices, which the anco container needs (kernel/hwlog/hwlog.c). In the partition, /asteroids/modules:
# sharefs.ko (OpenHarmony's fs/sharefs, kernel/sharefs/build-sharefs.sh), loaded by prep.d/40-data.sh before the
# handoff so storage_daemon can mount /mnt/share/<user> (docs/hmdfs-plan.md, stage 1).
SRC="common/power/kstate.c common/power/Kbuild common/power/build-kstate.sh common/kernel/hwlog common/kernel/sharefs
     build/kernel-env.sh"
EXT="$HB/src/out/kernel/Module.symvers $HB/src/out/kernel/include/config/kernel.release $HB/ref/ohos-kernel-6.6/fs/sharefs"
build() {
    bash $COMMON/power/build-kstate.sh >/dev/null
    bash $COMMON/kernel/hwlog/build-hwlog.sh >/dev/null
    bash $COMMON/kernel/sharefs/build-sharefs.sh >/dev/null
    install -D -m 644 $WORK/out-kernel/sharefs.ko $R/modules/sharefs.ko
}
