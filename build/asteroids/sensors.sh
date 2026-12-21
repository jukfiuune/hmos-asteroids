# Sensors (sheng's design, sensors/build-sensors.sh): Android's sscrpcd sensorspd starts the ADSP's sensor framework,
# sheng's sensor HDI reads it over QMI and native_sensor_hdi_publisher registers it (asteroids_sensor_hdi in
# asteroids-desktop.cfg) at boot; the donor's sensors service starts once it reports ready, a parameter sensor_host may
# set (asteroids-sensor.para.dac). It publishes the declared sensor list (sensors.list, from asteroids-sensors.list) at
# once and checks it against SSC later (asteroids.sensors.declared). Also the donor link libraries motion, vibrator and
# camera use (out-sensors/link).
DEPS="tools-hdi"
SRC="platform/qcom/sensors platform/qcom/audio/pd-mapper common/include"
build() {
    bash $QCOM/sensors/build-sensors.sh >/dev/null
    mkdir -p $R/system/bin $R/system/lib64 $R/vendor/etc/param
    install -m 755 out-sensors/native_sensor_hdi_publisher out-sensors/native_sensor_check -t $R/system/bin
    install -m 644 out-sensors/libsensor_interface_service_3.1.z.so -t $R/system/lib64
    install -D -m 755 out-sensors/ssc_probe $R/bin/ssc_probe
    install -D -m 644 $QCOM/sensors/asteroids-sensors.list $R/vendor/etc/asteroids/sensors.list
    { echo "bootevent.sheng_sensor_hdi.ready = sensor_host:sensor_host:0775:bool"
      echo "asteroids.sensors.declared = sensor_host:sensor_host:0775"; } > $R/vendor/etc/param/asteroids-sensor.para.dac
}
