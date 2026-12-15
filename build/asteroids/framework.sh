# The framework: sheng's software key stores and fallbacks, and the donor's libraries patched (in system/ and the
# /vendor overlay), and our signing identity in the HAP trust config.
#  - No TEE, so no working HUKS: sheng's software key stores. accountmgr preloads the account-file HMAC (services);
#    the database crypto libraries are pointed at libdbkeys.so (patch-huks-imports.py).
#  - No code-signing kernel support: fs-verity enabling at install skipped (patch-code-sign.py), and the profile-key
#    enrollment, which opens /dev/code_sign, a no-op success (patch-key-enable.py), so apps we sign with a debug
#    profile install.
#  - sheng's client-library patches, found again in our donor (patch-insns.py): SceneBoard's UI thread no longer
#    blocks on services that can't come up, and the time service skips a clock Linux lacks. Plus ours: powermgr hears
#    about every touch while the screen is on, memmgr starts without Huawei's memcg extensions, msdp stops retrying a
#    missing HDI past its watchdog, and the Android container manager serves our re-signed DroiTong. (The composer
#    service's patch is display's. sheng's rs-commit-sync isn't needed: the kernel reports one-way binder senders.)
#  - A software HUKS: OpenHarmony's key engine in place of the HDI's TEE client (framework/build-huks-engine.sh), in
#    the /vendor overlay; huks_service then publishes SA 3510, so HUKS keys work (no hardware protection).
#  - sheng's fallbacks for services we can't run. EL5 (the per-app file-key service for the strongest encryption
#    class) needs the TEE: installs gets "unavailable" at once instead of a multi-second load timeout per app
#    (preloaded, services). The SceneBoard ones (optional SAs listed in /system/etc/sceneboard-optional-sa.list, and
#    Wi-Fi) are built but not preloaded anywhere yet; they filter on SceneBoard's process name.
#  - Our developer signing identity added to the donor's HAP trust config (prep.sh binds these over
#    /system/etc/security/), so apps signed with tools/asteroids-signing/ install. The trusted root: the public root
#    certificate in the repo (gen-pki.sh's, whose keys sign our apps), or another given as ASTEROIDS_ROOT_CA.
SRC="common/framework common/include common/signing/merge-trust.py common/signing/asteroids-root.cer
     donor/pura70proplus-7.0.0.107/patches"
EXT="$HB/tools/openssl-headers ${ASTEROIDS_ROOT_CA:-}"
build() {
    local L=$WORK/ohos-link f lib prefix names
    mkdir -p $L out-framework $R/system/lib64 $R/vendor/lib64/passthrough/indirect $R/etc/security
    for f in chipset-sdk-sp/libcrypto_openssl.z.so chipset-sdk/libhukssdk.z.so; do
        [ -f $L/$(basename $f) ] || cat $DONOR/lib64/$f > $L/$(basename $f)
    done
    $CC -Wl,--version-script=$COMMON/framework/account_hmac.map $COMMON/framework/account_hmac.c $L/libcrypto_openssl.z.so \
        -Wl,--allow-shlib-undefined -o out-framework/libsheng_account_hmac.so
    $CC -Wl,--version-script=$COMMON/framework/db_key.map -Wl,-soname,libdbkeys.so $COMMON/framework/db_key.c $L/libhukssdk.z.so \
        $L/libcrypto_openssl.z.so -Wl,--allow-shlib-undefined -o out-framework/libdbkeys.so
    while read -r lib prefix names; do
        cat $DONOR/lib64/$lib > out-framework/$lib.donor
        python3 $DONORDIR/patches/patch-huks-imports.py out-framework/$lib.donor out-framework/$lib $prefix $names >/dev/null
    done <<'LIBS'
librelational_store_crypt.z.so S Abort Finish GenerateKey GenerateRandom Init KeyExist Update
libkv_store_crypt.z.so S Decrypt Encrypt GenerateKey GenerateRandom KeyExist
libdistributeddatasvcfwk.z.so D Decrypt Encrypt GenerateKey GenerateRandom KeyExist
LIBS
    cat $DONOR/lib64/libcode_sign_utils.z.so > out-framework/libcode_sign_utils.z.so.donor
    python3 $DONORDIR/patches/patch-code-sign.py out-framework/libcode_sign_utils.z.so.donor out-framework/libcode_sign_utils.z.so \
        >/dev/null
    cat $DONOR/lib64/libkey_enable.z.so > out-framework/libkey_enable.z.so.donor
    python3 $DONORDIR/patches/patch-key-enable.py out-framework/libkey_enable.z.so.donor out-framework/libkey_enable.z.so >/dev/null
    for f in platformsdk/libaudio_policy_client.z.so platformsdk/libsensor_client.z.so \
             libsps_privacy_indicator_service_intf.z.so platformsdk/libwifi_sdk.z.so \
             platformsdk/libnet_tether_manager_if.z.so platformsdk/libcli_tool_client.z.so libpowermgrservice.z.so \
             libtime_system_ability.z.so platformsdk/libsensor_utils.z.so libmemmgrservice.z.so libmovement_ar.z.so \
             libhmos_fusion_manager.z.so; do
        cat $DONOR/lib64/$f > out-framework/$(basename $f).donor
        python3 $DONORDIR/patches/patch-insns.py $(basename $f) out-framework/$(basename $f).donor out-framework/$(basename $f) >/dev/null
        install -D -m 644 out-framework/$(basename $f) $R/system/lib64/$f
    done
    bash $COMMON/framework/build-huks-engine.sh out-framework/libhuks_ca_hdi.z.so >/dev/null
    install -m 644 out-framework/libhuks_ca_hdi.z.so $R/vendor/lib64/passthrough/indirect/
    $CC -std=gnu11 $COMMON/framework/el5_unavailable.c -o out-framework/libsheng_el5_unavailable.so
    $CC -std=gnu11 -ldl $COMMON/framework/wifi_ui_unavailable.c -o out-framework/libsheng_wifi_ui_unavailable.so
    $N/llvm/bin/clang++ --target=aarch64-linux-ohos --sysroot=$N/sysroot -O2 -Wall -Wextra -fuse-ld=lld -std=c++17 \
        -fno-exceptions -fno-rtti -nostdlib++ -shared -fPIC -Wl,-z,relro,-z,now $COMMON/framework/sceneboard_optional_sa.cpp -ldl \
        -o out-framework/libsheng_sceneboard_optional_sa.so
    for f in libsheng_account_hmac.so libdbkeys.so librelational_store_crypt.z.so libkv_store_crypt.z.so \
             libdistributeddatasvcfwk.z.so libcode_sign_utils.z.so libkey_enable.z.so libsheng_el5_unavailable.so \
             libsheng_wifi_ui_unavailable.so libsheng_sceneboard_optional_sa.so; do
        install -m 644 out-framework/$f $R/system/lib64/
    done
    local ROOTCA=${ASTEROIDS_ROOT_CA:-$COMMON/signing/asteroids-root.cer}
    [ -f $ROOTCA ] || { echo "no signing root $ROOTCA" >&2; exit 1; }
    python3 $COMMON/signing/merge-trust.py $DONOR/etc/security $R/etc/security $ROOTCA
}
