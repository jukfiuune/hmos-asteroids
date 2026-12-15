# Sourced by the scripts that build the kernel, its modules and the boot images: the kernel toolchain and the build
# identity, so the results don't follow the host.
#   - clang, lld and LLVM's tools 23.1.3 (fetch-sources.sh tools: Arch Linux's packages, extracted to
#     tools/llvm-23.1.3), the compiler of the kernel and modules last flashed; the host's clang has moved on
#   - no pahole (so no BTF), whatever the host has
#   - the kernel's build banner (uname -v, /proc/version): fixed user, host, build number and time, overridable
#   - pkg-config for the kernel's host tools (extract-cert, sign-file), which need OpenSSL 3's ENGINE API: the host's
#     OpenSSL 3 compatibility package (Arch: openssl-3) when the default libcrypto is OpenSSL 4
L=$HB/tools/llvm-23.1.3/usr
[ -x $L/bin/clang ] || { echo "no $L/bin/clang: run build/fetch-sources.sh tools" >&2; exit 1; }
export PATH=$L/bin:$PATH LD_LIBRARY_PATH=$L/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
export ARCH=arm64 LLVM=1 LLVM_IAS=1
# No pahole, as when the flashed kernel was built (the host got pahole 1.32 on 2026-11-23): with it, Kconfig turns
# on DEBUG_INFO_BTF and the kernel and modules carry BTF type data. The Makefile assigns PAHOLE, so only a command-line
# value overrides it; variables in MAKEFLAGS count as command-line ones, for every make below.
export MAKEFLAGS="PAHOLE=/nonexistent/pahole${MAKEFLAGS:+ $MAKEFLAGS}"
export KBUILD_BUILD_USER=${KBUILD_BUILD_USER:-builder} KBUILD_BUILD_HOST=${KBUILD_BUILD_HOST:-builder-pc}
export KBUILD_BUILD_VERSION=${KBUILD_BUILD_VERSION:-1}
export KBUILD_BUILD_TIMESTAMP=${KBUILD_BUILD_TIMESTAMP:-Mon Nov 16 19:25:52 EET 2026}
[ -d /usr/lib/openssl-3/pkgconfig ] && export PKG_CONFIG_PATH=/usr/lib/openssl-3/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}
