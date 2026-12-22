# Audio: the protection-domain mapper (sheng's compat/audio/pd-mapper, Linaro's), which the kernel's audio notifier
# needs before the ADSP's audio domain counts as up and the sound card can register; sheng's PAL server and HarmonyOS
# audio VDI (audio/build-audio.sh): the Bionic server for the Android root (android.img, mounted at /android) in
# android/audio, the HarmonyOS side in system/; the speaker amplifiers' container (tfa98xx.cnt, from Android's vendor).
DEPS="tools-hdi"
SRC="platform/qcom/audio common/usb/audio_usb_vdi.c common/usb/audio_usb_vdi.h device/asteroids/audio device/asteroids/android/extract-firmware.sh device/asteroids/android/firmware.sha256"
EXT="$WORK/bionic-link"
build() {
    mkdir -p out-services $R/android/audio $R/system/lib64 $R/system/bin $R/vendor/firmware
    $N/llvm/bin/clang --target=aarch64-linux-ohos --sysroot=$N/sysroot -O2 -Wall -Wno-unused-parameter -fuse-ld=lld \
        -static -I$QCOM/audio/pd-mapper $QCOM/audio/pd-mapper/*.c -o out-services/pd-mapper
    install -D -m 755 out-services/pd-mapper $R/bin/pd-mapper
    bash $QCOM/audio/build-audio.sh >/dev/null
    install -D -m 644 out-audio/libsheng_pal_server.so out-audio/libsheng_pal_lifecycle.so out-audio/libpal_no_hwbinder.so \
        $DEVICE/audio/backend_conf.xml -t $R/android/audio
    install -m 755 out-audio/pal_tone -t $R/android/audio
    install -m 644 out-audio/libsheng_audio_vdi.so out-audio/libsheng_audio_vdi_loader.so \
        out-audio/libsheng_audio_manager_service.so -t $R/system/lib64
    install -m 755 out-audio/native_audio_hdi_publisher out-audio/native_audio_service_launcher \
        out-audio/native_system_audio_check out-audio/native_audio_rec_check -t $R/system/bin
    [ -d $HB/fw/vendor ] || bash $DEVICE/android/extract-firmware.sh
    install -m 644 $HB/fw/vendor/tfa98xx.cnt -t $R/vendor/firmware
}
