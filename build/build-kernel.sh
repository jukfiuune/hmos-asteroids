#!/bin/bash
# Builds the NullDebris asteroids kernel: gki_defconfig + pineapple_perf + asteroids_perf + harmony fragments.
set -e
. "$(dirname "$0")/env.sh"
. "$(dirname "$0")/kernel-env.sh"
# Skipped when the kernel source, these scripts, the banner values and the signing key are unchanged (build/step.sh).
. "$(dirname "$0")/step.sh"
key_sha() { local k=${KERNEL_SIGNING_KEY:-$HOME/.local/share/hmos-asteroids/kernel_signing_key.pem}; [ -f "$k" ] && sha256sum < "$k" | cut -c1-64 || true; }
KEY_SHA=$(key_sha)
STEP_SRC="build/build-kernel.sh build/kernel-env.sh"; STEP_GIT=src/kernel
STEP_ENV="KBUILD_BUILD_USER KBUILD_BUILD_HOST KBUILD_BUILD_VERSION KBUILD_BUILD_TIMESTAMP KEY_SHA"
STEP_OUT="src/out/kernel/arch/arm64/boot/Image.gz src/out/kernel/Module.symvers"
step_skip kernel
cd $HB/src/kernel
O=../out/kernel
mkdir -p $O
make -s O=$O gki_defconfig
KCONFIG_CONFIG=$O/.config scripts/kconfig/merge_config.sh -m -O $O $O/.config \
    arch/arm64/configs/vendor/pineapple_perf.config arch/arm64/configs/vendor/asteroids_perf.config \
    arch/arm64/configs/vendor/harmony.config
make -s O=$O olddefconfig
# The module signing key: a per-builder secret outside the repo and the build tree (KERNEL_SIGNING_KEY, default
# ~/.local/share/hmos-asteroids/kernel_signing_key.pem). The kernel embeds its certificate, so with the same key the
# same sources give the same kernel. Put in place with the record the kernel keeps of how it made the key, or it
# makes a new one; on a builder's first build the key the kernel makes is saved there.
KEY=${KERNEL_SIGNING_KEY:-$HOME/.local/share/hmos-asteroids/kernel_signing_key.pem}
HASH=$(sed -n 's/^CONFIG_MODULE_SIG_HASH="\(.*\)"/\1/p' $O/.config)
if [ -f "$KEY" ]; then
    mkdir -p $O/certs
    cat certs/default_x509.genkey > $O/certs/x509.genkey
    install -m 600 "$KEY" $O/certs/signing_key.pem
    printf 'savedcmd_certs/signing_key.pem := openssl req -new -nodes -utf8 -%s -days 36500 -batch -x509 -config certs/x509.genkey -outform PEM -out certs/signing_key.pem -keyout certs/signing_key.pem  2>&1\n' \
        $HASH > $O/certs/.signing_key.pem.cmd
fi
make O=$O -j10 Image.gz modules  # DTBs: build/build-dtb.sh
if [ -f "$KEY" ]; then
    cmp -s "$KEY" $O/certs/signing_key.pem || { echo "the kernel replaced the signing key" >&2; exit 1; }
else
    mkdir -p -m 700 "$(dirname "$KEY")" && install -m 600 $O/certs/signing_key.pem "$KEY"
    echo "new kernel signing key saved in $KEY (keep it: the kernel image depends on it)"
fi
echo BUILD-OK
KEY_SHA=$(key_sha)
step_done kernel
