# Video: msm_video's decoder and encoder behind our OpenMAX IL core (media/build-media.sh), over the donor's Huawei
# one in the /vendor overlay, the decode and encode checks, and msm_video's firmware (vpu20_2v.mbn, from Android's
# vendor). For VP9 (gaps.md O9), av_codec's HCodec with role 3 as VP9 (patch-insns.py) and the donor's capability list
# with our VP9 decoder in it (bound by prep.d/30-configs.sh).
SRC="platform/qcom/media donor/pura70proplus-7.0.0.107/patches/patch-insns.py device/asteroids/android/extract-firmware.sh device/asteroids/android/firmware.sha256"
build() {
    bash $QCOM/media/build-media.sh >/dev/null
    mkdir -p $R/system/bin $R/vendor/firmware $R/etc
    mkdir -p out-framework
    cat $DONOR/lib64/libhcodec.z.so > out-framework/libhcodec.z.so.donor
    python3 $DONORDIR/patches/patch-insns.py libhcodec.z.so out-framework/libhcodec.z.so.donor out-framework/libhcodec.z.so >/dev/null
    install -D -m 644 out-framework/libhcodec.z.so $R/system/lib64/libhcodec.z.so
    python3 $QCOM/media/add-vp9-capability.py \
        $HB/donor/pura70proplus-7.0.0.107/x/chip_prod/etc/hdfconfig/hdf_default.hcb $R/etc/hdf_default.hcb
    install -D -m 644 out-media/libOMX_Core.z.so -t $R/vendor/lib64/passthrough/indirect
    install -m 755 out-media/native_video_decode_check out-media/native_video_encode_check out-media/v4l2_probe \
        out-media/v4l2_decode_test out-media/v4l2_encode_test -t $R/system/bin
    [ -d $HB/fw/vendor ] || bash $DEVICE/android/extract-firmware.sh
    install -m 644 $HB/fw/vendor/vpu20_2v.mbn -t $R/vendor/firmware
}
