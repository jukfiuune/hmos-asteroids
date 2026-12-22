#!/bin/bash
# Stage 2 of the USB tests (docs/usb-stage2.md is the run sheet): writes asteroids.img with file transfer, then tests it.
# From the PC the phone is plugged into. Work directory: $S2 (images, test files, logs; prepared by `pc`).
#   usb-stage2.sh pc                 PC only: hashes of both images and the tools, the layouts, the test files
#   usb-stage2.sh before             phone, read only: partition hashes, layout, free space, health
#   usb-stage2.sh stash              puts the old image on the phone's /data, for a way back over the serial shell alone
#   usb-stage2.sh write yes          WRITES the new image (./port deploy: write, readback, reboot). Only with the user's yes
#   usb-stage2.sh after              partition hash, the files that matter, both shells, health
#   usb-stage2.sh browser            the full-screen test to 230 swapchains (phone unlocked, screen on)
#   usb-stage2.sh arm | confirm      dead-man timer (10 min) before the user picks file transfer; ended once a shell answers
#   usb-stage2.sh files              copies both ways, checksums on both sides, deletes them (file transfer on, unlocked)
#   usb-stage2.sh kill               the HDI killed in the middle of a copy; the debug link must stay
#   usb-stage2.sh locked             nothing may be readable while locked
#   usb-stage2.sh midlock            a slow big copy (11 min at most) until the USER locks the phone; the next file must be refused
#   usb-stage2.sh auto               arm to clean in one go: waits for the USER's file transfer, lock and unlock by itself
#   usb-stage2.sh short              after a later image: one choice of file transfer, small copies both ways, locked: refused,
#                                    unlocked: copied again without choosing again; waits for the USER by itself
#   usb-stage2.sh clean              removes this test's folders and helpers from the phone; what is left is listed
#   usb-stage2.sh rollback yes       the old image back with ./port deploy
#   usb-stage2.sh rollback-phone yes the old image back from the stash, over whichever shell answers
# Only folders named asteroids-usb-test-* are ever listed, read or removed; the user's files are not touched or named.
cd "$(dirname "$0")/.." || exit 1
S2=${S2:-$HOME/harmony-scratch/usb/s2}
# IMG: which image is written; both have the fixed USB service, only the candidate has the L26 Turnip fix.
IMG=${IMG:-candidate}
DEPLOY=${DEPLOY:-harmony-scratch/usb/deploy-$IMG}   # <DEPLOY>/new and old: a BUILD_ROOT each, relative to the home
case $IMG in
candidate) N=b1754840942e0aac92984066cfbc73485634bab3a61b51a342113eb08ca5a459; TU=009b7be9b925463998bbbfd67330a6fe449459f95bb807b961932db3ea9baad0 ;;
fallback) N=9c143627239d865a903017753cb47361933cb11d8aa40666c657e3727e196e8f; TU=4063b185772333fb756c58f1506ad698a93f920eb3732179fa2b9a486381b246 ;;
*) echo "IMG=candidate or fallback"; exit 1 ;;
esac
NEW=${NEW:-$N}
OLD=${OLD:-57f29e4ff4c3caf9332b2e27ce0fafc0b791ad77940303d119148282c6d8adb2}     # installed since 2026-12-22, the way back
DOCS=${DOCS:-/data/service/el2/100/hmdfs/account/files/Docs}
HDI=${HDI:-native_usb_hdi_publisher}
FILES="system/bin/native_usb_hdi_publisher:066b1855da0e4156f3fb85be8a437822f18e0ab5ab28bcbe7f01ac36c15009cd
bin/usbguard:cd2708dcb0e9e8c555794c0f5aff2c25fb5d6c8dd25933b67904a49c478ae1b7
vendor/lib64/passthrough/vulkan.hvgr_v200.so:$TU
vendor/lib64/passthrough/libgallium-25.0.1.so:f085ad799fecf0faf35db4e5395b33a4b3b24fc791c72aed79378d41ff2f5079
vendor/lib64/passthrough/libEGL_impl.so:64db30f86f70880cc9050c3a0aa8b873916d47b2ea8d22a8213fd6fac364df8b"
STASH=/data/asteroids-rollback
bad=0
ok() { echo "ok  $*"; }
no() { echo "!   $*"; bad=1; }
is() { [ "$2" = "$3" ] && ok "$1" || no "$1: $2, expected $3"; }
end() { [ $bad = 0 ] && echo "STEP PASSED" || echo "STEP FAILED"; exit $bad; }
if [ -n "$PHSH" ]; then ph() { $PHSH "$1"; }; link() { :; }            # tests: another shell instead of the phone's
else ph() { scripts/usb-stage.sh sh "$1"; }; link() { scripts/usb-stage.sh link; }; fi
long() { python3 scripts/m0net.py sh "export PATH=/asteroids/bin:\$PATH; $1" "${2:-120}"; }   # network shell only
slow() { local o; o=$([ -z "$PHSH" ] && long "$1" 60 2>/dev/null); if [ -n "$o" ]; then echo "$o"; else ph "$1"; fi; }   # over 6 s of work
FOLDERS="find $DOCS -maxdepth 3 -type d -name 'asteroids-usb-test-*' 2>/dev/null"
SUPER='S=/dev/$(cd /sys/class/block; for i in *; do grep -q "^PARTNAME=super$" $i/uevent && echo $i; done)'
part() {   # <bytes> <partition>: sha256 of the first bytes of a partition, read from super itself
    long "$SUPER; set -- \$(lpmap -l \$S | grep '^$2 ' | tr '+' ' ')
        dd if=\$S bs=4096 skip=\$((\$2 / 8)) count=$(($1 / 4096)) 2>/dev/null | sha256sum | cut -d' ' -f1"
}
usbdev() { local d; for d in /sys/bus/usb/devices/*/idProduct; do
    [ "$(cat "$d")" = 0104 ] && [ "$(cat "${d%/*}/idVendor")" = 1d6b ] && { d=${d%/*}; echo "$(cat "$d/busnum") $(cat "$d/devnum")"; return; }; done; }
mtp_ready() {   # file transfer is on, and nothing on this PC has the phone open
    [ -n "$PHSH" ] && return 0
    lsusb -v -d 1d6b:0104 2>/dev/null | grep -q 'iInterface.*MTP' || { no "no file transfer interface: chosen on the phone?"; return 1; }
    pgrep -x kiod6 >/dev/null && qdbus6 2>/dev/null | grep -q kmtpd &&
        { no "KDE's kmtpd is running (a file manager opened the phone?): close that window, end kiod6, choose file transfer again"; return 1; }
    return 0
}
mtp() { "$S2/mtpfiles" $(usbdev) "$@"; }
# The phone's screenLocked, awaited in one hidumper loop on the phone (each ./port hsh starts a service once).
wait_lock() {   # <true|false> <seconds>
    [ -n "$PHSH" ] && { eval "${LOCKTEST:-:}"; return; }
    BUILD_HOST=local ./port hsh "i=0; while [ \$i -lt $(($2 / 3)) ]; do hidumper -s 3704 -a -all | grep -qE ' screenLocked[[:space:]]+$1' && { echo LOCKED=$1; break; }; sleep 3; i=\$((i+1)); done" $(($2 + 60)) 2>&1 | grep -q "LOCKED=$1"
}
mtp_on() { lsusb -v -d 1d6b:0104 2>/dev/null | grep -q 'iInterface.*MTP'; }
wait_mtp() {    # <seconds>: until the USER has chosen file transfer; the dead-man timer is renewed meanwhile, so it can't run out
    local e=$((SECONDS + $1)) n=0
    while [ $SECONDS -lt $e ]; do
        mtp_on && return 0
        [ $SECONDS -ge $n ] && { ph '/asteroids/bin/usbguard arm 300' >/dev/null && n=$((SECONDS + 60)); }
        sleep 2
    done; return 1
}
confirmed() { link && ph '/asteroids/bin/usbguard confirm' | grep -q ok && ok "a shell answers with file transfer on; timer off" || no "NOT CONFIRMED: the phone goes back to the debug gadget and reboots by itself within 6 minutes"; }
say() { echo "$(date +%T) >>> $*"; }
copytest() {    # <directory below $S2>: there and back, checksums on both sides, deleted again
    local d=$1 p f r a b c
    rm -rf "${S2:?}/${d:?}/back"; rm -f "${S2:?}/${d:?}/delete"; (cd "$S2/$d/send" && sha256sum -- *) > "$S2/$d/sums"
    mtp copy "$S2/$d" > "$S2/$d.log" 2>&1 & p=$!
    for i in $(seq 1200); do grep -q '^WAITING' "$S2/$d.log" && break; kill -0 $p 2>/dev/null || break; sleep 0.1; done
    f=$(sed -n 's/^folder //p' "$S2/$d.log"); : > "$S2/$d.phone"
    [ -n "$f" ] && slow "cd \"\$($FOLDERS | grep '/$f\$')\" && sha256sum -- *" > "$S2/$d.phone"
    touch "$S2/$d/delete"; wait $p; r=$?; grep -v '^progress\|PANIC' "$S2/$d.log"
    (cd "$S2/$d/back" 2>/dev/null && sha256sum -c --quiet "$S2/$d/sums") && [ $r = 0 ] && a=ok || a=no
    diff <(sort "$S2/$d/sums") <(sort "$S2/$d.phone") >/dev/null && b=ok || b=no
    [ -n "$f" ] && [ -z "$(ph "$FOLDERS | grep '/$f\$'")" ] && c=ok || c=no
    $a "$d: copied to the phone and back, same checksums on the PC"; $b "$d: same checksums on the phone"; $c "$d: test folder deleted over MTP"
}
image() { stat -c %s "$HOME/$DEPLOY/$1/m2/asteroids.img"; }
hash_of() { sha256sum "$1" 2>/dev/null | cut -d' ' -f1; }

case $1 in
pc)
    is "new image" "$(hash_of ~/"$DEPLOY"/new/m2/asteroids.img)" $NEW
    is "rollback image" "$(hash_of ~/"$DEPLOY"/old/m2/asteroids.img)" $OLD
    for i in new old; do [ "$(image $i)" -le $((256 << 20)) ] && ok "$i: $(image $i) bytes fit the 268435456 of asteroids_b" || no "$i is too big"; done
    for i in new old; do
        BUILD_HOST=local BUILD_ROOT=$DEPLOY/$i common/m1/super/make-super.sh >/dev/null || no "make-super $i"
        mkdir -p ~/"$DEPLOY"/$i/super; cp out/super/super-head.img out/super/layout.txt ~/"$DEPLOY"/$i/super/
    done
    cmp ~/"$DEPLOY"/{new,old}/super/super-head.img && cmp ~/"$DEPLOY"/{new,old}/super/layout.txt && ok "both images use the same layout" || no "layouts differ"
    [ -f port.conf ] && ok "port.conf is there" || no "no port.conf (./port needs one; the environment overrides it)"
    cc -D_GNU_SOURCE -O1 -Wall -Wno-format-truncation common/usb/test/mtpfiles.c -lmtp -o "$S2/mtpfiles" && ok "mtpfiles built" || no "mtpfiles"
    if [ ! -d "$S2/quick/send" ]; then
        mkdir -p "$S2/quick/send"; echo "hello from the PC" > "$S2/quick/send/small.txt"; echo names > "$S2/quick/send/тест ß 日本 é.txt"
        head -c 5000003 /dev/urandom > "$S2/quick/send/5 MB.bin"
    fi
    [ -x "$S2/tok" ] && ok "tok is there" || no "no $S2/tok (scripts/phone-tools/build.sh)"
    if [ ! -f "$S2/files/send/large.bin" ]; then
        mkdir -p "$S2/files/send"; echo "hello from the PC" > "$S2/files/send/small.txt"; : > "$S2/files/send/empty.txt"
        head -c 1000003 /dev/urandom > "$S2/files/send/odd size.bin"; echo "names" > "$S2/files/send/тест ß 日本 é.txt"
        head -c 300000000 /dev/urandom > "$S2/files/send/large.bin"; mkdir -p "$S2/emoji/send"; echo emoji > "$S2/emoji/send/😀.txt"
        head -c 1000000000 /dev/urandom > "$S2/big.bin"
    fi
    ls -l "$S2/files/send" "$S2/emoji/send" "$S2/big.bin"; end ;;
before)
    link || exit 1
    is "asteroids_b holds the rollback image" "$(part "$(image old)" asteroids_b)" $OLD
    long "$SUPER; lpmap -l \$S" | tr '+' ' ' > "$S2/layout.now"
    cmp "$S2/layout.now" ~/"$DEPLOY"/new/super/layout.txt && ok "the layout on the phone is the one to be written" || no "the layout differs"
    a=$(long "df -k /data | awk 'END { print \$(NF-2) }'"); [ "${a:-0}" -gt 5000000 ] && ok "free on /data: $((a / 1000000)) GB" || no "under 5 GB free on /data"
    [ -z "$(long '[ -e /data/asteroids/no-usbguard ] && echo x; [ -e /data/asteroids/hold ] && echo y')" ] && ok "neither hold nor no-usbguard is set" || no "hold or no-usbguard is set"
    [ -z "$(long "$FOLDERS")" ] && ok "no folders of an earlier test" || no "folders of an earlier test (clean)"
    scripts/health.sh > "$S2/health-before.txt"; echo "health: $(grep -c '^ok' "$S2/health-before.txt") ok, $(grep -c '^!' "$S2/health-before.txt") to look at"; end ;;
stash)  # the copy that is there stays until the new one is whole
    long "rm -rf /data/asteroids-rollback.new && mkdir -m 700 /data/asteroids-rollback.new" >/dev/null
    for f in ~/"$DEPLOY"/old/m2/asteroids.img ~/"$DEPLOY"/old/super/super-head.img ~/"$DEPLOY"/old/super/layout.txt common/m1/super/write-super.sh; do
        python3 scripts/m0net.py put "$f" $STASH.new/"${f##*/}" || exit 1; done
    is "new rollback copy" "$(long "sha256sum < $STASH.new/asteroids.img" | cut -d' ' -f1)" $OLD; [ $bad = 0 ] || end
    long "rm -rf /data/asteroids-rollback && mv /data/asteroids-rollback.new /data/asteroids-rollback && sync" >/dev/null
    is "rollback copy in place" "$(long "sha256sum < $STASH/asteroids.img" | cut -d' ' -f1)" $OLD; end ;;
