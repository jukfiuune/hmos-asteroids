# Wi-Fi: the WLAN driver's config from Android's vendor (/vendor/firmware/wlan/qca_cld/qca6750/, where the driver looks;
# the driver itself, icnss2 with wifi/icnss2-no-dms-mac.patch, is in vendor_boot); an empty /vendor/firmware_mnt for
# prep.sh to put the modem partition's firmware on (the Wi-Fi processor's image is there); the wake-on-WLAN triggers
# for suspend (wifi/wowlan.c); sheng's Wi-Fi category preload (wifi/sheng, his compat/wifi), preloaded into wifi_host
# (services): answers Huawei's private CMD_WIFI_CATEGORY ioctl with the HE/EHT capabilities read over nl80211, so the
# status bar shows Wi-Fi 6/7, and sends the hotspot's country code (country_code_v134.c), which the donor's HAL sends
# as a command qcacld doesn't know. (The SDK's nl80211.h predates Wi-Fi 7: the kernel's
# NL80211_BAND_IFTYPE_ATTR_EHT_CAP_PHY is 9.) And wifi/roam-auth, preloaded into wpa_host (services): tells the donor's
# wpa_supplicant when the firmware authenticated a roam itself (docs/wifi.md, "Roaming"; tests: roam-auth/test/run.sh).
SRC="device/asteroids/wifi platform/qcom/wifi donor/pura70proplus-7.0.0.107/patches/runtime_patches.py"
build() {
    # The runtime patch this carries (country_code_v134.c) against the donor.
    python3 -I $DONORDIR/patches/runtime_patches.py $HB/donor/pura70proplus-7.0.0.107/x $REPO >/dev/null
    mkdir -p $R/vendor/firmware_mnt $R/bin $R/system/lib64 out-services out-framework
    install -D -m 644 $DEVICE/wifi/WCNSS_qcom_cfg.ini $R/vendor/firmware/wlan/qca_cld/qca6750/WCNSS_qcom_cfg.ini
    $N/llvm/bin/clang --target=aarch64-linux-ohos --sysroot=$N/sysroot -O2 -Wall -Wextra -fuse-ld=lld -static \
        $QCOM/wifi/wowlan.c -o out-services/wowlan
    install -D -m 755 out-services/wowlan $R/bin/wowlan
    $CC -std=gnu11 -DNL80211_BAND_IFTYPE_ATTR_EHT_CAP_PHY=9 -shared -fPIC -Wl,-z,defs $QCOM/wifi/sheng/wifi_category_ioctl_v134.c $QCOM/wifi/sheng/wifi_caps_v134.c \
        $QCOM/wifi/sheng/country_code_v134.c -o out-framework/libsheng_wifi_category.so
    install -m 644 out-framework/libsheng_wifi_category.so $R/system/lib64/
    $CC -Werror -fvisibility=hidden -Wl,-z,defs $QCOM/wifi/roam-auth/roam_auth.c -o out-framework/libasteroids_wpa_roam_auth.so
    install -m 644 out-framework/libasteroids_wpa_roam_auth.so $R/system/lib64/
}
