# Build tools, nothing in the partition: hdi-gen (build/build-hdi-gen.sh), which the HDI builds generate their
# headers with, and Android's bionic and libc++ from Nothing OS's system image (android/extract-bionic-link.sh), which
# the libraries we build for the Android root link against.
SRC="build/build-hdi-gen.sh platform/qcom/android/extract-bionic-link.sh"
build() {
    bash $REPO/build/build-hdi-gen.sh >/dev/null
    [ -f $WORK/bionic-link/libc.so ] || bash $QCOM/android/extract-bionic-link.sh >/dev/null
}
