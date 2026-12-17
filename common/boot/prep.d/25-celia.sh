# Celia Keyboard with Bulgarian (common/apps/celia, docs/apps.md "Celia Keyboard languages"): the patched and
# re-signed copy staged on /data by stage-celia.sh is bound over the donor's /system/app/CeliaKeyboard before
# HarmonyOS starts, so BMS and every app sandbox see it. BMS keeps Celia's install record (same version; the bound
# HAP's signature isn't checked again on a normal boot), so Celia's data and privileges stay. A workaround on a closed
# app (gaps.md J10): the staged copy is only bound over the donor HAP it was made from (celia/donor.sha256, written by
# stage-celia.sh); any other donor HAP, a missing stage or /data/asteroids/no-celia leaves the donor's in place.
C=/data/asteroids/celia
H=$R/system/app/CeliaKeyboard/CeliaKeyboard.hap
if [ -f /data/asteroids/no-celia ]; then
    log "celia: /data/asteroids/no-celia, donor HAP left in place"
elif [ ! -f $C/CeliaKeyboard/CeliaKeyboard.hap ] || [ ! -f $C/donor.sha256 ]; then
    log "celia: nothing staged, donor HAP left in place"
else
    t0=$(cut -d' ' -f1 /proc/uptime)
    have=$(sha256sum $H | cut -d' ' -f1)
    want=$(cut -d' ' -f1 $C/donor.sha256)
    if [ "$have" != "$want" ]; then
        log "celia: donor HAP is $have, the staged patch was made from $want: not bound (restage with stage-celia.sh)"
    elif mount --bind $C/CeliaKeyboard $R/system/app/CeliaKeyboard; then
        log "celia: patched HAP bound over /system/app/CeliaKeyboard (donor hash checked from $t0 s to $(cut -d' ' -f1 /proc/uptime) s)"
    else
        log "celia: bind failed, donor HAP left in place"
    fi
fi
