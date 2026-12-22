#!/bin/bash
# Tests roam_auth.c on the PC, with nothing but the donor's files: test_unit.c natively (sanitizers, random input), then
# the donor's own supplicant under qemu-aarch64 against a simulated kernel and access points (simkernel.py), in a
# sandbox without a network. Needs bubblewrap, qemu-user-static, python-cryptography. About 2 minutes.
#   run.sh [output directory (default: a new one under /tmp)] [part of a case's name...]
# LIB=<libasteroids_wpa_roam_auth.so>: test that one (the image's) instead of a fresh build.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
HB=${HARMONY_BUILD:-$HOME/harmony-build}
N=$HB/ohos/sdk/native
X=$HB/donor/pura70proplus-7.0.0.107/x
OUT=${1:-$(mktemp -d /tmp/roam-auth.XXXXXX)}
[ $# -gt 0 ] && shift
mkdir -p "$OUT/bin" "$OUT/work"
OUT=$(cd "$OUT" && pwd)
CC="$N/llvm/bin/clang --target=aarch64-linux-ohos --sysroot=$N/sysroot -std=gnu11 -O2 -Wall -Wextra -Werror -fuse-ld=lld"
cc -std=gnu11 -g -O1 -Wall -Wextra -Wno-unused-but-set-variable -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$HERE/test_unit.c" -o "$OUT/bin/test_unit" -ldl -lpthread
"$OUT/bin/test_unit"
if [ -n "$LIB" ]; then cp "$LIB" "$OUT/bin/libasteroids_wpa_roam_auth.so"; else
    $CC -shared -fPIC -fvisibility=hidden -Wl,-z,defs "$HERE/../roam_auth.c" -o "$OUT/bin/libasteroids_wpa_roam_auth.so"
fi
$CC -Wno-pointer-arith "$HERE/donor_wpa.c" -o "$OUT/bin/donor_wpa"
cp "$(command -v qemu-aarch64-static)" "$OUT/bin/qemu"
exec python3 -B "$HERE/test_roam.py" "$X" "$OUT/bin" "$OUT/work" "$@"
