#!/bin/bash
# Makes the configuration files the asteroids partition binds over the donor's, from the donor's own (extracted by
# build/extract-donor.sh) and device.conf: what prep.sh used to rewrite on every boot. Output: <out>/etc/...
#   build-etc.sh <out>
set -e
. "$(dirname "$0")/env.sh"
HB=${HARMONY_BUILD:-$HOME/harmony-build}
O=${1:?usage: build-etc.sh <out>}/etc
H=$(cd "$(dirname "$0")" && pwd)
X=$HB/donor/pura70proplus-7.0.0.107/x
. $DEVICE/device.conf
rm -rf $O && mkdir -p $O/oobe

# Storage without hmdfs, the fallback only (prep.d/42-hmdfs.sh binds it when hmdfs.ko is off or doesn't load; sheng's
# apply-storage-local-v1.sh): with distributed files off, storage_daemon mounts each user's storage locally. With
# hmdfs.ko loaded the donor's own file (true) stays, and storage_daemon mounts hmdfs (docs/hmdfs-plan.md, stage 3).
sed 's/^const.distributed_file_property.enabled=true$/const.distributed_file_property.enabled=false/' \
    $X/system/system/etc/param/distributed_file.para > $O/distributed_file-off.para
# The setup wizard offline (sheng's oobe_page_offline.json): no Wi-Fi, activation-lock or account pages.
cp $X/sys_prod/etc/oobe/hwupgrade_extend_pages.json $O/oobe/
cp $COMMON/init/oobe_page.json $O/oobe/
# The phone's name and model per variant; NearLink off (no such radio); the refresh-rate choice in Settings; no HDR
# photos (Gallery decodes them into 10-bit buffers our allocator and Turnip don't have). Brand and manufacturer stay
# HUAWEI, which Huawei's services check. prep.sh binds the one for the running variant. The volume bar next to this
# phone's volume keys (left edge, lower than the donor's: device.conf VOLUME_KEY_*).
grep -q '^const.systemui.volume_key_top_padding=' $X/sys_prod/etc/param/hw_defaults.para ||
    { echo "build-etc: the donor's hw_defaults.para has no volume_key_top_padding" >&2; exit 1; }
for v in BASE PRO; do
    eval "name=\$NAME_$v model=\$MODEL_$v"
    { sed -e 's/^const.nearlink.enable=true$/const.nearlink.enable=false/; /^const.settings.refresh_rate_seenable=/d' \
          -e 's/^const.display.hdr_picture_support=true$/const.display.hdr_picture_support=false/' \
          -e 's/^const.display.support_aihdr_picture=true$/const.display.support_aihdr_picture=false/' \
          -e 's/^const.display.aihdr_picture_default_enable=true$/const.display.aihdr_picture_default_enable=false/' \
          -e "s/^const.product.name=.*/const.product.name=$name/; /^const.product.model=/d" \
          -e "s/^const.systemui.volume_key_top_padding=.*/const.systemui.volume_key_top_padding=$VOLUME_KEY_TOP_PADDING/" \
          -e '/^const.systemui.volume_key_direction=/d' \
          $X/sys_prod/etc/param/hw_defaults.para
      echo const.systemui.volume_key_direction=$VOLUME_KEY_DIRECTION
      echo const.settings.refresh_rate_seenable=true
      echo const.product.model=$model; } > $O/hw_defaults-$model.para
done
# Bluetooth's SA created when its process starts (asteroids-desktop.cfg starts it once the HCI service is up), as
# sheng's bluetooth_service_v136.json.
sed 's/"run-on-create" *: *false/"run-on-create": true/; s/"auto-restart" *: *true/"auto-restart": false/' \
    $X/system/system/profile/bluetooth_service.json > $O/bluetooth_service.json
# USB sticks and card readers: storage_daemon and disk_manager take a disk only below the paths their disk_config names,
# Kirin's USB controllers; this phone's (device.conf USB_CONTROLLER) added, with the donor's own flags.
for s in storage_daemon disk_manager; do
    { cat $X/system/system/etc/$s/disk_config; echo; echo "sysPattern $USB_CONTROLLER/* label disk flag 0"; } |
        sed '/^$/d' > $O/$s-disk_config