write|rollback)
    [ "$2" = yes ] || { echo "this writes a partition: '$1 yes', after the user agreed"; exit 1; }
    [ "$1" = write ] && { i=new; h=$NEW; } || { i=old; h=$OLD; }
    is "$i image" "$(hash_of ~/"$DEPLOY"/$i/m2/asteroids.img)" $h; [ $bad = 0 ] || end
    [ "$1" = write ] && { is "stash on the phone" "$(long "sha256sum < $STASH/asteroids.img" | cut -d' ' -f1)" $OLD; [ $bad = 0 ] || end; }
    BUILD_HOST=local BUILD_ROOT=$DEPLOY/$i ./port deploy asteroids || no "deploy failed: DON'T reboot before looking (rescue-hold.sh, rollback-phone)"
    end ;;
rollback-phone)
    [ "$2" = yes ] || { echo "this writes a partition: 'rollback-phone yes'"; exit 1; }
    ph "[ -f $STASH/asteroids.img ] && { (setsid sh -c 'sh $STASH/write-super.sh $STASH asteroids; echo rc=\$?' </dev/null >/tmp/rollback.log 2>&1 &) ; echo started; }" | grep started || { no "no stash or no shell"; end; }
    for i in $(seq 60); do sleep 3; o=$(ph 'cat /tmp/rollback.log'); case $o in *rc=*) break;; esac; done; echo "$o"
    case $o in *"asteroids_b: matches"*rc=0*) ok "written and read back; now reboot (rm -f /data/asteroids/hold; sync; reboot -f)";; *) no "NOT WRITTEN: don't reboot";; esac; end ;;
