# Vibration (vibrator/build-vibrator.sh): the donor's vibrator service, which Huawei runs in vibrator_host, registered
# by native_vibrator_hdi_publisher (asteroids_vibrator_hdi, started with the sensor HDI, so it is up before the
# sensors process's misc device service looks for it) over our vibrator VDI, which plays everything through Android's
# RichTap engine (libaacvibrator, as LineageOS/EvoX's nothing-rt_ics HAL) in the RichTap server (android/vibrator,
# started in the Android root); force feedback (haptic_rt) until it is up. The driver (hapticdrv.ko, patched; built
# here, shipped in vendor_boot by assemble-boot.sh from the kernel tree) initializes the chip from Android's
# haptic_config.bin (the RAM sine and its layout) in /vendor/firmware, which the kernel reads under HarmonyOS's root;
# the preset streams 100/101_Haptic.bin go along. asteroids_vibrate plays from a shell.
DEPS="tools-hdi sensors gpu"
SRC="device/asteroids/vibrator common/include build/kernel-env.sh"
EXT="$WORK/out-sensors/link $WORK/out-zink/link $WORK/bionic-link $HB/src/out/kernel/Module.symvers"
build() {
    bash $DEVICE/vibrator/build-vibrator.sh >/dev/null
    mkdir -p $R/system/bin $R/vendor/lib64 $R/bin $R/vendor/firmware
    install -m 755 out-vibrator/native_vibrator_hdi_publisher -t $R/system/bin
    install -m 644 out-vibrator/libhdi_vibrator_impl.z.so -t $R/vendor/lib64
    install -m 755 out-vibrator/asteroids_vibrate -t $R/bin
    [ -d $HB/fw/vibrator ] || bash $DEVICE/vibrator/extract-firmware.sh
    install -m 644 $HB/fw/vibrator/haptic_config.bin $HB/fw/vibrator/100_Haptic.bin $HB/fw/vibrator/101_Haptic.bin \
        -t $R/vendor/firmware
    install -D -m 644 out-vibrator/libasteroids_richtap.so -t $R/android/vibrator
}
