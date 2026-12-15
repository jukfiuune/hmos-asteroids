# The device's vendor rules and parameters: ueventd.config (the donor vendor's, then ueventd-asteroids.config: the
# display/GPU nodes, the modem's AT channel, which a modem restart recreates, RichTap) and asteroids.para (DDGR off,
# developer mode and debuggable).
SRC="device/asteroids/ueventd-asteroids.config device/asteroids/asteroids.para"
build() {
    mkdir -p $R/vendor/etc/param
    { cat $DONOR/../../vendor/etc/ueventd.config; echo; cat $DEVICE/ueventd-asteroids.config; } > $R/vendor/etc/ueventd.config
    install -m 644 $DEVICE/asteroids.para $R/vendor/etc/param/asteroids.para
}
