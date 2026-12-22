#!/bin/bash
# Runs zink_swapchain_test on the PC: run-zink.sh <libvulkan_freedreno.so> <libgallium> <libEGL_impl.so> <libGLESv2_impl.so>
# <work directory> <mode> [N]. Needs the build tree (SDK, headers, donor musl; only read) and qemu-aarch64. No phone, no GPU.
set -e
. "$(dirname "$0")/../../../../build/env.sh"
T=$(cd "$(dirname "$0")" && pwd)
D=${5:?work directory}
N=$HB/ohos/sdk/native
DONOR=$HB/donor/pura70proplus-7.0.0.107/x/system/system
mkdir -p $D/lib
CC="$N/llvm/bin/clang --target=aarch64-linux-ohos --sysroot=$N/sysroot -fuse-ld=lld -O1 -Wall -DVK_USE_PLATFORM_OHOS"
CC="$CC -I$WORK/mesa/include -I$WORK/mesa/src/freedreno/vulkan"
cp $2 $D/lib/libgallium-25.0.1.so; cp $3 $D/lib/libEGL_impl.so; cp $4 $D/lib/libGLESv2_impl.so.2
cp $(find $DONOR/lib64 -name libz.so | head -1) $D/lib/
for l in libsurface.z.so libhilog.so; do $CC -shared -Wl,-soname,$l -x c /dev/null -o $D/lib/$l; done
$CC -shared -fPIC -Wl,-soname,libvulkan.so $T/fake_vulkan.c -o $D/lib/libvulkan.so
$CC -Wl,--export-dynamic $T/zink_swapchain_test.c $T/fake_kgsl.c -L$D/lib -Wl,--allow-shlib-undefined \
    -Wl,-rpath-link,$D/lib -l:libEGL_impl.so -l:libGLESv2_impl.so.2 -l:libgallium-25.0.1.so -l:libvulkan.so -o $D/zink_swapchain_test
# A clean environment: the desktop's would choose EGL's platform.
env -i PATH="$PATH" EGL_PLATFORM=ohos TURNIP=$(realpath $1) timeout ${TIMEOUT:-100} qemu-aarch64 $DONOR/lib/ld-musl-aarch64.so.1 --library-path $D/lib \
    $D/zink_swapchain_test $6 $7 2>$D/stderr.log
