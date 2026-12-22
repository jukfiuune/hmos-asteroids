#!/bin/busybox sh
# Init of common/usb/test/run.sh's initramfs: the phone's USB gadget code and a "PC" in one QEMU machine, joined by
# dummy_hcd. Sets the gadget up as common/m1/init does, runs usbguard and the scenarios named on the kernel command line
# (t=...), prints PASS/FAIL lines and powers off.
/bin/busybox --install -s /bin
export PATH=/bin
mount -t proc proc /proc; mount -t sysfs sys /sys; mount -t devtmpfs dev /dev; mount -t tmpfs tmp /tmp; mount -t tmpfs run /run
mount -t configfs configfs /sys/kernel/config
echo "== kernel $(uname -r)"
pass() { echo "PASS: $*"; }; fail() { echo "FAIL: $*"; }
t() { echo "@ $(cut -d. -f1 /proc/uptime)"; w=$1; shift; if "$@" >/tmp/t.out 2>&1; then pass "$w"; else fail "$w ($(tail -2 /tmp/t.out | tr '\n' ' '))"; fi; }
until_() { n=$1; shift; while ! "$@" >/dev/null 2>&1; do n=$((n - 1)); [ $n -le 0 ] && return 1; sleep 0.1; done; }

for i in 1 2; do echo dummy_udc.$i > /sys/bus/platform/drivers/dummy_udc/unbind 2>/dev/null; done    # for hostrole
G=/sys/kernel/config/usb_gadget/m1
mkdir -p $G/strings/0x409 $G/functions/acm.usb0 $G/configs/c.1/strings/0x409
echo 0x1d6b > $G/idVendor; echo 0x0104 > $G/idProduct
echo asteroids-m1 > $G/strings/0x409/serialnumber; echo HarmonyPort > $G/strings/0x409/manufacturer
echo "asteroids M1 shell" > $G/strings/0x409/product; echo acm+ncm > $G/configs/c.1/strings/0x409/configuration
ln -s $G/functions/acm.usb0 $G/configs/c.1/
mkdir -p $G/functions/ncm.usb0
echo 02:a5:7e:00:00:01 > $G/functions/ncm.usb0/dev_addr; echo 02:a5:7e:00:00:02 > $G/functions/ncm.usb0/host_addr
ln -s $G/functions/ncm.usb0 $G/configs/c.1/
UDC=$(ls /sys/class/udc | head -1); echo $UDC > $G/UDC
setsid sh -c 'while true; do sh -l </dev/ttyGS0 >/dev/ttyGS0 2>&1; sleep 1; done' &
for i in /sys/class/net/*; do [ "$(cat $i/address)" = 02:a5:7e:00:00:01 ] && ip link set ${i##*/} name m1link; done
ip link set lo up; ip link set m1link up
setsid sh -c 'while true; do nc -lk -s fe80::a5:7eff:fe00:1%m1link -p 2323 -e sh; sleep 1; done' </dev/null >/dev/null 2>&1 &

# The PC: a network namespace that takes the host end of the link every time it shows up.
unshare -n sleep 100000 & PC=$!
pcloop() { while :; do for i in /sys/class/net/*; do
    if [ "$(cat $i/address 2>/dev/null)" = 02:a5:7e:00:00:02 ]; then ip link set ${i##*/} netns $PC
        nsenter -t $PC -n sh -c "ip link set ${i##*/} name pc0; ip link set pc0 up"; fi; done; sleep 0.1; done; }
pcloop 2>/dev/null & PCLOOP=$!
net() { [ "$( (echo 'echo alive$((6*7))'; sleep 0.5) | nsenter -t $PC -n timeout 3 nc fe80::a5:7eff:fe00:1%pc0 2323)" = alive42 ]; }
serial() { a=$(ls /dev/ttyACM* 2>/dev/null | head -1); [ -n "$a" ] || return 1; stty -F $a raw -echo; : > /tmp/ser; timeout 2 cat $a > /tmp/ser & sleep 0.3; echo 'echo ser$((6*7))' > $a; sleep 1; wait $!; grep -q ser42 /tmp/ser; }
slow() { sleep 1; "$@"; }
link() { t "$1: debug network shell" until_ 80 net; }
both() { link "$1"; t "$1: debug serial shell" until_ 8 serial; grep -q ser42 /tmp/ser || {
    echo "-- serial: $(ls /dev/ttyACM* 2>&1 | tr '\n' ' ') got: $(head -c 200 /tmp/ser)"
    for p in /proc/[0-9]*; do l=$(readlink $p/fd/0); case "$l$(tr '\0' ' ' < $p/cmdline)" in *ttyGS0*) echo "   ${p#/proc/} fd0=$l state $(cut -d' ' -f3-8 $p/stat) $(tr '\0' ' ' < $p/cmdline)";; esac; done; }; }