after)
    link || exit 1
    is "asteroids_b holds the new image" "$(part "$(image new)" asteroids_b)" $NEW
    for l in $FILES; do is "${l%%:*}" "$(ph "sha256sum < /asteroids/${l%%:*}" | cut -d' ' -f1)" "${l##*:}"; done
    is "usbguard's running copy" "$(ph 'sha256sum < /run/usbguard/usbguard; pgrep -f "usbguard run$" >/dev/null || echo not running' | cut -d' ' -f1)" cd2708dcb0e9e8c555794c0f5aff2c25fb5d6c8dd25933b67904a49c478ae1b7
    s=$(ph '/asteroids/bin/usbguard status'); case $s in *mode=debug*bound=1*) ok "usbguard: $s";; *) no "usbguard: $s";; esac
    lsusb -v -d 1d6b:0104 2>/dev/null | grep -q 'iInterface.*MTP' && no "file transfer is on without anybody choosing it" || ok "no file transfer before it is chosen"
    scripts/health.sh > "$S2/health-after.txt"; echo "health: $(grep -c '^ok' "$S2/health-after.txt") ok, $(grep -c '^!' "$S2/health-after.txt") to look at"
    echo "new lines to look at:"; diff <(grep '^!' "$S2/health-before.txt" | tr -d 0-9 | sort) <(grep '^!' "$S2/health-after.txt" | tr -d 0-9 | sort) | grep '^>'; grep USB "$S2/health-after.txt"; end ;;
