# Video: msm_video's decoder and encoder behind our OpenMAX IL core (media/build-media.sh), over the donor's Huawei
# one in the /vendor overlay, the decode and encode checks, and msm_video's firmware (vpu20_2v.mbn, from Android's
# vendor).
SRC="platform/qcom/media device/asteroids/android/extract-firmware.sh device/asteroids/android/firmware.sha256"
build() {
    bash $QCOM/media/build-media.sh >/dev/null
    mkdir -p $R/system/bin $R/vendor/firmware
    install -D -m 644 out-media/libOMX_Core.z.so -t $R/vendor/lib64/passthrough/indirect
    install -m 755 out-media/native_video_decode_check out-media/native_video_encode_check out-media/v4l2_probe \
        out-media/v4l2_decode_test out-media/v4l2_encode_test -t $R/system/bin
    [ -d $HB/fw/vendor ] || bash $DEVICE/android/extract-firmware.sh
    install -m 644 $HB/fw/vendor/vpu20_2v.mbn -t $R/vendor/firmware
}