st() { usbguard status; }
is() { st | grep -q "mode=$1 "; }

mkdir -p /tmp/typec/port0 /tmp/typec/port0-partner
export USBGUARD_TYPEC=/tmp/typec USBGUARD_MODE=/tmp/mode USBGUARD_LOG=/tmp/boot.log
echo peripheral > /tmp/mode; : > /tmp/boot.log
mkdir -p /run/usbguard; echo "Test phone" > /run/usbguard/model
both "before usbguard"
devnum() { cat /sys/bus/usb/devices/*/devnum 2>/dev/null | sort -n | tail -1; }
N0=$(devnum)
stage() { sed "s#\$U#usbguard#g; s#/run/usbguard/usbguard run#usbguard run#" /stage/$1 > /tmp/stage; sh /tmp/stage; }
start() { setsid sh -c 'while true; do usbguard run; sleep 1; done' </dev/null >/dev/null 2>&1 & }
# The PC lost the link while enumerating: M1's serial loop is gone before usbguard starts (phone, 2026-12-22).
grep -q t=hupearly /proc/cmdline && { for p in /proc/[0-9]*; do case "$(tr '\0' ' ' < $p/cmdline 2>/dev/null)$(readlink $p/fd/0)" in *ttyGS0*) kill -9 ${p#/proc/};; esac; done; serial && fail "serial shell still there"; }
case $(cat /proc/cmdline) in *t=stage*) sed -i "s/^chmod [^;]*;//" /stage/start; t "stage script: start" stage start;; *) start;; esac
t "usbguard answers" until_ 50 st
t "starting usbguard leaves the gadget alone" test "$(devnum)" = "$N0"
dev() { mtpdev $1 $2 2>>/tmp/dev.log & D=$!; until_ 100 is $1; }
host() { mtphost "$@"; }
back() { t "$1: back to debug only" until_ ${2:-100} is debug; both "$1"; host absent; }

for T in $(sed -n 's/.*t=\([^ ]*\).*/\1/p' /proc/cmdline | tr , ' '); do
echo "== $T"
case $T in
hupearly) both "loop killed before usbguard started" ;;
strings)
    dev mtp 40; both "MTP on"; host strings MTP; kill $D; back "HDI gone" ;;
ptp)
    dev ptp 40; link "PTP on"; host strings PTP; kill $D; back "PTP gone" ;;
sizes) dev mtp 55; host sizes; link "after the transfers" ;;
put) dev mtp 55; host put; link "after the transfers" ;;
speed) dev mtp 55; host speed ;;
locked) dev mtp 40; : > /tmp/locked; host locked; rm /tmp/locked; host cancel; link "after the cancels" ;;
hdideath)   # the HDI, the worker, the whole guard: each killed with file transfer on, in the middle of a transfer
    dev mtp 60; mtphost speed >/dev/null & sleep 1; kill -9 $D; back "HDI killed in a transfer" ;;
workerdeath)
    dev mtp 60; mtphost speed >/dev/null & sleep 1
    W=$(pgrep usbguard | tail -1); kill -9 $W; back "worker killed in a transfer" ;;
guarddeath)
    dev mtp 60; mtphost speed >/dev/null & sleep 1; killall -9 usbguard; back "guard killed in a transfer"
    dev mtp 60; host strings MTP; kill $D; back "and once more, normally" ;;