browser)
    link || exit 1; long 'mkdir -p /run/l25'; T=platform/qcom/gpu/tests/phone
    for f in $T/swapchains.sh $T/fullscreen.html "$S2/tok"; do python3 scripts/m0net.py put "$f" /run/l25/${f##*/} || exit 1; done
    long 'sh /run/l25/swapchains.sh start' 40 | tee "$S2/browser.txt"; grep -q "page in front" "$S2/browser.txt" || { long 'sh /run/l25/swapchains.sh stop'; no "page not seen"; end; }
    long 'sh /run/l25/swapchains.sh libs' | tee -a "$S2/browser.txt"
    for l in $FILES; do case $l in vendor*) grep -q "^[0-9]* $(echo "${l##*:}" | cut -c1-16)" "$S2/browser.txt" && ok "in use: ${l%%:*}" || no "not in use: ${l%%:*}";; esac; done
    long '/run/l25/swapchains.sh run 230' >/dev/null
    for i in $(seq 40); do sleep 10; o=$(long '/run/l25/swapchains.sh result' 15); echo "  $o"; case $o in done*|*DIED*|stopped*) break;; esac; done
    case $o in "done"*"new crash reports 0") ok "past 200 swapchains in one browser process, no crash";; *) no "$o";; esac
    case $o in *"browser page faults 0,"*) ok "no GPU page faults of the browser";; *) no "GPU page faults";; esac
    long 'sh /run/l25/swapchains.sh stop'; end ;;
