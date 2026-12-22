# The display: the composer and allocator VDIs and the anco buffer bridge (display/build-vdi.sh, against gpu's static
# libdrm); the donor's composer service with sheng's present-fence fix (patch-insns.py); display_manager_config.xml
# and the refresh-rate policy with 120 Hz fixed and LTPO off (patch-hgm-policy.py), as sheng; sheng's scanout capture
# (capture_scanout <out.ppm> [step]: the frame on the panel straight from DRM) and render_service launcher (Turnip's
# diagnostics go to stderr, which render_service otherwise discards).
DEPS="gpu"
SRC="platform/qcom/display common/include common/services/capture_scanout.c common/services/ubwc_readback.c common/services/render_service_launcher.c
     common/services/particle_preload.cpp device/asteroids/display donor/pura70proplus-7.0.0.107/patches/patch-insns.py"
EXT="$WORK/ohos-stage"
# Built differently for ASTEROIDS_FLAVOR=user (build/flavor.py): the launcher without its debug logs.
FLAVORED=1
build() {
    bash $QCOM/display/build-vdi.sh >/dev/null
    mkdir -p $R/vendor/lib64/passthrough/indirect $R/system/bin $R/etc out-services out-framework
    cp out-vdi/libdisplay_composer_vdi_impl.z.so $R/vendor/lib64/
    cp out-vdi/libdisplay_buffer_vdi_impl.z.so $R/vendor/lib64/passthrough/indirect/
    cp out-vdi/libgralloc_priv.z.so $R/vendor/lib64/passthrough/
    cat $DONOR/../../vendor/lib64/libdisplay_composer_service_1.5.z.so > out-framework/libdisplay_composer_service_1.5.z.so.donor
    python3 $DONORDIR/patches/patch-insns.py libdisplay_composer_service_1.5.z.so out-framework/libdisplay_composer_service_1.5.z.so.donor \
        out-framework/libdisplay_composer_service_1.5.z.so >/dev/null
    install -m 644 out-framework/libdisplay_composer_service_1.5.z.so $R/vendor/lib64/
    # render_service frees what its composer thread draws with (patch-insns.py).
    cat $DONOR/lib64/librender_service.z.so > out-framework/librender_service.z.so.donor
    python3 $DONORDIR/patches/patch-insns.py librender_service.z.so out-framework/librender_service.z.so.donor \
        out-framework/librender_service.z.so >/dev/null
    install -D -m 644 out-framework/librender_service.z.so $R/system/lib64/librender_service.z.so
    # Skia's program key tells the two orientations of a destination copy apart (patch-insns.py, gaps.md L24).
    cat $DONOR/lib64/libskia_canvaskit.z.so > out-framework/libskia_canvaskit.z.so.donor
    python3 $DONORDIR/patches/patch-insns.py libskia_canvaskit.z.so out-framework/libskia_canvaskit.z.so.donor \
        out-framework/libskia_canvaskit.z.so >/dev/null
    install -m 644 out-framework/libskia_canvaskit.z.so $R/system/lib64/libskia_canvaskit.z.so
    cat $DONOR/../../sys_prod/etc/graphic/hgm_policy_config.xml > out-services/hgm_policy_config.xml.donor
    python3 $DEVICE/display/patch-hgm-policy.py out-services/hgm_policy_config.xml.donor out-services/hgm_policy_config.xml >/dev/null
    install -m 644 out-services/hgm_policy_config.xml $DEVICE/display/display_manager_config.xml -t $R/etc
    $N/llvm/bin/clang --target=aarch64-linux-ohos --sysroot=$N/sysroot -O2 -Wall -Wextra -fuse-ld=lld \
        -I$WORK/mesa/include $COMMON/services/capture_scanout.c $COMMON/services/ubwc_readback.c -ldl -o out-services/capture_scanout
    install -m 755 out-services/capture_scanout $R/system/bin/capture_scanout
    $N/llvm/bin/clang --target=aarch64-linux-ohos --sysroot=$N/sysroot -O2 -Wall -Wextra -fuse-ld=lld \
        $([ "$FLAVOR" = user ] && echo -DASTEROIDS_USER) $COMMON/services/render_service_launcher.c \
        -o out-services/render_service_launcher
    install -m 755 out-services/render_service_launcher $R/system/bin/render_service_launcher
    [ -f ohos-link/libc++-system.so ] || { mkdir -p ohos-link && cp $DONOR/lib64/libc++.so ohos-link/libc++-system.so; }
    $N/llvm/bin/clang++ --target=aarch64-linux-ohos --sysroot=$N/sysroot -O2 -Wall -Wextra -std=c++17 -fno-exceptions \
        -fno-rtti -nostdlib++ -include $COMMON/include/platform_cpp_config.h -fuse-ld=lld -shared -fPIC -Wl,-z,defs \
        -Wl,-soname,libasteroids_particles.so $COMMON/services/particle_preload.cpp ohos-link/libc++-system.so -ldl \
        -o out-services/libasteroids_particles.so
    mkdir -p $R/system/lib64
    install -m 644 out-services/libasteroids_particles.so $R/system/lib64/
}
