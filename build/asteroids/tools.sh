# Test and boot tools: slot_success (marks the boot slot successful after the handoff) and tap (injects touches,
# bin/tap <x> <y>), static for M1's busybox; the UI stress test (stress/stress.sh).
SRC="platform/qcom/services/slot_success.c common/services/tap.c common/stress/stress.sh"
build() {
    mkdir -p out-services
    for t in $QCOM/services/slot_success $COMMON/services/tap; do
        $N/llvm/bin/clang --target=aarch64-linux-ohos --sysroot=$N/sysroot -O2 -Wall -Wextra -fuse-ld=lld -static \
            $t.c -o out-services/$(basename $t)
        install -D -m 755 out-services/$(basename $t) $R/bin/$(basename $t)
    done
    install -D -m 755 $COMMON/stress/stress.sh $R/stress/stress.sh
}