arm) ph '/asteroids/bin/usbguard arm 600' || bad=1; end ;;
confirm) link && ph '/asteroids/bin/usbguard confirm; /asteroids/bin/usbguard status' || no "no shell: the timer will restore the debug gadget"; end ;;
files) mtp_ready || end; copytest files; copytest emoji; link; end ;;
kill)
    mtp_ready || end
    mtp interrupted "$S2/big.bin" > "$S2/kill.log" 2>&1 & p=$!
    for i in $(seq 600); do grep -q '^progress 20%' "$S2/kill.log" && break; kill -0 $p 2>/dev/null || break; sleep 0.1; done
    grep -q '^progress 20%' "$S2/kill.log" || no "the copy didn't get going"
    ph "kill -9 \$(pidof $HDI)"; t=$SECONDS; echo "killed the HDI at 20%"
    for i in $(seq 60); do kill -0 $p 2>/dev/null || break; sleep 1; done
    kill -0 $p 2>/dev/null && { kill $p; no "the PC's copy hangs"; }
    wait $p; is "the PC's copy ended with an error" $? 0; grep -v '^progress' "$S2/kill.log"
    link && ok "a debug shell answers, $((SECONDS - t)) s after the kill" || no "NO SHELL"
    if [ -z "$PHSH" ]; then
        s=$(ph '/asteroids/bin/usbguard status'); echo "    $s"
        [ -n "$(ph "pidof $HDI")" ] && ok "HarmonyOS started the HDI again" || no "the HDI wasn't started again"
        ph 'grep "usbguard: " /data/local/tmp/asteroids-boot.log | tail -8; dmesg | grep -E "BUG:|Oops|KASAN|WARNING: CPU" | tail -3'
    fi; end ;;
locked)
    mtp_ready || end
    mtp locked > "$S2/locked.log" 2>&1; is "nothing readable while locked" $? 0; cat "$S2/locked.log"
    if [ -z "$PHSH" ]; then
        ph 'grep "phone locked" /data/local/tmp/asteroids-usb-hdi.txt | tail -2' | tee "$S2/locked.phone"
        grep -q denied "$S2/locked.phone" && ok "the phone's log says so too" || no "no denial in the phone's log"; link
    fi; end ;;
