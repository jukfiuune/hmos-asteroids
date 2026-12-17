# The thermal policy's eyes and the end of its shutdown path (HarmonyOS init service asteroids_thermal, once, at
# post-fs-data, before powermgr: the actuator links exist before the service's first decision). The thermal HDI reads the zones of /asteroids/etc/thermal/sensors.tsv and the thermal
# service applies the levels of levels.tsv (generated from device/asteroids/thermal/policy.tsv). This:
#   - at start, one line per sensor: its zone, the zone number and the reading; a zone that doesn't exist, a reading
#     below 0 or above 120 C, or a shell_* (virtual) zone is REFUSED;
#   - finds the actuators of actuators.tsv (the backlight's cooling device by type, /proc/charger/scenario_fcc),
#     checks them against the table, hands them to powermgr (the thermal service's process) and links them as
#     /dev/asteroids-thermal/{brightness,charge}, the paths the service's node actions write; one that doesn't match
#     is REFUSED and left unlinked;
#   - every 10 s works out each cluster's level from the same table and logs every change; logs each actuator when it
#     engages, changes and releases (what it now limits, and the charger firmware's reported limit); logs a MISMATCH
#     when for 30 s an actuator doesn't hold what the policy asks for;
#   - confirms a shutdown: the service writes 1 to /dev/asteroids-thermal/shutdown at the shutdown level; this powers
#     off cleanly (/system/bin/reboot shutdown, begetctl: init stops services, syncs, unmounts) only once every battery zone has read at or
#     above that level's threshold for 60 s (6 samples). With /dev/asteroids-thermal-shutdown-test present (tmpfs,
#     gone at reboot; scripts/thermal-test.sh) it logs "would shut down now" instead;
#   - a summary line every hour.
TAG=thermal
. /asteroids/boot/lib.sh
E=/asteroids/etc/thermal
N=/dev/asteroids-thermal
TEST=/dev/asteroids-thermal-shutdown-test
for f in sensors.tsv levels.tsv actuators.tsv; do [ -f $E/$f ] || fail "REFUSED: no $E/$f in the image"; done
zone() { for z in /sys/class/thermal/thermal_zone*; do [ "$(cat $z/type 2>/dev/null)" = "$1" ] && { echo $z; return; }; done; }
cdev() { for c in /sys/class/thermal/cooling_device*; do [ "$(cat $c/type 2>/dev/null)" = "$1" ] && { echo $c; return; }; done; }
c1() { echo "$(($1 / 1000)).$(((${1#-} % 1000) / 100))"; }
# From post-fs-data the ADSP's zones (battery, charger) may still be coming: wait up to 60 s for every mapped one.
i=0; while [ $i -lt 60 ] && grep -v '^#' $E/sensors.tsv | cut -f2 | while read -r t; do [ -n "$(zone "$t")" ] || exit 1; done; [ $? != 0 ]; do
    sleep 1; i=$((i + 1)); done
[ $i -gt 0 ] && log "waited ${i} s for the thermal zones"
grep -v '^#' $E/sensors.tsv | while IFS='	' read -r name type why; do
    [ -n "$name" ] || continue
    z=$(zone "$type"); t=$(cat $z/temp 2>/dev/null)
    case $type in shell_*) log "REFUSED: $name maps to $type, a virtual NTC nobody writes"; continue;; esac
    if [ -z "$z" ]; then log "REFUSED: $name: no thermal zone of type $type"
    elif [ -z "$t" ] || [ "$t" -lt 0 ] || [ "$t" -gt 120000 ]; then log "REFUSED: $name: $type (${z##*/}) reads '${t}' (outside 0-120 C)"
    else log "map $name = $type (${z##*/}) $(c1 $t) C"
         d=$(grep -lx "$type" /sys/class/thermal/thermal_zone*/type | wc -l)
         [ "$d" -gt 1 ] && log "note: $d zones of type $type; levels here read the first, the shutdown check all"; fi
done