noenum)     # the PC refuses the new configuration: usbguard must take it back by itself
    for a in /sys/bus/usb/devices/usb*/authorized_default; do echo 0 > $a; done
    mtpdev mtp 60 2>>/tmp/dev.log & D=$!
    sleep 5; for a in /sys/bus/usb/devices/usb*/authorized_default; do echo 1 > $a; done
    # what was refused stays refused until it is plugged in again, which is what usbguard's restore does
    t "PC not taking MTP: back to debug only" until_ 200 sh -c 'grep -q "did not take" /tmp/boot.log && usbguard status | grep -q "mode=debug "'
    both "PC not taking MTP" ;;
audio)      # QEMU's USB sound card (snd-usb-audio) and the loopback card
    t "USB sound card found" until_ 100 sh -c 'cat /proc/asound/card*/usbbus'
    U=$(dirname /proc/asound/card*/usbbus | head -1); U=${U##*card}; L=$(grep -l . /proc/asound/Loopback/id >/dev/null && readlink /proc/asound/Loopback | tr -dc 0-9)
    audiotest play $U 3; audiotest loop $L
    D=$(cd -P /sys/class/sound/card$U/device/.. && pwd); audiotest pull $U $D/authorized ;;
unplug)     # the cable, by what the Type-C class says (dummy_hcd has no state for it)
    dev mtp 100; rmdir /tmp/typec/port0-partner
    t "cable out: debug only within 25 s" until_ 250 is debug; mkdir /tmp/typec/port0-partner; both "cable back" ;;
hostrole)   # the port turns host for a stick: the device controller goes away, and a new one comes with the next PC (dwc3
            # makes a new gadget object each time; here the next of dummy_hcd's controllers plays it)
    H=/sys/bus/platform/drivers/dummy_udc
    echo dummy_udc.0 > $H/unbind; sleep 6; echo dummy_udc.1 > $H/bind; both "stick and back, debug only"
    dev mtp 200; echo dummy_udc.1 > $H/unbind; sleep 20; st; is debug && pass "stick with MTP on: debug only" || fail "stick with MTP on: debug only"
    echo dummy_udc.2 > $H/bind; both "stick with MTP on, PC back"; host absent
    kill $D; wait $D; dev mtp 100; host strings MTP; kill $D; back "MTP again after that" ;;
hostsame)   # the same controller object comes back: the debug network can't bind any more, the serial shell must
    H=/sys/bus/platform/drivers/dummy_udc
    echo dummy_udc.0 > $H/unbind; sleep 3; echo dummy_udc.0 > $H/bind
    t "same controller: debug serial shell" until_ 25 slow serial; grep "DEBUG NETWORK DROPPED" /tmp/boot.log || fail "not logged" ;;
stage)      # scripts/usb-stage.sh's phone-side commands
    t "hold" stage hold; t "MTP on" until_ 50 is mtp; both "stage hold"; t "hold over" until_ 250 is debug; both "after it"; usbguard confirm
    t "hold for kill" stage holdk; t "MTP on" until_ 50 is mtp; stage kill; t "worker killed: debug only" until_ 80 is debug; both "after the kill"
    t "loop, parent and one worker" test "$(pgrep -f 'usbguard run' | wc -l)" = 3
    st | grep "armed=[1-9]" && pass "timer survives the worker" || fail "timer survives the worker"; usbguard confirm; st ;;
unbound)    # something else unbinds the gadget
    echo > $G/UDC; t "unbound by a stranger: bound again" until_ 100 sh -c "grep -q dummy $G/UDC"; both "unbound" ;;
deadman)
    dev mtp 100; usbguard arm 3; sleep 5; grep "DEAD-MAN" /tmp/boot.log
    back "dead-man timer"; usbguard confirm; t "confirmed" sh -c 'usbguard status | grep -q armed=0' ;;
reboot)
    dev mtp 100; usbguard arm 2; echo "PASS-IF-REBOOTS"; sleep 75; fail "no reboot without a confirmation" ;;
esac
done
echo "-- usbguard's log"; cat /tmp/boot.log
echo "-- the test HDI's log"; tail -25 /tmp/dev.log 2>/dev/null
dmesg | grep -E 'BUG:|WARNING:|Oops|panic|refcount' | head -5
[ "$(dmesg | grep -cE 'BUG:|WARNING:|Oops|Kernel panic')" = 0 ] && pass "no kernel warnings" || fail "kernel warnings"
echo "== DONE"
poweroff -f
