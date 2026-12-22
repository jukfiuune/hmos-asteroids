#!/bin/bash
# Fetches every outside source the builds read into the build tree ($HARMONY_BUILD, default ~/harmony-build), at the
# commits this port was built from, and applies our changes to the ones we change (the kernel, the two Mesa trees).
# Safe to run again: what is already there is left alone. Run on the build machine after `./port sync` (it reads the
# patches from $HARMONY_BUILD/repo, i.e. from this repo). The donor firmware is not fetched here: README.md, step 2.
#
#   fetch-sources.sh [kernel|ohos|mesa|tools]...    (default: all)
# Downloads are checked against their sha256. FETCH_CACHE=<dir> (default ~/harmony-cache/files) is looked in first,
# by file name: build/fetch-cache.txt lists the files no longer (or not reliably) on their servers.
set -e
HB=${HARMONY_BUILD:-$HOME/harmony-build}
REPO=$(cd "$(dirname "$0")/.." && pwd)
FETCH_CACHE=${FETCH_CACHE:-$HOME/harmony-cache/files}
mkdir -p $HB && cd $HB

pin() {  # pin <dir> <git url> <commit> [sparse paths...]: a checkout of exactly that commit
    local d=$1 url=$2 c=$3; shift 3
    if [ -d $d/.git ]; then   # at the pin, or on top of it (src/kernel's "harmony" branch)
        git -C $d merge-base --is-ancestor $c HEAD 2>/dev/null ||
            { echo "$d is not at its pinned commit $c (an unfinished or older fetch?): move it away and run this again" >&2; return 1; }
        echo "have $d"; return
    fi
    mkdir -p $d && git -C $d init -q && git -C $d remote add origin $url
    [ $# -gt 0 ] && git -C $d sparse-checkout set "$@"
    git -C $d fetch -q --depth 1 origin $c 2>/dev/null || git -C $d fetch -q origin
    git -C $d -c advice.detachedHead=false checkout -q $c
    echo "got $d ($url @ ${c:0:12})"
}

fetch() {  # fetch <file> <sha256> <url>...: the file, from FETCH_CACHE or the first URL that gives those bytes
    local f=$1 h=$2 u; shift 2
    if [ -f "$f" ] && echo "$h  $f" | sha256sum -c --quiet 2>/dev/null; then return; fi
    mkdir -p "$(dirname "$f")"
    if [ -n "$FETCH_CACHE" ] && [ -f "$FETCH_CACHE/$(basename "$f")" ]; then
        cp "$FETCH_CACHE/$(basename "$f")" "$f.part"
        echo "$h  $f.part" | sha256sum -c --quiet && { mv "$f.part" "$f"; return; }
    fi
    for u in "$@"; do
        curl -sfL -o "$f.part" "$u" && echo "$h  $f.part" | sha256sum -c --quiet 2>/dev/null && { mv "$f.part" "$f"; return; }
    done
    rm -f "$f.part"
    echo "fetch: $(basename "$f") (sha256 $h) is neither in FETCH_CACHE ($FETCH_CACHE) nor at $*" >&2
    grep -q "^$(basename "$f") " $REPO/build/fetch-cache.txt &&
        echo "fetch: its server no longer has it (build/fetch-cache.txt): put a copy in FETCH_CACHE" >&2
    return 1
}

kernel() {
    # NullDebris's LineageOS kernel for the Nothing Phone (3a), its devicetrees, the Qualcomm/Nothing modules and the
    # device tree (BoardConfig.mk lists the external modules).
    local ND=https://github.com/NullDebris
    pin src/kernel $ND/android_kernel_nothing_sm7635 3fd63df64c0f141412e17ef2faeeb695e85ba19d
    pin src/kernel-devicetrees $ND/android_kernel_nothing_sm7635-devicetrees e0eb1dc2235850f9f966bfb3294967d06c00a0f1
    pin src/kernel-modules $ND/android_kernel_nothing_sm7635-modules 0f520a49516e61c9de9092b6648ef5eb7c878b71
    pin src/device $ND/android_device_nothing_asteroids affc7d4a3e849f3ea399a1e7c2ef61c5ecfaa465
    ln -sfn kernel-devicetrees src/sm7635-devicetrees
    ln -sfn kernel-modules src/sm7635-modules
    # Qualcomm's PAL headers, for the audio bridge.
    pin src/arpal-lx https://git.codelinaro.org/clo/le/platform/vendor/qcom/opensource/arpal-lx.git \
        4cc35aa593b862548a9a118bf01355b15177c13b
    # What apply-ohos-ipc.sh diffs: OpenHarmony's 6.6 kernel against the upstream release it is based on.
    pin ref/ohos-kernel-6.6 https://gitee.com/openharmony/kernel_linux_6.6.git 05abe5cb2815cc7a2ebb64669a347884db467f6d
    if [ ! -d ref/linux-6.6.101 ]; then
        fetch ref/linux-6.6.101.tar.xz 8c4ff2869736538b9b0d88ea8dbf0332b79c6ecc40a32066768a754df1fae1c0 \
            https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-6.6.101.tar.xz
        tar -xJf ref/linux-6.6.101.tar.xz -C ref
    fi
    # Our changes, in order: OpenHarmony's binder and access token driver (a "harmony" branch with two commits), the
    # one-way binder sender pid, the haptic chip init, OpenHarmony's memory management, icnss2 without the modem's MAC;
    # the config fragment.
    git -C src/kernel rev-parse --verify -q harmony >/dev/null || bash $REPO/common/kernel/apply-ohos-ipc.sh
    python3 $REPO/common/kernel/binder-oneway-pid.py src/kernel
    local p=$REPO/device/asteroids/vibrator/hapticdrv-chip-init.patch
    git -C src/kernel apply --check -R $p 2>/dev/null || git -C src/kernel apply $p
    # OpenHarmony's memcg extensions and zswapd (0001), then ours on top (0002 MGLRU reclaim, 0003 the donor's name for
    # the pressure file, 0004 its format): common/kernel/hyperhold. They stack (later ones touch earlier ones' files), so
    # only the topmost one in the tree reverse-applies cleanly: those up to it are in, the ones after it are applied.
    local h hs=($REPO/common/kernel/hyperhold/000[1-9]-*.patch) top=-1 i
    for ((i = ${#hs[@]} - 1; i >= 0; i--)); do
        git -C src/kernel apply --check -R ${hs[i]} 2>/dev/null && { top=$i; break; }
    done
    for ((i = top + 1; i < ${#hs[@]}; i++)); do git -C src/kernel apply ${hs[i]}; done
    # access_token_id answers foreign ioctls (isatty's TCGETS) with -ENOTTY instead of a log line each (gaps P12).
    p=$REPO/common/kernel/accesstokenid-quiet-foreign-ioctl.patch
    git -C src/kernel apply --check -R $p 2>/dev/null || git -C src/kernel apply $p
    # A killed process leaves a frozen freezer group, so a dead Android container with frozen apps goes (gaps Q16).
    p=$REPO/common/kernel/freezer-killed-tasks.patch
    git -C src/kernel apply --check -R $p 2>/dev/null || git -C src/kernel apply $p
    p=$REPO/platform/qcom/wifi/icnss2-no-dms-mac.patch
    git -C src/kernel-modules apply --check -R $p 2>/dev/null || git -C src/kernel-modules apply $p
    cp $REPO/common/kernel/harmony.config src/kernel/arch/arm64/configs/vendor/harmony.config
}

ohos() {
    # The OpenHarmony 6.1 SDK: only its Linux native toolchain and sysroot are used (ohos/sdk/native).
    if [ ! -d ohos/sdk/native ]; then
        mkdir -p ohos/sdk
        # SDK 6.1.0.31 (native toolchain 6.1.0.31, API 23).
        fetch ohos/sdk.tar.gz b833b75a64ee46bbd7880921abbb49b733ec5c8171b6684c9b524d57f624cee0 \
            https://repo.huaweicloud.com/openharmony/os/6.1-Release/ohos-sdk-windows_linux-public.tar.gz
        local t; t=$(mktemp -d)
        tar -xzf ohos/sdk.tar.gz -C $t
        unzip -q "$(find $t -path '*linux*' -name 'native-linux-*.zip' | head -1)" -d ohos/sdk
        rm -rf $t
    fi
    # Headers and IDL the HDI services, VDIs and fallbacks build against.
    local G=https://gitee.com/openharmony
    pin ohos/src/drivers_interface $G/drivers_interface.git 83043df7f5b93e65a21599966f6e043f13211325
    pin ohos/src/drivers_peripheral $G/drivers_peripheral.git c4579da480cc524ad6229d90c5c5fd65d675ceab
    pin ohos/src/drivers_hdf_core $G/drivers_hdf_core.git c5b2c04a7303f0e7d203a56dd064be59a25ee4de
    pin ohos/src/commonlibrary_c_utils $G/commonlibrary_c_utils.git 634d5c9d0aa3642f697938c7e5706e53ec069ba1
    pin ohos/src/communication_ipc $G/communication_ipc.git ec9f4f4bd643adb8d0c9b9baef42a50816cf62d3
    pin ohos/src/hiviewdfx_hilog $G/hiviewdfx_hilog.git edbfe7c162e1d3be5838dbb8d6f88080a01206a5
    pin ohos/src/graphic_graphic_2d $G/graphic_graphic_2d.git 46a11e91c9709942196ad2a7afea2e0fcd1349f3
    pin ohos/src/graphic_graphic_surface $G/graphic_graphic_surface.git 58fda6c05148e122f5d4ed146d34f85727b36a65
    pin ohos/src/multimedia_camera_framework $G/multimedia_camera_framework.git 9873dd191f59efda885bc06897acf9b0660de8f2
    pin ohos/src/third_party_bounds_checking_function $G/third_party_bounds_checking_function.git \
        2ae82839ecaaa7d031e66ccbd2076d671acfd615
    pin ohos/src/third_party_openmax $G/third_party_openmax.git 8e512e6ea60daab56c5a47fb8a2468f483f59d2b
    pin ohos/src/security_huks $G/security_huks.git 3d7efd14182eb3486eee6e0db0a176b6cfb43e11 \
        build frameworks interfaces/inner_api/huks_standard/main/include services utils
    pin ohos/src-new/drivers_interface $G/drivers_interface.git 83043df7f5b93e65a21599966f6e043f13211325 power sensor
    pin ohos/src-new/graphic_graphic_2d $G/graphic_graphic_2d.git 46a11e91c9709942196ad2a7afea2e0fcd1349f3
    pin ohos/third_party/bounds_checking_function $G/third_party_bounds_checking_function.git \
        2ae82839ecaaa7d031e66ccbd2076d671acfd615
}

mesa() {
    # Turnip: Mesa main plus our patch (docs/gpu.md); Zink and EGL: OpenHarmony's Mesa fork plus ours.
    mkdir -p m2
    if [ ! -d m2/mesa/.git ]; then
        pin m2/mesa https://gitlab.freedesktop.org/mesa/mesa.git 0d234946736de1f290f31eba328b1385be949afc
        git -C m2/mesa apply $REPO/platform/qcom/gpu/patches/turnip-asteroids.patch
    fi
    # libdrm for the composer VDI (static, built by platform/qcom/gpu/build-turnip.sh).
    pin m2/libdrm https://gitlab.freedesktop.org/mesa/drm.git 38ec7dbd4df3141441afafe5ac62dfc9df36a77e
    if [ ! -d m2/mesa-ohos/.git ]; then
        pin m2/mesa-ohos https://gitee.com/openharmony/third_party_mesa3d.git ea74a6339917390657db153cb9792f9ccac9f5ae
        git -C m2/mesa-ohos apply $REPO/platform/qcom/gpu/patches/zink-ohos.patch
    fi
}

tools() {
    # hap-sign-tool (its dist/ holds the jar and the profile templates sign-hap.sh uses).
    pin tools/hapsigner https://github.com/openharmony/developtools_hapsigner.git 24ef0c843d94f68d16975cac42e377f31def48c6
    # The devicetree tools LineageOS's kernel build uses for this device (BOARD_USES_QCOM_MERGE_DTBS_SCRIPT), built by
    # build/build-dtb.sh: AOSP's dtc (fdtget, fdtput, fdtoverlay), LineageOS's dtc (fdtoverlaymerge) and its
    # merge_dtbs.py, at the commits the last dtb/dtbo were made with.
    pin tools/aosp-dtc https://android.googlesource.com/platform/external/dtc 4b57bc5a0c253818eb19e32ab6181a1726349bec
    pin tools/los-dtc https://github.com/LineageOS/android_external_dtc 88db315474e5ca22d049893e17e194bd154dfcc4
    fetch tools/merge_dtbs.py 72f0ae9714e00a98501b5dfd21af056e7bcb69c9541b7e9d61f8b895a6ce69e8 \
        https://raw.githubusercontent.com/LineageOS/android_vendor_lineage/64513aab516029bfb4ed3f2994ebf7a6df409983/build/tools/merge_dtbs.py
    # erofs-utils: build/build-erofs-utils.sh fetches and builds it.
    [ -x tools/erofs-utils/bin/mkfs.erofs ] || bash $REPO/build/build-erofs-utils.sh
    # OpenSSL's headers, for the software HUKS engine, useriam and pinauth (they link the donor's libcrypto_openssl):
    # Arch Linux's openssl 3.6.5-1 package, the headers the last builds used, so the build doesn't follow the host's.
    if [ ! -d tools/openssl-headers/include/openssl ]; then
        mkdir -p tools/openssl-headers
        curl -sfL -o tools/openssl-headers/openssl-3.6.5-1-x86_64.pkg.tar.zst \
            https://archive.archlinux.org/packages/o/openssl/openssl-3.6.5-1-x86_64.pkg.tar.zst
        echo "be0a07ef3d8ffa878732b138e98dee26559527212cb941fc5f6c282545c787cc  tools/openssl-headers/openssl-3.6.5-1-x86_64.pkg.tar.zst" |
            sha256sum -c --quiet
        tar -xf tools/openssl-headers/openssl-3.6.5-1-x86_64.pkg.tar.zst -C tools/openssl-headers --strip-components=1 \
            usr/include/openssl
    fi
    # flex 2.6.4 (Arch Linux's 2.6.4-6 package) for the two Mesa builds: the lexers it generates go into Turnip and
    # libgallium, and the host's flex (2.7 since 2026-11-23) generates different ones.
    if [ ! -x tools/flex/usr/bin/flex ]; then
        fetch tools/flex/flex-2.6.4-6-x86_64.pkg.tar.zst 2a4479da79f8f50c940c4bcc7b5c5945081af3f6d8ebbec802d5118800a184ae \
            https://archive.archlinux.org/packages/f/flex/flex-2.6.4-6-x86_64.pkg.tar.zst
        tar -xf tools/flex/flex-2.6.4-6-x86_64.pkg.tar.zst -C tools/flex usr/bin/flex
    fi
    # The kernel toolchain (build/kernel-env.sh): Arch Linux's clang, lld, llvm and llvm-libs 23.1.3, the compiler of
    # the kernel and modules last flashed.
    if [ ! -x tools/llvm-23.1.3/usr/bin/clang ]; then
        local p h
        for p in clang:7374b7b800331cc1d17ede47119abd83f1fea0e2e43a6010be60c830c46bc752 \
                 lld:9fac561e9ffc6b6e3f2749c2e691c2cfe6f234a01d08798556665e6ccbf0366f \
                 llvm:f2aafe4358b8ae6e63a64506aa51c9f05c7208580753d7a019339dee2957cd56 \
                 llvm-libs:e475b9929dec86fba26c25aa31116d3f6690dc393e8c5089f6b8d9403b5e1d3b; do
            h=${p#*:}; p=${p%%:*}
            fetch tools/llvm-23.1.3/$p-23.1.3-2-x86_64.pkg.tar.zst $h \
                https://archive.archlinux.org/packages/${p:0:1}/$p/$p-23.1.3-2-x86_64.pkg.tar.zst
            tar -xf tools/llvm-23.1.3/$p-23.1.3-2-x86_64.pkg.tar.zst -C tools/llvm-23.1.3 --exclude=usr/include --exclude=usr/share usr
        done
    fi
    # Alpine's static busybox (M1's shell and tools) and, for M1's DHCP server, busybox-extras and musl's loader.
    # Alpine's mirrors keep only each branch's newest build, so these URLs go stale: the sha256 is what counts
    # (busybox-static r31 as v3.24 built it is no longer on any mirror; see build/fetch-cache.txt).
    local A=https://dl-cdn.alpinelinux.org/alpine t
    if [ ! -f tools/busybox/x/bin/busybox.static ]; then
        fetch tools/busybox/busybox-static-1.37.0-r31.apk 965777e06b94bf11981d5f4ecdfcd577879f4b0dda544294d1dd3f72b217bc75 \
            $A/v3.24/main/aarch64/busybox-static-1.37.0-r31.apk
        mkdir -p tools/busybox/x
        tar -xzf tools/busybox/busybox-static-1.37.0-r31.apk -C tools/busybox/x 2>/dev/null
    fi
    if [ ! -f m2/m2root.tar.gz ]; then
        fetch tools/alpine/busybox-extras-1.37.0-r21.apk a87a2fbf8eab77b16794e5ac37f147730352e955fed2c034d8e4f3b72ab7ea16 \
            $A/v3.22/main/aarch64/busybox-extras-1.37.0-r21.apk
        fetch tools/alpine/musl-1.2.5-r13.apk d616c430bcbe0bf452b7f6ea2669f2cad14e85644a7599f4f495115d021742ef \
            $A/v3.22/main/aarch64/musl-1.2.5-r13.apk
        t=$(mktemp -d); mkdir -p $t/m2root m2
        for pkg in busybox-extras-1.37.0-r21 musl-1.2.5-r13; do
            tar -xzf tools/alpine/$pkg.apk -C $t/m2root 2>/dev/null
        done
        tar -czf m2/m2root.tar.gz -C $t m2root && rm -rf $t
    fi
}

for step in ${*:-kernel ohos mesa tools}; do $step; done
echo "sources in $HB"
