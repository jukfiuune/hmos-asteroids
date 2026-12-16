# boot/: each layer's boot/ (common, then the platform's, then the device's), its init/*.cfg into init/, and the
# device's device.conf. init/ is root-only (0700), as the services component makes it.
SRC="common/boot platform/qcom/boot device/asteroids/boot device/asteroids/device.conf
    donor/pura70proplus-7.0.0.107/patches/runtime_patches.py"
build() {
    # The runtime patches against the donor (runtime_patches.py): prep.d/65-anco.sh carries one of them.
    python3 -I $DONORDIR/patches/runtime_patches.py $HB/donor/pura70proplus-7.0.0.107/x $REPO >/dev/null
    mkdir -p $R/boot $R/init
    chmod 700 $R/init
    for l in $COMMON $QCOM $DEVICE; do [ -d $l/boot ] && cp -a $l/boot/. $R/boot/; done
    cp $DEVICE/device.conf $R/boot/
    mv $R/boot/init/*.cfg $R/init/ && rmdir $R/boot/init
}
