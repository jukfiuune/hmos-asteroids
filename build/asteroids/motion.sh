# Auto-rotate (motion/build-motion.sh): the donor's motion service, which Huawei runs in sensor_host, registered by
# native_motion_hdi_publisher (asteroids_motion_hdi, started at boot; msdp starts once it reports, gaps L20) over our
# motion VDI, which turns the accelerometer into screen rotation.
DEPS="tools-hdi sensors gpu"
SRC="platform/qcom/motion common/include"
EXT="$WORK/out-sensors/link $WORK/out-zink/link"
build() {
    bash $QCOM/motion/build-motion.sh >/dev/null
    mkdir -p $R/system/bin $R/vendor/lib64
    install -m 755 out-motion/native_motion_hdi_publisher -t $R/system/bin
    install -m 644 out-motion/libhdi_motion_impl.z.so -t $R/vendor/lib64
    mkdir -p $R/vendor/etc/param
    echo "bootevent.asteroids_motion_hdi.ready = sensor_host:sensor_host:0775:bool" > $R/vendor/etc/param/asteroids-motion.para.dac
}
