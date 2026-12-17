#!/bin/bash
# Cellular, from the laptop (phone on USB), read-only: scripts/cellular-check.sh (also run by scripts/health.sh)
#   - asteroids_atd's QMI registrations on this boot: VOICE (calls), WMS (SMS in), NAS (network, signal), UIM (SIM),
#     each with the modem's answer; a missing or refused one means that path is back to the watch's polling
#   - SIM, registration and telephony's notification filter as atd last saw them
#   - /data/asteroids/modem-state (read by the Android container's RIL): written on this boot, and how long ago
# Each line starts with ok or a "!" for something to look at. Identifiers are not printed.
cd "$(dirname "$0")/.."
python3 scripts/m0net.py sh '
T=/data/local/tmp
L=$T/asteroids-atd.log
ok() { echo "ok  cellular: $*"; }
bad() { echo "!   cellular: $*"; }
pid=$(pidof asteroids_atd)
[ -n "$pid" ] || { bad "asteroids_atd not running"; exit 0; }
n=$(grep -n "slot 1: /dev/at_mdm0 open" $L | tail -1 | cut -d: -f1)
B=$(tail -n +${n:-1} $L)
reg() { # <name> <pattern of the answer line>
    a=$(echo "$B" | grep -E "$2" | tail -1 | cut -d" " -f2-)
    case "$a" in "") bad "$1: no registration on this boot";; *refused*) bad "$1: $a";; *) ok "$1: $a";; esac
}
reg "calls (VOICE)" "voice: call events"
reg "SMS (WMS)" "sms: WMS reports"
reg "network (NAS)" "nas: indications"
reg "signal (NAS)" "nas: signal thresholds"
reg "SIM (UIM)" "uim: card events"
l=$(echo "$B" | grep "sms: WMS lists" | tail -1 | cut -d" " -f2-)
case "$l" in "") bad "SMS (WMS): no stored-message list on this boot";; *failed*) bad "$l";; *) ok "$l";; esac
s=$(echo "$B" | grep "watch: SIM" | tail -1 | cut -d" " -f2-)
case "$s" in *ready*) case "$s" in *not*) bad "$s";; *) ok "$s";; esac;; *) bad "no SIM state on this boot";; esac
r=$(echo "$B" | grep -E "<< \+CREG: (2,)?[0-9]" | tail -1 | sed -E "s/.*\+CREG: (2,)?([0-9]).*/\2/")
case "$r" in 1|5) ok "registered (+CREG stat $r)";; *) bad "not registered (+CREG stat ${r:-none})";; esac
f=$(echo "$B" | grep "filter:" | tail -1 | cut -d" " -f2-)
echo "    ${f:-filter: not told yet (atd polls as if wanted)}"
up=$(cut -d. -f1 /proc/uptime); now=$(date +%s); m=$(stat -c %Y /data/asteroids/modem-state 2>/dev/null)
if [ -z "$m" ]; then bad "modem-state missing"
elif [ $((now - m)) -ge $up ]; then bad "modem-state not written on this boot (last $(( (now - m) / 60 )) min ago)"
else ok "modem-state written $((now - m)) s ago"; fi
v=$(pidof anco_vrild)
[ -n "$v" ] && echo "    anco_vrild: $(grep "state:" $T/anco-vril.txt 2>/dev/null | tail -1 | cut -d" " -f1-7)"
' 30
