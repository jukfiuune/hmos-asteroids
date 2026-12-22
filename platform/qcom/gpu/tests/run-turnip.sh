#!/bin/bash
# Runs tu_heap_test on the PC against a built Turnip: run-turnip.sh <libvulkan_freedreno.so> [work directory].
# Needs the build tree (its SDK, Mesa headers and donor musl; only read) and qemu-aarch64. No phone, no GPU.
set -e
. "$(dirname "$0")/../../../../build/env.sh"
T=$(cd "$(dirname "$0")" && pwd)
LIB=$(realpath "$1")
D=${2:-$(mktemp -d)}
N=$HB/ohos/sdk/native
DONOR=$HB/donor/pura70proplus-7.0.0.107/x/system/system
mkdir -p $D/lib
CC="$N/llvm/bin/clang --target=aarch64-linux-ohos --sysroot=$N/sysroot -fuse-ld=lld -O1 -Wall"
$CC -shared -Wl,-soname,libsurface.z.so -x c /dev/null -o $D/lib/libsurface.z.so  # the test defines what is used of it
$CC -DVK_USE_PLATFORM_OHOS -I$WORK/mesa/include -I$WORK/mesa/src/freedreno/vulkan -Wl,--export-dynamic \
    $T/tu_heap_test.c $T/fake_kgsl.c -o $D/tu_heap_test
cp $(find $DONOR/lib64 -name libz.so | head -1) $D/lib/
qemu-aarch64 $DONOR/lib/ld-musl-aarch64.so.1 --library-path $D/lib $D/tu_heap_test $LIB 2>$D/driver.log
