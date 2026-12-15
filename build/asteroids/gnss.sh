# GNSS (gnss/build-gnss.sh): the vendor library location_host's gnss_interface_service dlopens, over the modem's QMI
# LOC, in place of the donor's, which drives Huawei's own GNSS chip; the test tool for checks from a shell. Uses
# modem's qrtr checkout.
DEPS="modem"
SRC="platform/qcom/gnss platform/qcom/audio/pd-mapper"
build() {
    bash $QCOM/gnss/build-gnss.sh >/dev/null
    mkdir -p $R/bin
    install -D -m 644 out-gnss/vendorGnssAdapter.so $R/vendor/lib64/hw/vendorGnssAdapter.so
    install -m 755 out-gnss/asteroids_gnss -t $R/bin
}
