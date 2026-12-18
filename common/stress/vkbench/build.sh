#!/bin/bash
# Builds vkbench twice: for HarmonyOS (OpenHarmony SDK clang, Turnip through /system/lib64/libvulkan.so) and for
# Android (NDK, run in the anco guest with Qualcomm's driver). Output: $1 (default .), vkbench-ohos, vkbench-android.
set -e
cd "$(dirname "$0")"
OUT=${1:-.}
T=$(mktemp -d); trap 'rm -rf $T' EXIT
for s in quad.vert layer.frag kawase.frag; do
    n=$(echo $s | tr . _)
    glslc -O $s -mfmt=c -o $T/$n.inc
    { echo "static const uint32_t $n[] ="; cat $T/$n.inc; echo ";"; } > $T/$n.h
done
N=$HOME/harmony-build/ohos/sdk/native
$N/llvm/bin/clang --target=aarch64-linux-ohos --sysroot=$N/sysroot -O2 -Wall -Wextra -I$T \
    -I$HOME/harmony-build/m2/mesa/include vkbench.c -ldl -o $OUT/vkbench-ohos
$HOME/Android/Sdk/ndk/28.2.13676358/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android34-clang \
    -O2 -Wall -Wextra -I$T vkbench.c -ldl -o $OUT/vkbench-android
