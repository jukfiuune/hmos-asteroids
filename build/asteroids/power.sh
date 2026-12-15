# Power and battery: the battery HDI (sheng's compat/battery, battery/build-battery.sh: hosts the donor's battery HDI
# implementation as battery_interface_service, so powermgr gets the real level and charging state) and the power HDI
# (power/build-power.sh: the donor's power HDI as power_interface_service, which powermgr suspends the device
# through; the donor's power_host isn't started); SocPerf's interaction boosts (power/patch-socperf.py: the donor's
# resource and boost files moved from its Kirin to these clusters and the GPU, prep.sh binds them over sys_prod's,
# without the vendor's perfgenius report, no backend here) with its executor half switched on, which does the writes
# as root.
DEPS="tools-hdi"
SRC="common/battery common/power common/include device/asteroids/power"
build() {
    bash $COMMON/battery/build-battery.sh >/dev/null
    bash $COMMON/power/build-power.sh >/dev/null
    mkdir -p $R/system/bin $R/etc $R/vendor/etc/soc_perf $R/vendor/etc/ressched out-services
    install -m 755 out-battery/native_battery_hdi_publisher $R/system/bin/native_battery_hdi_publisher
    install -m 755 out-power/native_power_hdi_publisher $R/system/bin/native_power_hdi_publisher
    for f in resource boost; do
        cat $DONOR/../../sys_prod/etc/soc_perf/socperf_${f}_config.xml > out-services/socperf_${f}_config.xml.donor
    done
    python3 $DEVICE/power/patch-socperf.py out-services/socperf_resource_config.xml.donor out-services/socperf_boost_config.xml.donor \
        out-services/socperf_resource_config.xml out-services/socperf_boost_config.xml >/dev/null
    install -m 644 out-services/socperf_resource_config.xml out-services/socperf_boost_config.xml -t $R/etc
    printf '<?xml version="1.0" encoding="utf-8"?>\n<Configs>\n</Configs>\n' > $R/vendor/etc/soc_perf/socperf_resource_config.xml
    printf '%s\n' '<?xml version="1.0" encoding="utf-8"?>' '<pluginlist>' \
        '  <plugin libpath="libsocperf_plugin.z.so" libpathexe="libsocperf_executor_plugin.z.so" switch="1"/>' \
        '</pluginlist>' > $R/vendor/etc/ressched/res_sched_plugin_switch.xml
}
