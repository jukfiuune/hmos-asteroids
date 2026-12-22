#!/bin/bash
# Builds asteroids.img on the build PC: the asteroids partition in super (EROFS, lz4hc), which M1 init mounts
# read-only at /asteroids, with everything of ours that runs on the phone. It is made of components
# (build/asteroids/<name>.sh), each built into its own directory with a manifest of what it puts where:
#   $WORK/comp/<name>/root/       its files, laid out as in the partition
#   $WORK/comp/<name>/manifest    "d|f|l <mode> <path> [sha256|target] [label=<SELinux label>]", one line per path
#   $WORK/comp/<name>/stamp       the fingerprint of its inputs (build/asteroids/lib.sh): unchanged inputs, no rebuild
# The partition is laid out from the manifests alone (two components may share a directory, not a file), packed as
# a sorted tar (build/tree-tar.py) and made into asteroids.img by mkfs.erofs.
#
#   build-asteroids.sh                  every component that changed, then asteroids.img
#   build-asteroids.sh <component>...   only those (and what they depend on), no image
#   FORCE=1 build-asteroids.sh ...      rebuild even if the inputs are unchanged
#   ASTEROIDS_FLAVOR=user ...           the user flavor (build/flavor.py): m2/asteroids-user.img, the dev image kept
#
# The partition's top level (the components that put files there):
#   bin/       busybox and its applet links (busybox); our static tools: pd-mapper (audio), rmtfs, tqftpserv,
#              asteroids_uim (modem), asteroids_gnss (gnss), wowlan (wifi), slot_success, tap (tools), ssc_probe
#              (sensors), asteroids_vibrate (vibrator), camtool (camera), usbguard (usb)
#   boot/      boot/ from the repo's layers: lib.sh, device.conf, prep.sh and prep.d/ (M1 runs it before the handoff),
#              svc/, wake.sh, blackbox.sh, shell.sh (boot)
#   init/      the HarmonyOS service set from the donor's configs (services) and the layers' init/*.cfg (boot)
#   vendor/    overlaid on the donor's vendor: the display VDIs, Turnip and Zink, the firmware, ueventd rules and
#              vendor parameters, the HDI and VDI libraries
#   system/    copied over the root's system: launchers, publishers, checks, sheng's key stores and fallbacks, the
#              patched donor libraries
#   etc/       configs prep.d/30-configs.sh binds over the donor's (etc, display, bootanim, power, framework)
#   android/   what the Android helpers preload: audio/, bluetooth/, vibrator/, camera/
#   anco/      the Android container's guest GPU vendor tree and patched libgui, labelled (anco)
#   dhcp/      Alpine's busybox-extras and musl for M1's DHCP server on the USB network (dhcp)
#   stress/    the UI stress test (tools)
# kmod builds kstate.ko and hwlog.ko for vendor_boot (build/assemble-boot.sh), and sharefs.ko into the partition.
set -e
. "$(dirname "$0")/env.sh"
# The components, in build order (dependencies are also built first when one is asked for alone).
ALL="tools-hdi busybox boot services etc device gpu display bootanim power kmod wifi tools audio modem anco-vril gnss bluetooth
     usb sensors motion vibrator camera media framework useriam pinauth anco dhcp"
CD=$WORK/comp
mkdir -p $CD
export FLAVOR=${ASTEROIDS_FLAVOR:-dev}
case $FLAVOR in dev) SFX= ;; user) SFX=-user ;; *) echo "ASTEROIDS_FLAVOR is dev or user, not $FLAVOR" >&2; exit 1 ;; esac
cd $WORK
declare -A DONE

component() {
    local c=$1 d
    [ -n "${DONE[$c]}" ] && return
    DONE[$c]=1
    [ -f $REPO/build/asteroids/$c.sh ] || { echo "no component $c (build/asteroids/)" >&2; exit 1; }
    for d in $(. $REPO/build/asteroids/$c.sh; echo $DEPS); do component $d; done
    (
        set -e
        . $REPO/build/asteroids/lib.sh
        . $REPO/build/asteroids/$c.sh
        fp=$(fingerprint $c)
        C=$CD/$c; R=$C/root
        if [ -z "$FORCE" ] && [ -f $C/manifest ] && [ "$(cat $C/stamp 2>/dev/null)" = "$fp" ]; then
            echo "  $c: unchanged"
            exit 0
        fi
        t0=$(date +%s%N)
        rm -rf $C && mkdir -p $R
        cd $WORK
        build
        manifest $R $C/labels > $C/manifest.new
        mv $C/manifest.new $C/manifest
        echo $fp > $C/stamp
        echo "  $c: built in $(( ($(date +%s%N) - t0) / 1000000 )) ms ($(grep -c '^f' $C/manifest) files)"
    )
}

if [ $# -gt 0 ]; then
    for c in "$@"; do component $c; done
    exit 0
fi
for c in $ALL; do component $c; done

# The partition's tree from the manifests, then the image: a sorted tar of the tree (tree-tar.py, with the labels as
# xattrs) with a fixed UUID and timestamps (-T0, all files) and root owners: the same tree gives the same image.
# Skipped when no manifest, label or assembly script changed since the last image (and the image is there).
IFP=$( { for c in $ALL; do echo "== $c"; cat $CD/$c/manifest; done
        (cd $REPO && sha256sum build/build-asteroids.sh build/asteroids/assemble.py build/tree-tar.py build/fetch-sources.sh)
        [ $FLAVOR = dev ] || (cd $REPO && echo $FLAVOR && sha256sum build/flavor.py)
      } | sha256sum | cut -d' ' -f1 )
if [ -z "$FORCE" ] && [ -f asteroids$SFX.img ] && [ "$(cat $CD/image$SFX.stamp 2>/dev/null)" = "$IFP" ]; then
    echo "asteroids$SFX.img: unchanged"
    exit 0
fi
rm -f $CD/image$SFX.stamp
A=$WORK/asteroids-root$SFX
python3 -I $REPO/build/asteroids/assemble.py $CD $A $WORK/asteroids-labels$SFX.txt $ALL
[ $FLAVOR = dev ] || python3 -I $REPO/build/flavor.py asteroids $A $WORK/asteroids-labels$SFX.txt
python3 $REPO/build/tree-tar.py $A asteroids-root$SFX.tar $WORK/asteroids-labels$SFX.txt . >/dev/null
$HB/tools/erofs-utils/bin/mkfs.erofs -zlz4hc --all-root -T0 -Ua5e70d10-0000-4000-8000-000000000001 --quiet \
    --tar=f asteroids$SFX.img.new asteroids-root$SFX.tar
rm asteroids-root$SFX.tar
mv asteroids$SFX.img.new asteroids$SFX.img
echo $IFP > $CD/image$SFX.stamp
ls -l asteroids$SFX.img
echo BUNDLE-OK
