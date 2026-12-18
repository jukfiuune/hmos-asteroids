# Power and battery: the battery HDI (sheng's compat/battery, battery/build-battery.sh: hosts the donor's battery HDI
# implementation as battery_interface_service, so powermgr gets the real level and charging state) and the power HDI
# (power/build-power.sh: the donor's power HDI as power_interface_service, which powermgr suspends the device
# through; the donor's power_host isn't started); SocPerf's interaction boosts (power/patch-socperf.py: the donor's
# resource and boost files moved from its Kirin to these clusters and the GPU, prep.sh binds them over sys_prod's,
# without the vendor's perfgenius report, no backend here) with its executor half switched on, which does the writes
# as root. Thermal (thermal/make-thermal-config.py, active): the HDI's and the service's configuration from this
# phone's zone, policy and actuator tables, in the vendor overlay and in etc/thermal (prep.d/30-configs.sh binds them
# over sys_prod's encrypted product policy and /system's OpenHarmony sample), and the thermal HDI publisher.
DEPS="tools-hdi"
SRC="common/battery common/power common/include device/asteroids/power device/asteroids/thermal"
build() {
    bash $COMMON/battery/build-battery.sh >/dev/null
    bash $COMMON/power/build-power.sh >/dev/null
    mkdir -p $R/system/bin $R/etc $R/vendor/etc/soc_perf $R/vendor/etc/ressched out-services
    install -m 755 out-battery/native_battery_hdi_publisher $R/system/bin/native_battery_hdi_publisher
    install -m 755 out-power/native_power_hdi_publisher $R/system/bin/native_power_hdi_publisher
    install -m 755 out-power/native_thermal_hdi_publisher $R/system/bin/native_thermal_hdi_publisher
    mkdir -p $R/vendor/etc/thermal_config $R/etc/thermal
    python3 -I $DEVICE/thermal/make-thermal-config.py $DEVICE/thermal/sensors.tsv $DEVICE/thermal/policy.tsv \
        $DEVICE/thermal/actuators.tsv $R/etc/thermal
    install -m 644 $R/etc/thermal/thermal_hdi_config.xml $R/etc/thermal/thermal_service_config.xml -t $R/vendor/etc/thermal_config
    install -m 644 $DEVICE/thermal/sensors.tsv $DEVICE/thermal/policy.tsv $DEVICE/thermal/actuators.tsv -t $R/etc/thermal
    # The thermal HDI's trace log off: the donor turns it on (persist.thermal.log.enable=true, every 5 s), and its
    # writer fails here ("create output dir failed" twice per poll in hilog).
    mkdir -p $R/vendor/etc/param
    sed 's/^persist\.thermal\.log\.enable=true$/persist.thermal.log.enable=false/' $DONOR/../../vendor/etc/param/thermal.para \
        > $R/vendor/etc/param/thermal.para
    grep -qx 'persist.thermal.log.enable=false' $R/vendor/etc/param/thermal.para ||
        { echo "power: persist.thermal.log.enable not found in the donor's thermal.para" >&2; exit 1; }
    SP=$DONOR/../../sys_prod/etc
    cat $SP/soc_perf/socperf_resource_config.xml > out-services/socperf_resource_config.xml.donor
    cat $SP/soc_perf/socperf_boost_config.xml > out-services/socperf_boost.donor
    cat $SP/soc_perf/socperf_boost_config_ext.xml > out-services/socperf_boost_config_ext.donor
    cat $SP/efficiency_manager/socperf_power_config.xml > out-services/socperf_power_config.xml.donor
    # The ext boosts and component scheduling's power modes drive the same resources: moved too (the power mode's
    # "normal" limit would otherwise cap gold and prime below their tops on every screen-on).
    python3 $DEVICE/power/patch-socperf.py out-services/socperf_resource_config.xml.donor out-services/socperf_boost.donor \
        out-services/socperf_resource_config.xml out-services/socperf_boost_config.xml \
        out-services/socperf_boost_config_ext.donor out-services/socperf_boost_config_ext.xml \
        out-services/socperf_power_config.xml.donor out-services/socperf_power_config.xml >/dev/null
    install -m 644 out-services/socperf_resource_config.xml out-services/socperf_boost_config.xml \
        out-services/socperf_boost_config_ext.xml out-services/socperf_power_config.xml -t $R/etc
    printf '<?xml version="1.0" encoding="utf-8"?>\n<Configs>\n</Configs>\n' > $R/vendor/etc/soc_perf/socperf_resource_config.xml
    printf '%s\n' '<?xml version="1.0" encoding="utf-8"?>' '<pluginlist>' \
        '  <plugin libpath="libsocperf_plugin.z.so" libpathexe="libsocperf_executor_plugin.z.so" switch="1"/>' \
        '</pluginlist>' > $R/vendor/etc/ressched/res_sched_plugin_switch.xml
}
