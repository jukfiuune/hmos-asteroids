# USB (common/usb/build-usb.sh, docs/usb.md): usbguard, which alone changes M1's USB gadget (prep.d/55-usb.sh starts
# it), and HarmonyOS's USB device, port and MTP HDIs (native_usb_hdi_publisher, asteroids_usb_hdi).
DEPS="tools-hdi"
SRC="common/usb common/include"
build() {
    bash $COMMON/usb/build-usb.sh >/dev/null
    install -D -m 755 out-usb/usbguard $R/bin/usbguard
    install -D -m 755 out-usb/native_usb_hdi_publisher $R/system/bin/native_usb_hdi_publisher
}
