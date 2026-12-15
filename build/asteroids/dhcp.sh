# dhcp/: Alpine's busybox-extras and musl's loader (m2root.tar.gz, fetch-sources.sh tools) for M1's DHCP server on
# the USB network.
SRC=""
EXT="$WORK/m2root.tar.gz"
build() {
    mkdir -p $R/dhcp/bin $R/dhcp/lib $R/dhcp/tmp
    tar -xzf m2root.tar.gz -C $R/dhcp --strip-components=1 m2root/bin/busybox-extras m2root/lib/ld-musl-aarch64.so.1
    ln -s ld-musl-aarch64.so.1 $R/dhcp/lib/libc.musl-aarch64.so.1
}
