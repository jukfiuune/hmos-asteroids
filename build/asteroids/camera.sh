# Camera: HarmonyOS's camera host (camera/build-camera.sh; asteroids_camera_hdi, also the torch) and the bridge's
# Android side (qcom/camera/build-camera.sh: camserver and propd for the camera root, android/camera; camtool).
DEPS="tools-hdi sensors gpu"
SRC="platform/qcom/camera platform/qcom/android/logdw.c platform/qcom/android/propd.c device/asteroids/camera common/include"
EXT="$WORK/out-sensors/link $WORK/out-zink/link $WORK/bionic-link"
build() {
    bash $QCOM/camera/build-camera.sh >/dev/null
    bash $DEVICE/camera/build-camera.sh >/dev/null
    mkdir -p $R/system/bin $R/bin
    install -m 755 out-camera/camera_host -t $R/system/bin
    install -m 755 out-camera/camtool -t $R/bin
    install -D -m 644 out-camera/libcamserver.so out-camera/libpropd.so -t $R/android/camera
}
