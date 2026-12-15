# Our kernel modules, for vendor_boot (build/assemble-boot.sh), nothing in the partition: kstate.ko, the app
# freezer's kernel channel (power/kstate.c, loaded before the WLAN driver), and hwlog.ko, stand-ins for Huawei's log
# devices, which the anco container needs (kernel/hwlog/hwlog.c). Built against $HARMONY_BUILD/src/out/kernel.
SRC="common/power/kstate.c common/power/Kbuild common/power/build-kstate.sh common/kernel/hwlog build/kernel-env.sh"
EXT="$HB/src/out/kernel/Module.symvers $HB/src/out/kernel/include/config/kernel.release"
build() {
    bash $COMMON/power/build-kstate.sh >/dev/null
    bash $COMMON/kernel/hwlog/build-hwlog.sh >/dev/null
}
