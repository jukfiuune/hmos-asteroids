# Every unexpected exit of a HarmonyOS service, logged (HarmonyOS init service asteroids_service_watch, on
# bootevent.samgr.ready=true). init keeps each running service's pid in startup.service.ctl.<name>.pid; every 15 s
# this compares them with the last round and logs a service whose pid changed or vanished while init still lists it
# as running, and every new native crash file faultloggerd writes (process, signal). With "critical" removed from
# most services (build/asteroids/services.sh, etc/critical-stripped.txt) nothing else reports a crash loop; with it
# kept, this still shows each crash before init acts. scripts/health.sh counts the lines.
TAG=service-watch
. /asteroids/boot/lib.sh
S=/tmp/asteroids-service-watch; mkdir -p $S
F=/data/log/faultlog/temp
pids() { param get 2>/dev/null | sed -n 's/^ *startup\.service\.ctl\.\([^ ]*\)\.pid = \([0-9]*\).*/\1 \2/p' | sort; }
pids > $S/old
ls $F 2>/dev/null | grep '^cppcrash-' | sort > $S/crash.old
log "watching $(grep -c . $S/old) services; $(grep -c . $S/crash.old) crash files already there"
while sleep 15; do
    pids > $S/new
    # name old-pid new-pid, for services whose pid changed or went
    awk 'NR == FNR { n[$1] = $2; next } { print $1, $2, ($1 in n) ? n[$1] : "-" }' $S/new $S/old | while read -r name old new; do
        [ "$old" = "$new" ] && continue
        # A vanished pid is often an on-demand service unloading when idle, a pid from 0 a start; a pid that changed
        # is a restart, expected when one of our scripts asked for it (/dev/asteroids-expect-restart.<name>).
        if [ "$new" = - ] || [ "$new" = 0 ]; then log "service $name stopped (pid $old gone)"
        elif [ "$old" = 0 ]; then log "service $name started (pid $new)"
        elif [ -e /dev/asteroids-expect-restart.$name ]; then
            rm -f /dev/asteroids-expect-restart.$name; log "service $name restarted as asked (pid $old -> $new)"
        else log "service $name restarted (pid $old -> $new)"; fi
    done
    mv $S/new $S/old
    ls $F 2>/dev/null | grep '^cppcrash-' | sort > $S/crash.new
    comm -13 $S/crash.old $S/crash.new | while read -r c; do
        log "crash: $(tr ',' '\n' < $F/$c | sed -n 's/^"\(PNAME\|REASON\)":"\([^"\\]*\).*/\2/p' | tr '\n' ' ')($c)"
    done
    mv $S/crash.new $S/crash.old
done
