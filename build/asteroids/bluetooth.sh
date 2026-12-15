# Bluetooth: sheng's bridge to Qualcomm's HAL and the vendor library prep.sh binds, for the Android root
# (android/bluetooth, with the HCI test tool), and the HCI HDI publisher (bluetooth/build-bluetooth.sh).
DEPS="tools-hdi"
SRC="platform/qcom/bluetooth common/include"
EXT="$WORK/bionic-link"
build() {
    bash $QCOM/bluetooth/build-bluetooth.sh >/dev/null
    install -D -m 644 out-bluetooth/libsheng_bt_bridge.so out-bluetooth/libbt_vendor_sheng.so -t $R/android/bluetooth
    install -m 755 out-bluetooth/bt_hci_test -t $R/android/bluetooth
    install -D -m 755 out-bluetooth/native_bt_hdi_publisher $R/system/bin/native_bt_hdi_publisher
}