done
# Audio policy: the speaker on the normal pipe only (sheng's VDI implements the plain render; the donor also offers
# offload, which audio_server picks for music and the VDI refuses, fast and VoIP-direct).
sed -e '/<pipe name="offload_output"/,/<\/pipe>/d' -e 's/,offload_output//g' \
    -e '/name="Speaker_Out"/s/supportPipes="[^"]*"/supportPipes="primary_output"/' \
    $X/vendor/etc/audio/audio_policy_config.xml > $O/audio_policy_config.xml
# The customisation layers' parameters (gaps.md A9). With devmodel/vendorcountry in the command line (device.conf
# CUST_*), cust init adds sys_prod/variant/hw_oem/$CUST_DEVMODEL and its region layer region_comm/china, above
# /sys_prod: their hw_defaults.para would set the donor's model and name (and the region's corner radius) over ours.
# Ours: the hw_oem file with our name and model per variant (the donor's software.model left out, as before:
# "default"), without its satellite parameters (const.telephony.satellite.*: supported=1 adds a "Satellite network"
# page to Settings; this phone has no satellite radio, telephony.para's 0 stays), and the region file without
# const.product.device_radius (48, the Pura's; ours stays real_device_radius 44.4).
HO=$X/sys_prod/variant/hw_oem/$CUST_DEVMODEL/etc/param/hw_defaults.para
RC=$X/sys_prod/variant/region_comm/china/etc/param/hw_defaults.para
for f in $HO $RC; do [ -f $f ] || { echo "build-etc: no $f" >&2; exit 1; }; done
for v in BASE PRO; do
    eval "name=\$NAME_$v model=\$MODEL_$v"
    sed -e "s/^const.product.name=.*/const.product.name=$name/; s/^const.product.model=.*/const.product.model=$model/" \
        -e '/^const.software.model=/d; /^const.telephony.satellite\./d' $HO > $O/hw_oem_defaults-$model.para
    grep -q "^const.product.model=$model$" $O/hw_oem_defaults-$model.para || { echo "build-etc: model not set in $HO" >&2; exit 1; }
done
sed '/^const.product.device_radius=/d' $RC > $O/region_defaults.para
# The region layer's preinstalled apps kept out (gaps.md A11, the user's choice): empty copies of its install list and
# of the privilege lists that exist for those apps, bound over the region's own (prep.d/30-configs.sh); the donor's
# files and the system's own install lists are not touched. The build stops if the region's list names other apps.
RA=$X/sys_prod/variant/region_comm/china/etc/app
mkdir -p $O/region-app-off
n=$(grep -c '"app_dir"' $RA/install_list.json)
[ "$n" = 9 ] || { echo "build-etc: the region's install list has $n apps, not the 9 gaps.md A11 names" >&2; exit 1; }
echo '{"install_list": []}' > $O/region-app-off/install_list.json
echo '{"install_list": []}' > $O/region-app-off/install_list_capability.json
echo '[]' > $O/region-app-off/install_list_permissions.json
# The RIL host: the donor's AT vendor library (OpenHarmony's reference one) through asteroids_atd's pty, instead of
# Huawei's Balong transport.
{ sed -e 's|^const.sys.radio.vendorlib.path=.*|const.sys.radio.vendorlib.path=libril_vendor.z.so|' \
      $X/chip_prod/etc/ril_param/common.para
  echo const.telephony.ril.attty.path=/dev/asteroids-at; } > $O/ril-common.para
# The boot animation plays the picture frames (bootpic.zip, made from the donor's boot video) instead of the video,
# which needs the media service.
cat > $O/bootanimation_custom_config.json <<'JSON'
{
	"cust.bootanimation.pics": "/data/local/bootpic.zip",
	"cust.bootanimation.sounds": "",
	"cust.bootanimation.video": ""
}
JSON
# Huawei's Camera app takes its sizes, modes and zoom steps from CameraProfiles.json: ours for these cameras.
python3 $DEVICE/camera/make-camera-profiles.py $X/sys_prod/etc/camera/CameraProfiles.json $O/CameraProfiles.json
ls $O
