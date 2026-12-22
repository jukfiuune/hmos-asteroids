# anco/: the Android container's GPU and video decoder vendor tree and patched libgui (common/apps/build-anco-adreno.sh, rebuilt with
# the component; it reads the BRE-AL80 OTA: README.md), with the guest's SELinux labels (the guest's init won't start a
# service whose binary has no exec type). Left out with ASTEROIDS_ANCO=0.
SRC="common/apps/build-anco-adreno.sh common/apps/extract-bre-al80.sh platform/qcom/media/anco-codec2"
build() {
    [ "${ASTEROIDS_ANCO:-1}" = 1 ] || return 0
    local AN=$HB/fw/anco-adreno
    bash $COMMON/apps/build-anco-adreno.sh >/dev/null
    mkdir -p $R/anco
    cp -a $AN/vendor $AN/hwcodec-off $AN/system $R/anco/
    while read l p; do echo "$l anco/$p"; done < $AN/labels.txt > $C/labels
}
