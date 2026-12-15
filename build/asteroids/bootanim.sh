# The boot animation: sheng's Vulkan shim, the launcher that preloads it, the donor binary patched to draw picture
# frames full screen (patch-bootanimation-fullpic.py), and the frames (bootpic/make-frames.sh, from the donor's boot
# video).
SRC="common/services/bootanimation_vulkan_adapter.cpp common/services/bootanimation_launcher.c common/include
     donor/pura70proplus-7.0.0.107/patches/patch-bootanimation-fullpic.py donor/pura70proplus-7.0.0.107/bootpic"
build() {
    [ -f ohos-link/libc++-system.so ] || { mkdir -p ohos-link && cp $DONOR/lib64/libc++.so ohos-link/libc++-system.so; }
    mkdir -p out-services $R/system/bin $R/system/lib64 $R/etc
    $N/llvm/bin/clang++ --target=aarch64-linux-ohos --sysroot=$N/sysroot -O2 -Wall -Wextra -std=c++17 -fno-exceptions \
        -fno-rtti -nostdlib++ -include $COMMON/include/platform_cpp_config.h -fuse-ld=lld -shared -fPIC -Wl,-z,defs \
        -Wl,-soname,libsheng_boot_vulkan.so $COMMON/services/bootanimation_vulkan_adapter.cpp ohos-link/libc++-system.so -ldl \
        -o out-services/libsheng_boot_vulkan.so
    $N/llvm/bin/clang --target=aarch64-linux-ohos --sysroot=$N/sysroot -O2 -Wall -Wextra -fuse-ld=lld \
        $COMMON/services/bootanimation_launcher.c -o out-services/bootanimation-launcher
    cat $DONOR/bin/bootanimation > out-services/bootanimation-donor
    python3 $DONORDIR/patches/patch-bootanimation-fullpic.py out-services/bootanimation-donor out-services/bootanimation-real
    install -m 755 out-services/bootanimation-launcher $R/system/bin/bootanimation
    install -m 755 out-services/bootanimation-real $R/system/bin/bootanimation-real
    install -m 644 out-services/libsheng_boot_vulkan.so $R/system/lib64/
    [ -f bootpic.zip ] || bash $DONORDIR/bootpic/make-frames.sh bootpic.zip
    install -m 644 bootpic.zip $R/etc/bootpic.zip
}
