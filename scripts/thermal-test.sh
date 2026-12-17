#!/bin/bash
# Walks the active thermal policy up and down without heating the phone: fake readings through the kernel's thermal
# emulation (emul_temp on the zone; the thermal HDI reads the zone's temp, so the service sees them), and checks each
# step's cooling-device states, the charger firmware's limit and svc/thermal.sh's engage/release lines. Run from the
# laptop with the phone booted (M1's root shell over USB):  scripts/thermal-test.sh
#
# Safe by construction:
#   - only zones whose kernel trips are 125 C placeholders with no cooling device bound are emulated (board_ntc, both
#     battery zones, usb2_port_ntc); never the SoC, CPU, GPU or the charger PMIC (real trips);
#   - refuses to start unless the real readings are low (battery and board below 38 C);
#   - the shutdown step runs only with /dev/asteroids-thermal-shutdown-test present (svc/thermal.sh then logs "would
#     shut down now" in place of powering off), set right before and checked again; tmpfs, so a reboot clears it;
#   - after each release the charger firmware's limit must be back at what it reported before the test (the release
#     writes 9840, above the firmware's own maximum, which it then reports again);
#   - on any exit, every emulation is switched off (emul_temp 0) first, then the switch removed.
set -u
cd "$(dirname "$0")/.."
sh() { python3 scripts/m0net.py sh "$1" "${2:-30}"; }
T=/dev/asteroids-thermal-shutdown-test
fails=0
zones() { sh "for z in /sys/class/thermal/thermal_zone*; do [ \"\$(cat \$z/type)\" = $1 ] && echo \$z; done" | tr -d '\r' | tr '\n' ' ' | sed 's/ *$//'; }
BOARD=$(zones board_ntc); BATT=$(zones battery); USB=$(zones usb2_port_ntc)
[ -n "$BOARD" ] && [ $(echo $BATT | wc -w) = 2 ] && [ -n "$USB" ] || { echo "zones not found: board=$BOARD batt=$BATT usb=$USB"; exit 1; }
ALL="$BOARD $BATT $USB"
emul() { local v=$1; shift; sh "$(for z in "$@"; do echo -n "echo $v > $z/emul_temp; "; done)" >/dev/null; }
cleanup() { emul 0 $ALL; sh "rm -f $T; ls $T 2>&1 | grep -q 'No such' && echo 'cleanup: emulation off, test switch removed'"; }
trap cleanup EXIT

pre=$(sh "for z in $BOARD $BATT; do cat \$z/temp; done; ls -l /dev/asteroids-thermal/; grep -c 'thermal: REFUSED' /data/local/tmp/asteroids-boot.log")
echo "$pre"
for t in $(echo "$pre" | head -3); do [ "$t" -lt 38000 ] || { echo "a real reading is $t m°C: too warm to test, stopping"; exit 1; }; done
echo "$pre" | grep -q 'brightness ->' && echo "$pre" | grep -q 'charge ->' || { echo "actuators not linked; see the boot log"; exit 1; }
mark=$(sh "wc -l < /data/local/tmp/asteroids-boot.log" | tr -d ' \r')

# The charger firmware moves its own limit (6396, 4920, 3444 mA seen in one run, by charge state): a release must
# bring back what it reported just before that group of steps.
f0() { F0=$(($(sh "cat /sys/class/power_supply/battery/charge_control_limit" | tr -d ' \r') / 1000)); echo "   (firmware limit before: $F0 mA)"; }
# step <label> <wait s> <want brightness> <want charge> <want firmware mA or -> <want log line or ->
step() {
    local label=$1 wait=$2 wb=$3 wc=$4 wf=$5 wl=$6
    sleep $wait
    local r; r=$(sh "cat /dev/asteroids-thermal/brightness /dev/asteroids-thermal/charge /sys/class/power_supply/battery/charge_control_limit; tail -n +$((mark + 1)) /data/local/tmp/asteroids-boot.log | grep ' thermal: '" | tr -d '\r')
    local b c f; b=$(echo "$r" | sed -n 1p); c=$(echo "$r" | sed -n 2p); f=$(($(echo "$r" | sed -n 3p) / 1000))
    [ "$c" = 0 ] && c=9840          # never written since boot: no cap, like the release value
    local ok=1
    [ "$b" = "$wb" ] && [ "$c" = "$wc" ] || ok=0
    [ "$wf" = - ] || [ "$f" = "$wf" ] || ok=0
    [ "$wl" = - ] || echo "$r" | tail -n +4 | grep -q "$wl" || ok=0
    [ $ok = 1 ] && echo "PASS $label: brightness $b, charge $c, firmware $f mA" ||
        { echo "FAIL $label: brightness $b (want $wb), charge $c (want $wc), firmware $f mA (want $wf), log '$wl'"; fails=$((fails + 1)); }
    echo "$r" | tail -n +4 | sed 's/^/      /'
    mark=$(sh "wc -l < /data/local/tmp/asteroids-boot.log" | tr -d ' \r')
}

echo "== skin (board_ntc): brightness caps 2802/2659/1961 at 43/45/47 C, clear 2 C lower"
emul 44000 $BOARD; step "shell 44 C" 25 81 9840 - "brightness limit engaged: 81"
emul 46000 $BOARD; step "shell 46 C" 25 90 9840 - "limit changed: 81 -> 90"
emul 48000 $BOARD; step "shell 48 C" 25 134 9840 - "limit changed: 90 -> 134"
emul 42000 $BOARD; step "shell 42 C (holds level 2)" 25 81 9840 - "limit changed: 134 -> 81"
emul 0 $BOARD;     step "shell real" 25 0 9840 - "brightness limit released"
echo "== battery: 2000 mA from 35 C, 1000 from 41 C, 300 from 43 C (/proc/charger/scenario_fcc, read back from the firmware)"
f0; emul 36000 $BATT; step "battery 36 C" 25 0 2000 2000 "charge limit engaged: 2000"
emul 42000 $BATT; step "battery 42 C" 25 0 1000 1000 "2000 -> 1000"
emul 44000 $BATT; step "battery 44 C" 25 0 300 300 "1000 -> 300"
emul 0 $BATT;     step "battery real" 25 0 9840 $F0 "charge limit released"
echo "== USB connector: 2000 mA from 45 C, 1000 from 55 C"
f0; emul 56000 $USB; step "usb 56 C" 25 0 1000 1000 "charge limit engaged: 1000"
emul 0 $USB;     step "usb real" 25 0 9840 $F0 "charge limit released"
echo "== shutdown at 68 C sustained 60 s, power-off stubbed"
sh ": > $T" >/dev/null
[ "$(sh "[ -e $T ] && echo on" | tr -d '\r')" = on ] || { echo "test switch not set: shutdown step skipped"; exit 1; }
f0; emul 70000 $BATT; step "battery 70 C, 30 s (request, not yet confirmed)" 30 134 300 300 "shutdown requested by the thermal service"
step "battery 70 C, 90 s (confirmed, stubbed)" 60 134 300 300 "would shut down now"
emul 0 $BATT; step "battery real" 30 0 9840 $F0 "shutdown request released"
echo "$fails failed"
exit $fails
