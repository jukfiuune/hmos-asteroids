# Boot completed, as HarmonyOS init decides it (HarmonyOS init service asteroids_bootevents, once, started by
# asteroids-desktop.cfg on init.sceneboard.finish=true). Init sets bootevent.boot.completed itself once every
# service's "bootevents" (etc/bootevents.txt, made at build from the installed configs) have reported; nothing of
# ours sets it. This waits for it and logs when it came; if it hasn't come 120 s after SceneBoard finished, it logs
# each event still missing with its service, and starts asteroids_booted (CPU tuning, Wi-Fi wake, user Docs, slot
# success) without it, so the phone isn't left half set up; the flag itself stays unset and the services keyed on it
# wait. scripts/health.sh names any event still missing.
TAG=bootevents
. /asteroids/boot/lib.sh
L=/asteroids/etc/bootevents.txt
t0=$(cut -d. -f1 /proc/uptime)
pget() { param get "$1" 2>/dev/null | tr -d " \n"; }
done_() { [ "$(pget bootevent.boot.completed)" = true ]; }
missing() {
    while read -r e s c; do
        [ "$(pget $e)" = true ] || echo "$e($s)"
    done < $L
}
[ -f $L ] || log "no $L: the list of boot events is missing from the image"
if until_ 1200 done_; then
    log "boot completed by init at $(cut -d' ' -f1 /proc/uptime) s, $(($(cut -d. -f1 /proc/uptime) - t0)) s after SceneBoard finished;" \
        "$(grep -c . $L 2>/dev/null) boot events, all reported"
else
    m=$(missing | tr '\n' ' ')
    log "boot completed NOT set by init 120 s after SceneBoard finished; missing: ${m:-none listed (an event outside $L?)}"
    log "starting asteroids_booted without boot completed (the flag stays unset)"
    begetctl start_service asteroids_booted >/dev/null 2>&1 || log "start of asteroids_booted failed"
fi
