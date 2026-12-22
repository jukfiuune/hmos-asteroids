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
# This boot: from the last "slot 1 ... open" line, on a copy without NUL bytes (the log runs on across boots and can hold them from
# a reset mid-write, on which grep -n and tail -n count lines differently).
tr -d "\000" < $L > $T/atd-clean.log
n=$(grep -n "slot 1: /dev/at_mdm0 open" $T/atd-clean.log | tail -1 | cut -d: -f1)
B=$(tail -n +${n:-1} $T/atd-clean.log); rm -f $T/atd-clean.log
reg() { # <name> <pattern of the answer line>
    a=$(echo "$B" | grep -E "$2" | tail -1 | cut -d" " -f2-)
    case "$a" in "") bad "$1: no registration on this boot";; *refused*) bad "$1: $a";; *) ok "$1: $a";; esac
}
reg "calls (VOICE)" "voice: call events"
reg "SMS (WMS)" "sms: WMS reports (on|refused)"
reg "network (NAS)" "nas: indications"
reg "signal (NAS)" "nas: signal thresholds"
reg "SIM (UIM)" "uim: card events"
# Two lists per round (unread, read); the read one answers an error when there are none: one good answer is enough.
l=$(echo "$B" | grep "sms: WMS lists" | grep -v failed | tail -1 | cut -d" " -f2-)
case "$l" in "") bad "SMS (WMS): no successful stored-message list on this boot";; *) ok "$l";; esac
# Incoming SMS handed to the library but not acknowledged by telephony: until b94fb44 the library dropped about one in
# two (it read the PDU over the +CMT line); any now means a message waits for the 60 s retry in atd or is lost.
h=$(echo "$B" | grep -c "sms: message .* to the library"); u=$(echo "$B" | grep -c "sms: message .* not acknowledged")
[ "$u" = 0 ] && ok "SMS in: $h handed over on this boot, all acknowledged" || bad "SMS in: $u of $h hand-overs not acknowledged by telephony"
# Acknowledged SMS that Messages never stored (2026-12-17: the long-running com.ohos.mms process stopped storing after
# about an hour; telephony acked, the static subscriber handed over and died). Messages kept by telephony more than 30 s
# ago against received rows in the store dated from this boot (minus 10 min for sender clocks); approximate.
up=$(cut -d. -f1 /proc/uptime); now=$(date +%s)
k=$(echo "$B" | grep "sms: message .* kept by telephony" | awk -v lim=$(( (up - 30) * 1000 )) "\$1 < lim" | wc -l)
db=/data/app/el2/100/database/com.ohos.telephonydataability/rdb/sms_mms.db
st=$(chroot /proc/$pid/root /system/bin/sqlite3 -readonly $db "select count(*) from sms_mms_info where is_sender=1 and start_time >= $(( (now - up - 600) * 1000 ));" 2>/dev/null)
case "$st" in "") echo "    SMS store: not readable";;
    *) [ "$st" -ge "$k" ] && ok "SMS store: $k acked on this boot, $st received rows" || bad "SMS store: $k acked on this boot but only $st received rows (Messages not storing? docs/gaps.md)";; esac
c=$(echo "$B" | grep "+CLCC failed" | grep -vc "kept as \"\"")
[ "$c" = 0 ] || echo "    calls: modem +CLCC failed $c times on this boot (atd kept the last list)"
s=$(echo "$B" | grep "watch: SIM" | tail -1 | cut -d" " -f2-)
case "$s" in *ready*) case "$s" in *not*) bad "$s";; *) ok "$s";; esac;; *) bad "no SIM state on this boot";; esac
r=$(echo "$B" | grep -E "<< \+CREG: (2,)?[0-9]" | tail -1 | sed -E "s/.*\+CREG: (2,)?([0-9]).*/\2/")
case "$r" in 1|5) ok "registered (+CREG stat $r)";; *) bad "not registered (+CREG stat ${r:-none})";; esac
# CS fallback needs a combined LTE attach: the service domain the modem reports (NAS GET_SYS_INFO, LTE system info: 3 = CS+PS).
# On 2026-12-17 the phone stayed "registered" in +CREG while calls and SMS did not arrive (mobile data off, Wi-Fi on).
Q=$T/qprobe
if [ -x $Q ]; then
    d=$($Q 3 0 0x4d | tr " " "\n" | grep "^\[19/" | cut -d] -f2 | cut -c1-4)
    case "$d" in 0103) ok "LTE service domain CS+PS (calls and SMS can reach the phone)";;
        01*) bad "LTE service domain ${d#01} (not CS+PS: calls and SMS cannot reach the phone; 2 = PS only)";;
        *) echo "    LTE service domain: not on LTE";; esac
else
    echo "    LTE service domain: not checked ($Q missing: scripts/port put it from m2/out-modem/asteroids_qprobe)"
fi
c=$(echo "$B" | grep -E "data: (up on|call on context .* ended)" | tail -1)
case "$c" in *"data: up"*) echo "    mobile data: call up";; "") echo "    mobile data: no call on this boot";;
    *) echo "    mobile data: no call (ended at $(( ${c%% *} / 1000 )) s of uptime)";; esac
q=$(echo "$B" | grep "qmi: in" | tail -1 | cut -d" " -f2-)
[ -n "$q" ] && echo "    $q"
f=$(echo "$B" | grep "filter:" | tail -1 | cut -d" " -f2-)
echo "    ${f:-filter: not told yet (atd polls as if wanted)}"
up=$(cut -d. -f1 /proc/uptime); now=$(date +%s); m=$(stat -c %Y /data/asteroids/modem-state 2>/dev/null)
if [ -z "$m" ]; then bad "modem-state missing"
elif [ $((now - m)) -ge $up ]; then bad "modem-state not written on this boot (last $(( (now - m) / 60 )) min ago)"
else ok "modem-state written $((now - m)) s ago"; fi
v=$(pidof anco_vrild)
[ -n "$v" ] && echo "    anco_vrild: $(grep "state:" $T/anco-vril.txt 2>/dev/null | tail -1 | cut -d" " -f1-7)"
' 30