# Actuators.
mkdir -p $N; chmod 755 $N
pm=$(awk -F: '$1 == "powermgr" { print $3 }' /etc/passwd)
[ -n "$pm" ] || log "REFUSED: no powermgr user in /etc/passwd; the service can't write the actuators"
REL=$(awk -F'\t' '!/^#/ && $1 == "charge" { print $6 }' $E/actuators.tsv)
grep -v '^#' $E/actuators.tsv | while IFS='	' read -r a kind target maxs scale release floor unit; do
    [ -n "$a" ] || continue
    rm -f $N/$a
    case $kind in
    cdev)
        i=0; while c=$(cdev "$target"); [ -z "$c" ] && [ $i -lt 60 ]; do sleep 1; i=$((i + 1)); done
        m=$(cat $c/max_state 2>/dev/null); mb=$(cat /sys/class/backlight/panel0-backlight/max_brightness 2>/dev/null)
        if [ -z "$c" ]; then log "REFUSED: actuator $a: no cooling device of type $target"
        elif [ "$m" != "$maxs" ]; then log "REFUSED: actuator $a: ${c##*/} ($target) max_state $m, table says $maxs"
        elif [ "$((mb / m))" != "$scale" ]; then log "REFUSED: actuator $a: max_brightness $mb / $m is not the table's scale $scale"
        elif [ -n "$pm" ]; then
            # The backlight's device reads max_state (fully capped) until first written, though nothing is capped.
            echo 0 > $c/cur_state
            chown $pm $c/cur_state && chmod 644 $c/cur_state && ln -s $c/cur_state $N/$a &&
                log "actuator $a = ${c##*/} ($target, 0-$m, now $(cat $c/cur_state)), writable by powermgr" ||
                log "REFUSED: actuator $a: can't hand ${c##*/}/cur_state to powermgr"
        fi;;
    proc)
        i=0; while [ ! -e $target ] && [ $i -lt 60 ]; do sleep 1; i=$((i + 1)); done   # comes with the ADSP's charger
        v=$(cat $target 2>/dev/null)
        if [ ! -e $target ]; then log "REFUSED: actuator $a: no $target"
        elif ! [ "$v" -ge 0 ] 2>/dev/null; then log "REFUSED: actuator $a: $target reads '$v'"
        elif [ -n "$pm" ]; then
            chmod 666 $target 2>/dev/null; ln -s $target $N/$a &&
                log "actuator $a = $target (now $v, release $release; firmware limit $(($(cat /sys/class/power_supply/battery/charge_control_limit) / 1000)) mA), writable by powermgr" ||
                log "REFUSED: actuator $a: can't link $target"
        fi;;
    *) log "REFUSED: actuator $a: kind $kind";;
    esac
done
[ -e $N/shutdown ] || echo 0 > $N/shutdown
[ -n "$pm" ] && chown $pm $N/shutdown; chmod 644 $N/shutdown
[ -e $TEST ] && log "shutdown test switch on ($TEST): a confirmed shutdown is only logged"
SHUT=$(awk -F'\t' '!/^#/ && $10 == 1 { print $5 }' $E/levels.tsv)
log "policy active: $(grep -v '^#' $E/levels.tsv | cut -f1 | sort -u | wc -l) clusters, shutdown at $([ -n "$SHUT" ] && echo "$(c1 $SHUT) C for 60 s" || echo none)"

