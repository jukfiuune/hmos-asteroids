# usbguard (common/usb/usbguard.c, docs/usb.md): the only one to change the USB gadget M1 bound. It adds HarmonyOS's
# file transfer beside the debug shells while the USB HDI asks for it, and goes back to M1's gadget when the PC
# doesn't take it, the network shell doesn't return or the HDI dies. It runs in M1's world, outside HarmonyOS's init,
# so nothing HarmonyOS does takes it away. At its start it leaves a healthy gadget alone.
# /data/asteroids/no-usbguard keeps it out: the gadget stays as M1 made it, and HarmonyOS offers charging only.
if [ -e /data/asteroids/no-usbguard ]; then
    log "usb: usbguard OFF (/data/asteroids/no-usbguard): debug gadget only, no file transfer"
elif mkdir -p /run/usbguard && cp $A/bin/usbguard /run/usbguard/usbguard; then
    # The name the PC shows while file transfer is on (30-configs.sh chose the variant).
    [ "$MODEL" = "$MODEL_PRO" ] && echo "$NAME_PRO" > /run/usbguard/model || echo "$NAME_BASE" > /run/usbguard/model
    setsid sh -c 'while true; do /run/usbguard/usbguard run; sleep 2; done' </dev/null >/dev/null 2>&1 &
    log "usb: usbguard started"
else
    log "usb: usbguard NOT started: no copy in /run (debug gadget only)"
fi
