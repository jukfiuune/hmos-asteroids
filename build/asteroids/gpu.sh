# The GPU: Turnip (gpu/build-turnip.sh) as Huawei's Vulkan driver; GLES as sheng designed it (zink/build-zink.sh):
# Mesa's Zink on Turnip behind an EGL with OpenHarmony's window platform, under the names HarmonyOS's EGL wrapper
# loads from /vendor/lib64/chipsetsdk (symlinks into passthrough), in place of Huawei's Mali driver (Mesa's ES 2
# library carries ES 3 too); the GLES checks; the A810's firmware (from Android's vendor); and render_service's HDR
# switches off as vendor defaults (HDR composition wants 10-bit buffers, RGBA_1010102, our allocator and Turnip don't
# have; the panel has no HDR).
SRC="platform/qcom/gpu build/sync-patched-tree.sh build/build-hdi-gen.sh device/asteroids/android/extract-firmware.sh device/asteroids/android/firmware.sha256"
build() {
    bash $QCOM/gpu/build-turnip.sh >/dev/null
    bash $QCOM/gpu/zink/build-zink.sh >/dev/null
    local P=$R/vendor/lib64/passthrough
    mkdir -p $P $R/system/bin $R/vendor/firmware $R/vendor/etc/param
    install -m 644 build-tu-ohos/src/freedreno/vulkan/libvulkan_freedreno.so $P/vulkan.hvgr_v200.so
    install -m 644 build-zink-ohos/src/egl/libEGL_impl.so $P/libEGL_impl.so
    install -m 644 build-zink-ohos/src/mapi/es1api/libGLESv1_CM_impl.so.1.1.0 $P/libGLESv1_impl.so
    install -m 644 build-zink-ohos/src/mapi/es2api/libGLESv2_impl.so.2.0.0 $P/libGLESv2_impl.so
    ln -sf libGLESv2_impl.so $P/libGLESv3_impl.so
    install -m 644 build-zink-ohos/src/gallium/targets/dri/libgallium-25.0.1.so $P/
    $N/llvm/bin/clang --target=aarch64-linux-ohos --sysroot=$N/sysroot -O2 -Wall -Wextra -fuse-ld=lld \
        $QCOM/gpu/zink/native_gles_check.c -lEGL -lGLESv3 -o out-zink/native_gles_check
    install -m 755 out-zink/native_gles_check -t $R/system/bin
    $N/llvm/bin/clang --target=aarch64-linux-ohos --sysroot=$N/sysroot -O2 -Wall -Wextra -fuse-ld=lld \
        $QCOM/gpu/zink/native_eglimage_check.c -lEGL -lGLESv3 -lnative_buffer -lnative_window -o out-zink/native_eglimage_check
    install -m 755 out-zink/native_eglimage_check -t $R/system/bin
    [ -d $HB/fw/vendor ] || bash $DEVICE/android/extract-firmware.sh
    install -m 644 $HB/fw/vendor/gen80300_gmu.bin $HB/fw/vendor/gen80300_sqe.fw $HB/fw/vendor/gen80300_zap.mbn \
        -t $R/vendor/firmware
    printf 'persist.sys.graphic.hdrimage.enabled=0\npersist.sys.graphic.hdrvideo.enabled=0\n' \
        > $R/vendor/etc/param/asteroids-graphic.para
}
