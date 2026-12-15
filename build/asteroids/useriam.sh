# Software user auth (sheng's, useriam/build-useriam.sh): useriam can answer "no credential enrolled", so the lock
# screen unlocks. The libraries replace the donor's TEE-backed ones under their own names; useriam runs only the core
# user-auth abilities (useriam/useriam.json, as sheng does) and PIN auth, without face, fingerprint or companion auth.
DEPS="tools-hdi"
SRC="common/useriam common/include"
EXT="$HB/tools/openssl-headers"
build() {
    bash $COMMON/useriam/build-useriam.sh >/dev/null
    mkdir -p $R/vendor/lib64
    for f in libsheng_userauth_4_0.so libuser_auth_interface_service_4.1.z.so libuser_auth_driver.z.so; do
        install -m 644 out-useriam/$f $R/vendor/lib64/
    done
    install -D -m 644 $COMMON/useriam/useriam.json $R/system/profile/useriam.json
}