# What a value means, for the log; charge values at 0 (never written) or at the release value are "no limit".
nrm() { if [ $1 = charge ] && { [ "$2" = 0 ] || [ "$2" -ge "$REL" ]; }; then echo 0; else echo $2; fi; }
meaning() {
    case $1 in
        brightness) [ $2 = 0 ] && echo "no cap" || echo "panel capped at $((4095 - $2 * 16))/4095";;
        charge) fw="firmware reports $(($(cat /sys/class/power_supply/battery/charge_control_limit 2>/dev/null || echo 0) / 1000)) mA"
            [ $2 = 0 ] && echo "no thermal limit ($fw)" || echo "battery current at most $2 mA ($fw)";;
    esac
}
S=/tmp/asteroids-thermal; mkdir -p $S
n=0; sc=0; on=0
while :; do
    # Cluster levels (threshold to enter, clear to leave), as the service computes them.
    for c in $(grep -v '^#' $E/levels.tsv | cut -f1 | uniq); do
        set -- $(awk -F'\t' -v c="$c" '$1 == c { print $2, $3; exit }' $E/levels.tsv); s=$1; order=$2
        type=$(awk -F'\t' -v n="$s" '$1 == n { print $2 }' $E/sensors.tsv)
        t=$(cat $(zone "$type")/temp 2>/dev/null); [ -n "$t" ] || continue
        old=$(cat $S/$c 2>/dev/null || echo 0); new=$old
        lvl() { awk -F'\t' -v c="$c" -v l="$1" -v f="$2" '$1 == c && $4 == l { print $f }' $E/levels.tsv; }
        past() { if [ $order = asc ]; then [ "$t" -ge "$1" ]; else [ "$t" -le "$1" ]; fi; }
        back() { if [ $order = asc ]; then [ "$t" -lt "$1" ]; else [ "$t" -gt "$1" ]; fi; }
        while th=$(lvl $((new + 1)) 5) && [ -n "$th" ] && past "$th"; do new=$((new + 1)); done
        while [ $new -gt 0 ] && cl=$(lvl $new 6) && [ -n "$cl" ] && back "$cl"; do new=$((new - 1)); done
        if [ $new != $old ]; then
            echo $new > $S/$c
            log "$c level $old -> $new ($s $(c1 $t) C; thermal level $(lvl $new 7 | grep . || echo 0))"
        fi
    done
    # Each actuator: what the policy asks for now (the most limiting cluster) against what the device holds.
    for a in brightness charge; do
        # brightness: the highest state any cluster asks for; charge: the fewest mA (0 = not asked).
        f=$([ $a = brightness ] && echo 8 || echo 9); pick=$([ $a = brightness ] && echo "tail -1" || echo "head -1")
        want=$(for c in $(ls $S | grep -v '^_'); do awk -F'\t' -v c=$c -v l=$(cat $S/$c) -v f=$f '$1 == c && $4 == l && $f != 0 { print $f }' $E/levels.tsv; done | sort -n | $pick)
        want=${want:-0}
        [ -L $N/$a ] || { [ "$want" != 0 ] && [ ! -e $S/_nolink_$a ] && { log "MISMATCH: policy asks $a $want but the actuator is not linked (REFUSED at start)"; : > $S/_nolink_$a; }; continue; }
        have=$(nrm $a "$(cat $N/$a 2>/dev/null)"); was=$(cat $S/_have_$a 2>/dev/null || echo 0)
        if [ "$have" != "$was" ]; then
            echo $have > $S/_have_$a
            if [ "$was" = 0 ]; then log "$a limit engaged: $have, $(meaning $a $have)"
            elif [ "$have" = 0 ]; then log "$a limit released (was $was): $(meaning $a 0)"
            else log "$a limit changed: $was -> $have, $(meaning $a $have)"; fi
        fi
        k=$(cat $S/_miss_$a 2>/dev/null || echo 0)
        if [ "$have" != "$want" ]; then
            k=$((k + 1)); [ $k = 3 ] && log "MISMATCH: policy asks $a $want, the actuator holds $have for 30 s"
        else
            [ $k -ge 3 ] && log "$a matches the policy again ($have)"; k=0
        fi
        echo $k > $S/_miss_$a
    done
    # Shutdown: the service's request, confirmed by every battery zone for 6 samples (60 s).
    req=$(cat $N/shutdown 2>/dev/null)
    if [ "$req" = 1 ] && [ -n "$SHUT" ]; then
        temps=$(for z in $(grep -lx battery /sys/class/thermal/thermal_zone*/type); do cat ${z%/type}/temp; done)
        low=$(echo "$temps" | sort -n | head -1); shown=$(for t in $temps; do echo -n "$(c1 $t) "; done)
        [ $on = 0 ] && { log "shutdown requested by the thermal service (battery ${shown}C); confirming for 60 s"; on=1; sc=0; }
        if [ -n "$low" ] && [ "$low" -ge "$SHUT" ]; then sc=$((sc + 1))
        else [ $sc -gt 0 ] && log "shutdown not confirmed: a battery zone reads $(c1 ${low:-0}) C, below $(c1 $SHUT) C; count restarts"; sc=0; fi
        if [ $sc = 6 ]; then
            if [ -e $TEST ]; then log "would shut down now: battery ${shown}C for 60 s (test switch on, power-off stubbed)"
            else log "SHUTTING DOWN: battery ${shown}C for 60 s, at or above $(c1 $SHUT) C"; sync; /system/bin/reboot shutdown; fi
        fi
    elif [ $on = 1 ]; then
        log "shutdown request released"; on=0; sc=0; on=0
    fi
    [ $((n % 360)) = 0 ] && log "summary: $(grep -v '^#' $E/sensors.tsv | while IFS='	' read -r name type why; do
        [ -n "$name" ] && t=$(cat $(zone $type)/temp 2>/dev/null) && echo -n "$name $((t / 1000)) "; done)C; brightness $(cat $N/brightness 2>/dev/null || echo -), charge $(cat $N/charge 2>/dev/null || echo -), shutdown request $(cat $N/shutdown 2>/dev/null)"
    n=$((n + 1))
    sleep 10
done
