# The thermal mapping, checked and watched (HarmonyOS init service asteroids_thermal, once, on
# bootevent.powermgr.ready=true). The thermal HDI reads the zones of /asteroids/etc/thermal/sensors.tsv
# (device/asteroids/thermal) and the thermal service applies policy.tsv, observe-only (thermal level only). This:
#   - at start, one line per sensor: its zone, the zone number and the reading; a zone that doesn't exist, a reading
#     below 0 or above 120 C, or a shell_* (virtual) zone is REFUSED: logged, and scripts/health.sh shows it;
#   - then every 30 s works out each policy cluster's level from the same table and logs every change, with the
#     reading, so what the thermal service should be doing is in the boot log; a summary line every hour.
TAG=thermal
. /asteroids/boot/lib.sh
E=/asteroids/etc/thermal
[ -f $E/sensors.tsv ] && [ -f $E/policy.tsv ] || fail "REFUSED: no $E/sensors.tsv or policy.tsv in the image"
zone() { for z in /sys/class/thermal/thermal_zone*; do [ "$(cat $z/type 2>/dev/null)" = "$1" ] && { echo $z; return; }; done; }
grep -v '^#' $E/sensors.tsv | while IFS='	' read -r name type why; do
    [ -n "$name" ] || continue
    z=$(zone "$type"); t=$(cat $z/temp 2>/dev/null)
    case $type in shell_*) log "REFUSED: $name maps to $type, a virtual NTC nobody writes"; continue;; esac
    if [ -z "$z" ]; then log "REFUSED: $name: no thermal zone of type $type"
    elif [ -z "$t" ] || [ "$t" -lt 0 ] || [ "$t" -gt 120000 ]; then log "REFUSED: $name: $type (${z##*/}) reads '${t}' (outside 0-120 C)"
    else log "map $name = $type (${z##*/}) $((t / 1000)).$(((t % 1000) / 100)) C"
         d=$(grep -lx "$type" /sys/class/thermal/thermal_zone*/type | wc -l)
         [ "$d" -gt 1 ] && log "note: $d zones of type $type; this check reads the first, the HDI may read another"; fi
done
# Cluster levels from policy.tsv, as the service computes them (threshold to enter, clear to leave).
S=/tmp/asteroids-thermal; mkdir -p $S
n=0
while :; do
    grep -v '^#' $E/policy.tsv | awk -F'\t' 'NF >= 7 { print $1, $2, $3 }' | sort -u | while read -r c s order; do
        type=$(awk -F'\t' -v n="$s" '$1 == n { print $2 }' $E/sensors.tsv)
        z=$(zone "$type"); t=$(cat $z/temp 2>/dev/null); [ -n "$t" ] || continue
        old=$(cat $S/$c 2>/dev/null || echo 0); new=$old
        # Raise while the next level's threshold is crossed; drop while below the current level's clear.
        lvl() { awk -F'\t' -v c="$c" -v l="$1" -v f="$2" '$1 == c && $4 == l { print $f }' $E/policy.tsv; }
        past() { if [ $order = asc ]; then [ "$t" -ge "$1" ]; else [ "$t" -le "$1" ]; fi; }   # entered a level
        back() { if [ $order = asc ]; then [ "$t" -lt "$1" ]; else [ "$t" -gt "$1" ]; fi; }   # left it
        while th=$(lvl $((new + 1)) 5) && [ -n "$th" ] && past "$th"; do new=$((new + 1)); done
        while [ $new -gt 0 ] && cl=$(lvl $new 6) && [ -n "$cl" ] && back "$cl"; do new=$((new - 1)); done
        if [ $new != $old ]; then
            echo $new > $S/$c
            tl=$(lvl $new 7); log "$c level $old -> $new ($s $((t / 1000)).$(((t % 1000) / 100)) C; thermal level ${tl:-0})"
        fi
    done
    [ $((n % 120)) = 0 ] && log "summary: $(grep -v '^#' $E/sensors.tsv | while IFS='	' read -r name type why; do
        [ -n "$name" ] && t=$(cat $(zone $type)/temp 2>/dev/null) && echo -n "$name $((t / 1000)) "; done)C"
    n=$((n + 1))
    sleep 30
done
