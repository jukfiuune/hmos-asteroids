#!/bin/bash
# Stage 3 of the USB tests (docs/usb-stage3.md is the run sheet): a stick, a keyboard or mouse, a USB-C headset in the phone's port.
# There is no debug link meanwhile: common/usb/test/accessories.sh records on the phone, and this script waits for the PC's cable.
#   usb-stage3.sh before             phone, read only: which USB service, usbguard, both shells, health
#   usb-stage3.sh auto [write]       starts the recorder, waits (up to 60 min) for the phone to come back, fetches and judges
#                                    the record. "write": the stick gets a test file, only with its owner's yes
#   usb-stage3.sh report             fetches and judges the record again
#   usb-stage3.sh clean              stops the recorder, removes its folder from the phone
cd "$(dirname "$0")/.." || exit 1
S3=${S3:-$HOME/harmony-scratch/usb/s3}; mkdir -p "$S3"
P=/data/asteroids/usb3; bad=0
ok() { echo "ok  $*"; }
no() { echo "!   $*"; bad=1; }
end() { [ $bad = 0 ] && echo "STEP PASSED" || echo "STEP FAILED"; exit $bad; }
ph() { scripts/usb-stage.sh sh "$1"; }
long() { python3 scripts/m0net.py sh "export PATH=/asteroids/bin:\$PATH; $1" "${2:-60}"; }
say() { echo "$(date +%T) >>> $*"; }
judge() {   # the record -> what worked; an accessory that never came is "not tested"
    local l=$S3/record.only; sed '/^--- kernel/,$d' "$S3/record.txt" > "$l"
    verdict() { if ! grep -qE "$2" "$l"; then echo "-   $1: not tested (not seen on the port)"; elif grep -qE "$3" "$l"; then ok "$1: $(grep -E "$3" "$l" | tail -1 | cut -d' ' -f2-)"; else no "$1: seen, but no good result"; fi; }
    grep -q "data host" "$l" && ok "the phone became the host" || no "the phone never became the host"
    verdict stick "interface class 08" "stick: result ok"
    verdict "keyboard or mouse" "^[0-9]+ input event" "input event[0-9]+: result ok"
    verdict headset "interface class 01" "sound card[0-9]+: result ok"
    grep -q "accessory mode analog" "$l" && echo "    an analog headset (no chip of its own) was plugged in: not supported (gaps I16)"
    grep -qE "buzz 3|CHECKSUM|hung" "$l" && no "$(grep -E "result .*(CHECKSUM|hung|failed|no folder)|buzz 3" "$l" | head -3)"
    grep -q "a PC is back" "$l" && ok "the debug link came back by itself" || no "the recorder didn't see the PC come back (rebooted by the timer?)"
}
fetch() { ph "sh $P/accessories.sh report 200" > "$S3/record.txt"; ph 'tail -60 /data/local/tmp/asteroids-usb-hdi.txt; grep "usbguard: " /data/local/tmp/asteroids-boot.log | tail -40' > "$S3/services.txt"; }
case $1 in
before)
    scripts/usb-stage.sh link || exit 1
    [ "$(long 'sha256sum < /proc/$(pidof native_usb_hdi_publisher)/exe' | cut -d' ' -f1)" = 066b1855da0e4156f3fb85be8a437822f18e0ab5ab28bcbe7f01ac36c15009cd ] && ok "the fixed USB service runs" || echo "    note: not the fixed USB service (57f29e4f): enough for this stage, file transfer refuses copies"
    s=$(ph '/asteroids/bin/usbguard status'); case $s in *mode=debug*bound=1*armed=0) ok "usbguard: $s";; *) no "usbguard: $s";; esac
    scripts/health.sh > "$S3/health-before.txt"; echo "health: $(grep -c '^ok' "$S3/health-before.txt") ok"; grep '^!' "$S3/health-before.txt"; end ;;
auto)
    python3 scripts/m0net.py put common/usb/test/accessories.sh /run/accessories.sh || exit 1
    b=$(ph 'cat /proc/sys/kernel/random/boot_id'); long "sh /run/accessories.sh start $2" | tee "$S3/start.txt"; grep -qx recording "$S3/start.txt" || { no "the recorder didn't start"; end; }
    say "USER: unplug the PC's cable and begin"
    for i in $(seq 1800); do ls /dev/serial/by-id/*asteroids-m1-if00 >/dev/null 2>&1 || break; sleep 1; done
    ls /dev/serial/by-id/*asteroids-m1-if00 >/dev/null 2>&1 && { long "sh $P/accessories.sh stop"; no "never unplugged; recorder stopped"; end; }
    say "unplugged; recording on the phone"
    for i in $(seq 3600); do ls /dev/serial/by-id/*asteroids-m1-if00 >/dev/null 2>&1 && break; sleep 1; done
    say "back on the PC"; scripts/usb-stage.sh link || no "NO SHELL"
    [ "$(ph 'cat /proc/sys/kernel/random/boot_id')" = "$b" ] && ok "no reboot meanwhile" || no "THE PHONE REBOOTED meanwhile (the timer, or a crash)"
    sleep 5; fetch; cat "$S3/record.txt" | sed '/^--- kernel/,$d'; judge
    ph '/asteroids/bin/usbguard confirm; /asteroids/bin/usbguard status; dmesg | grep -E "BUG:|Oops|WARNING: CPU" | tail -3'
    scripts/health.sh > "$S3/health-after.txt"; echo "health: $(grep -c '^ok' "$S3/health-after.txt") ok"; grep '^!' "$S3/health-after.txt"; end ;;
report) fetch; judge; end ;;
judge) judge; end ;;       # tests: $S3/record.txt as it is
clean) ph "sh $P/accessories.sh stop; rm -rf /data/asteroids/usb3 /run/accessories.sh; ls -d $P 2>/dev/null"; end ;;
*) sed -n '2,10p' "$0"; exit 1 ;;
esac