midlock)
    mtp_ready || end
    rm -f "${S2:?}/go"
    MTP_SLOW=${MTP_SLOW:-1500000} MTP_GO=$S2/go mtp midlock "$S2/big.bin" "$S2/files/send/small.txt" > "$S2/midlock.log" 2>&1 & p=$!
    for i in $(seq 600); do grep -q '^progress 0%' "$S2/midlock.log" && break; kill -0 $p 2>/dev/null || break; sleep 0.1; done
    say "USER: lock the phone now (any time in the next 10 minutes)"
    wait_lock true 600 && kill -0 $p 2>/dev/null && ok "locked while the copy was running" || no "not locked during the copy"
    touch "$S2/go"; for i in $(seq 180); do kill -0 $p 2>/dev/null || break; sleep 1; done
    kill -0 $p 2>/dev/null && { kill $p; no "the copy hangs, 3 min after the lock"; }
    wait $p; is "running file finished, the next refused" $? 0; grep -v '^progress' "$S2/midlock.log"; end ;;
auto)
    link || exit 1
    say "waiting for the phone to be unlocked"; wait_lock false 900 || { no "not unlocked"; end; }
    say "USER: choose file transfer"; wait_mtp 1800 || { ph '/asteroids/bin/usbguard confirm'; no "file transfer was not chosen (timer off)"; end; }
    confirmed; [ $bad = 0 ] || end
    say "files"; "$0" files || { no "files"; end; }
    ph '/asteroids/bin/usbguard arm 300' >/dev/null; say "kill"; "$0" kill || { no "kill"; end; }
    confirmed; [ $bad = 0 ] || end
    for i in $(seq 15); do mtp_on && break; sleep 2; done
    if mtp_on; then say "file transfer came back by itself"; else
        say "USER: choose file transfer again"; wait_mtp 900 || { ph '/asteroids/bin/usbguard confirm'; no "file transfer was not chosen again (timer off)"; end; }
        confirmed; [ $bad = 0 ] || end
    fi
    say "files after the kill"; "$0" files || { no "files after the kill"; end; }
    say "midlock"; "$0" midlock || no "midlock"
    say "locked"; "$0" locked || no "locked"
    say "USER: unlock, choose charging only"; wait_lock false 900 || no "not unlocked"
    for i in $(seq 300); do mtp_on || break; sleep 2; done; mtp_on && echo "note: file transfer is still on" || ok "file transfer off again"
    say "clean"; "$0" clean || no "clean"
    link || no "a shell is missing"; scripts/health.sh > "$S2/health-end.txt"; echo "health: $(grep -c '^ok' "$S2/health-end.txt") ok"; grep '^!' "$S2/health-end.txt"; end ;;
short)
    link || exit 1
    say "waiting for the phone to be unlocked"; wait_lock false 900 || { no "not unlocked"; end; }
    say "USER: choose file transfer"; wait_mtp 1800 || { ph '/asteroids/bin/usbguard confirm'; no "file transfer was not chosen (timer off)"; end; }
    confirmed; [ $bad = 0 ] || end
    mtp_ready && copytest quick; [ $bad = 0 ] || end
    say "USER: lock the phone"; wait_lock true 900 || { no "not locked"; end; }
    "$0" locked || no "locked"
    say "USER: unlock the phone, nothing else"; wait_lock false 900 || { no "not unlocked again"; end; }
    link; for i in $(seq 10); do mtp_on && break; sleep 1; done
    mtp_on && ok "file transfer still on after lock and unlock" || no "file transfer went off with the lock"
    [ -n "$PHSH" ] || mtp_on && copytest quick
    say "USER: done, choose charge only or leave it"; "$0" clean || no clean
    scripts/health.sh > "$S2/health-short.txt"; echo "health: $(grep -c '^ok' "$S2/health-short.txt") ok"; grep '^!' "$S2/health-short.txt"; end ;;
clean)
    ph "$FOLDERS | grep '/asteroids-usb-test-[0-9]*-[0-9]*\$' | while read -r d; do rm -rf \"\${d:?}\" && echo \"removed \${d##*/}\"; done"
    ph "[ -d /run/l25 ] && sh /run/l25/swapchains.sh stop"
    n=$(ph "$FOLDERS"); [ -z "$n" ] && ok "no test folders left" || no "left: $n"
    ph "[ -d $STASH ] && echo '    the old image is still in $STASH (230 MB): remove it once the user keeps the new one'"; end ;;
*) sed -n '2,20p' "$0"; exit 1 ;;
esac
