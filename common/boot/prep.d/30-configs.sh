# Configuration bound over the donor's: the files the build made (build-etc.sh, from the donor's own) and ours.
b() { mount --bind $A/etc/$1 $R/$2 || log "$1 not bound over $2"; }
b bootanimation_custom_config.json sys_prod/etc/bootanimation/bootanimation_custom_config.json
b oobe sys_prod/etc/oobe
b display_manager_config.xml sys_prod/etc/window/resources/display_manager_config.xml
b hgm_policy_config.xml sys_prod/etc/graphic/hgm_policy_config.xml
b socperf_resource_config.xml sys_prod/etc/soc_perf/socperf_resource_config.xml
b socperf_boost_config.xml sys_prod/etc/soc_perf/socperf_boost_config.xml
b socperf_boost_config_ext.xml sys_prod/etc/soc_perf/socperf_boost_config_ext.xml
b socperf_power_config.xml sys_prod/etc/efficiency_manager/socperf_power_config.xml
b bluetooth_service.json system/profile/bluetooth_service.json
b audio_policy_config.xml vendor/etc/audio/audio_policy_config.xml
b CameraProfiles.json sys_prod/etc/camera/CameraProfiles.json
b ril-common.para chip_prod/etc/ril_param/common.para
# USB sticks: this phone's USB controller added to the disks storage_daemon and disk_manager take (build-etc.sh).
b storage_daemon-disk_config system/etc/storage_daemon/disk_config
b disk_manager-disk_config system/etc/disk_manager/disk_config
# The donor's driver configuration with our VP9 decoder in its codec list (gaps.md O9). hdf_devmgr reads the same file for
# every driver host, so there is a way back without a partition write: /data/asteroids/no-hcodec-vp9 keeps the donor's.
if [ -e /data/asteroids/no-hcodec-vp9 ]; then
    log "configs: hardware VP9 OFF (/data/asteroids/no-hcodec-vp9): the donor's hdf_default.hcb"
elif [ -f $A/etc/hdf_default.hcb ]; then
    b hdf_default.hcb chip_prod/etc/hdfconfig/hdf_default.hcb
fi
b security/trusted_root_ca.json system/etc/security/trusted_root_ca.json
b security/trusted_apps_sources.json system/etc/security/trusted_apps_sources.json
# Thermal (active, device/asteroids/thermal): ours over every path the thermal service and HDI may read (the
# vendor overlay has them too), so neither the donor's encrypted product policy nor OpenHarmony's sample in /system,
# which shuts down at 34 C on simulated sensors, is ever the file read.
for f in thermal_service_config.xml thermal_hdi_config.xml; do
    for d in sys_prod system; do [ -f $R/$d/etc/thermal_config/$f ] && b thermal/$f $d/etc/thermal_config/$f; done
done
# Bluetooth: sheng's vendor library in place of the donor's, loaded by the donor's HCI service; it reaches Qualcomm's
# HAL through svc/bt-bridge.sh.
mount --bind $A/android/bluetooth/libbt_vendor_sheng.so $R/vendor/lib64/libbt_vendor.z.so || log "libbt_vendor not bound"
# The AI picture-quality scaler kept from loading (gaps.md A12): it needs OpenCL, which this phone lacks, and the
# donor's OpenCL loader aborts video_processing_service on wallpaper sets. An empty file over the library makes the
# service's dlopen fail; it logs that and goes on without the scaler. /data/asteroids/vpe-scale lets it load again.
if [ -e /data/asteroids/vpe-scale ]; then
    log "vpe: AI PQ scaler ALLOWED (/data/asteroids/vpe-scale): no OpenCL, video_processing_service will abort on wallpaper sets (gaps.md A12)"
elif : > /hmos-ram/vpe-scale-off.so && mount --bind /hmos-ram/vpe-scale-off.so $R/system/lib64/libdisplay_aipq_advanced_scale.so; then
    log "vpe: AI PQ scaler OFF (empty file over libdisplay_aipq_advanced_scale.so; no OpenCL; gaps.md A12)"
else
    log "vpe: AI PQ scaler NOT kept out: bind failed (gaps.md A12)"
