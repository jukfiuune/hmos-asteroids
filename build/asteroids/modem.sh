# Modem: Linaro's rmtfs and tqftpserv (modem/build-modem.sh), the SIM activator (asteroids_uim), the AT proxy the RIL
# vendor library talks through (asteroids_atd, a HarmonyOS service) and the data call tool it runs (asteroids_data);
# OpenHarmony's reference RIL vendor library, built with both slots and the baseband version
# (modem/build-ril-vendor.sh), over the donor's copy.
SRC="platform/qcom/modem platform/qcom/audio/pd-mapper"
build() {
    bash $QCOM/modem/build-modem.sh $WORK/out-modem >/dev/null
    bash $QCOM/modem/build-ril-vendor.sh $WORK/out-modem >/dev/null
    mkdir -p $R/bin $R/system/bin
    install -m 755 out-modem/rmtfs out-modem/tqftpserv out-modem/asteroids_uim -t $R/bin
    install -m 755 out-modem/asteroids_atd out-modem/asteroids_data -t $R/system/bin
    install -D -m 644 out-modem/libril_vendor.z.so $R/vendor/lib64/libril_vendor.z.so
}
