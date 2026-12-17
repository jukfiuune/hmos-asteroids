# The host end of the Android container's virtual RIL (common/anco/vril): Huawei's libril_msgtransfer on the guest's
# socket, with our RIL behind it answering from asteroids_atd's slot 1 state. Uses modem's telephony_ril_adapter.
# Also anco_lxc (/asteroids/bin): lxc's state of the container and an unfreeze through lxc, for 65-anco.sh's guard.
DEPS="modem"
SRC="common/anco/vril"
build() {
    bash $COMMON/anco/vril/build-anco-vril.sh $WORK/out-anco-vril >/dev/null
    mkdir -p $R/system/bin $R/system/lib64
    install -m 755 out-anco-vril/anco_vrild -t $R/system/bin
    install -D -m 755 out-anco-vril/anco_lxc $R/bin/anco_lxc
    install -m 644 out-anco-vril/libanco_vril.z.so -t $R/system/lib64
}