fi
# The phone's name and model: the bootloader's variant (androidboot.pbid, Base or Pro, what LineageOS keys on), else
# the device tree's model (the base or Pro overlay, chosen by OEM ID).
PBID=$(sed -n 's/^androidboot.pbid = "\(.*\)"$/\1/p' /proc/bootconfig)
if [ "$PBID" = Pro ] || { [ -z "$PBID" ] && grep -q Pro /proc/device-tree/model 2>/dev/null; }; then
    MODEL=$MODEL_PRO
else
    MODEL=$MODEL_BASE
fi
b hw_defaults-$MODEL.para sys_prod/etc/param/hw_defaults.para
# Huawei customisation (gaps.md A9): devmodel= and vendorcountry= in HarmonyOS's command line, as a stock phone's
# bootloader passes them from OEMINFO; libhmos_cust_init sets const.cust.devmodel/vendor/region from them and builds
# the layer list (hw_oem/$CUST_DEVMODEL, its region layer region_comm/china with the default theme, cust/hw/cn, the
# preload layer). Their parameter files sit above /sys_prod: ours over them keep this phone's name and model and
# its corner radius (build-etc.sh).
if [ -f /hmos-ram/cmdline ] && [ -n "$CUST_DEVMODEL" ] && [ -n "$CUST_VENDORCOUNTRY" ]; then
    c=$(sed -e 's/ devmodel=[^ ]*//g; s/ vendorcountry=[^ ]*//g' /hmos-ram/cmdline)
    echo "$c devmodel=$CUST_DEVMODEL vendorcountry=$CUST_VENDORCOUNTRY" > /hmos-ram/cmdline
    log "cust: devmodel=$CUST_DEVMODEL vendorcountry=$CUST_VENDORCOUNTRY"
    b hw_oem_defaults-$MODEL.para sys_prod/variant/hw_oem/$CUST_DEVMODEL/etc/param/hw_defaults.para
    b region_defaults.para sys_prod/variant/region_comm/china/etc/param/hw_defaults.para
    # The region's nine preinstalled apps kept out (gaps.md A11): empty install and privilege lists over its own,
    # unless /data/asteroids/region-apps exists (then the stock lists stay and the installer adds the apps).
    if [ -e /data/asteroids/region-apps ]; then
        log "cust: region apps ALLOWED (/data/asteroids/region-apps): the region's install lists stay (gaps.md A11)"
    else
        k=0
        for f in install_list.json install_list_capability.json install_list_permissions.json; do
            mount --bind $A/etc/region-app-off/$f $R/sys_prod/variant/region_comm/china/etc/app/$f && k=$((k+1))
        done
        [ $k = 3 ] && log "cust: region apps kept out (empty install lists over region_comm/china/etc/app; gaps.md A11)" ||
            log "cust: region apps NOT kept out: $k of 3 empty lists bound (gaps.md A11)"
    fi
else
    log "cust: NOT set (no /hmos-ram/cmdline or device.conf CUST_*): no region layer, no default theme (gaps.md A9)"
fi
# The chip for apps: ohos.boot.hardware (deviceInfo.chipType), which M1 passes as "asteroids" in the command line and
# bootconfig it binds over /proc, is device.conf BOOT_HARDWARE: a machine token in plain ASCII, as on Huawei's phones
# (Kirin9010, matched by the donor's graphics service). The Android container takes it as androidboot.hardware, so
# Build.HARDWARE: a non-ASCII value there (the chip name with no-break spaces, until 2026-12-21) went into apps' HTTP
# headers and Meta refused every Instagram request (gaps.md Q13). Anything but [A-Za-z0-9._-] is refused here.
C=$BOOT_HARDWARE
case "$C" in ""|*[!A-Za-z0-9._-]*) log "configs: BOOT_HARDWARE \"$C\" empty or not plain ASCII: ohos.boot.hardware stays asteroids (gaps.md Q13)"; C=asteroids ;; esac
if [ -f /hmos-ram/cmdline ]; then
    c=$(sed "s/ohos.boot.hardware=asteroids/ohos.boot.hardware=$C/" /hmos-ram/cmdline)
    echo "$c" > /hmos-ram/cmdline
    c=$(sed "s/^ohos.boot.hardware = \"asteroids\"$/ohos.boot.hardware = \"$C\"/" /hmos-ram/bootconfig)
    echo "$c" > /hmos-ram/bootconfig
fi
log "configs: ohos.boot.hardware $C (HarmonyOS chipType, Android Build.HARDWARE)"
