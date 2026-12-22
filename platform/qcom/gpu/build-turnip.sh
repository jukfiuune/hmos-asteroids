#!/bin/bash
# Builds Turnip (Mesa's Vulkan driver for Adreno, from $WORK/mesa: fetch-sources.sh's pin plus
# patches/turnip-asteroids.patch) for HarmonyOS on the build PC, and the pieces it and the display VDIs need:
#   $WORK/aarch64-ohos.ini         the Meson cross file (aarch64-ohos.ini with the build tree filled in)
#   $WORK/ohos-link/libnative_buffer.so   the donor's, which Turnip links against (the cross file's -lnative_buffer)
#   $WORK/ohos-stage/{lib/libdrm.a,include}   static libdrm 2.4.124 ($WORK/libdrm), for the composer VDI
#   $WORK/build-tu-ohos            Turnip's Meson build directory (kgsl only: no libdrm, no WSI platforms)
# Output: $WORK/build-tu-ohos/src/freedreno/vulkan/libvulkan_freedreno.so.
set -e
. "$(dirname "$0")/../../../build/env.sh"
X=$WORK/ohos-link
# Mesa's lexers are generated with the pinned flex (fetch-sources.sh tools), not the host's.
export PATH=$HB/tools/flex/usr/bin:$PATH
# The driver's version string carries the Mesa tree's git HEAD: name the pinned upstream commit, whatever the local
# tree's history (the patch is applied uncommitted; the old build tree had committed part of it).
export MESA_GIT_SHA1_OVERRIDE=0d234946736de1f290f31eba328b1385be949afc
# The tree may be older than the patch: bring it to the current one.
bash $REPO/build/sync-patched-tree.sh $WORK/mesa $QCOM/gpu/patches/turnip-asteroids.patch
mkdir -p $X
sed "s|@HARMONY_BUILD@|$HB|g" $QCOM/gpu/aarch64-ohos.ini > $WORK/aarch64-ohos.ini
[ -f $X/libnative_buffer.so ] ||
    cp $HB/donor/pura70proplus-7.0.0.107/x/system/system/lib64/chipset-sdk-sp/libnative_buffer.so $X/libnative_buffer.so
if [ ! -f $WORK/ohos-stage/lib/libdrm.a ]; then
    rm -rf $WORK/build-libdrm-ohos
    meson setup $WORK/build-libdrm-ohos $WORK/libdrm --cross-file=$WORK/aarch64-ohos.ini -Dprefix=$WORK/ohos-stage \
        -Ddefault_library=static -Dintel=disabled -Dradeon=disabled -Damdgpu=disabled -Dnouveau=disabled \
        -Dvmwgfx=disabled -Domap=disabled -Dexynos=disabled -Dfreedreno=disabled -Dtegra=disabled -Dvc4=disabled \
        -Detnaviv=disabled -Dcairo-tests=disabled -Dman-pages=disabled -Dvalgrind=disabled -Dtests=false \
        -Dinstall-test-programs=false >/dev/null
    ninja -C $WORK/build-libdrm-ohos -j10 install >/dev/null
fi
if [ ! -f $WORK/build-tu-ohos/build.ninja ]; then
    rm -rf $WORK/build-tu-ohos
    meson setup $WORK/build-tu-ohos $WORK/mesa --cross-file=$WORK/aarch64-ohos.ini -Dbuildtype=release -Dprefix=/compat \
        -Dvulkan-drivers=freedreno -Dfreedreno-kmds=kgsl -Dgallium-drivers= -Dplatforms= -Dglx=disabled -Degl=disabled \
        -Dgbm=disabled -Dgles1=disabled -Dgles2=disabled -Dopengl=false -Dllvm=disabled -Dvalgrind=disabled \
        -Dlibunwind=disabled -Dlmsensors=disabled -Dzstd=disabled -Dxmlconfig=disabled -Dexpat=disabled \
        -Dvulkan-layers= -Dtools= -Dbuild-tests=false -Dcpp_rtti=false >/dev/null
fi
ninja -C $WORK/build-tu-ohos -j10 src/freedreno/vulkan/libvulkan_freedreno.so >/dev/null
ls -l $WORK/build-tu-ohos/src/freedreno/vulkan/libvulkan_freedreno.so
