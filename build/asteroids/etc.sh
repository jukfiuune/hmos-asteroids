# etc/: the configs prep.d/30-configs.sh binds over the donor's, derived from the donor's own (build/build-etc.sh).
SRC="build/build-etc.sh device/asteroids/device.conf common/init/oobe_page.json device/asteroids/camera/make-camera-profiles.py"
build() {
    bash $REPO/build/build-etc.sh $R >/dev/null
}
