# Software PIN (pinauth/build-pinauth.sh): OpenHarmony's PIN backend in place of the donor's TEE-backed one, so a
# lock-screen PIN can be set; PINs are kept in /data/service/el1/public/pinauth (made in asteroids-desktop.cfg).
DEPS="tools-hdi"
SRC="common/pinauth common/include"
EXT="$HB/tools/openssl-headers"
build() {
    bash $COMMON/pinauth/build-pinauth.sh >/dev/null
    install -D -m 644 out-pinauth/libpin_auth_interface_service_3.0.z.so $R/vendor/lib64/libpin_auth_interface_service_3.0.z.so
}
