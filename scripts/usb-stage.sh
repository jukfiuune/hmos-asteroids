#!/bin/bash
# The first USB tests on the phone (docs/usb.md, stages 0 and 1), from the PC the phone is plugged into. No partition
# is written; usbguard runs from RAM and a reboot removes it.
#   usb-stage.sh look               stage 0: reads the port's state, changes nothing
#   usb-stage.sh start <usbguard>   copies usbguard to /run, starts it, checks that the gadget was left alone
#   usb-stage.sh hold               file transfer on for 20 s with the 90 s dead-man timer; confirmed only if a shell
#                                   answered during it and after it
#   usb-stage.sh kill               the same, with usbguard's worker killed in the middle
#   usb-stage.sh reboot             the dead-man timer left alone: the phone must reboot by itself (THE PHONE REBOOTS)
#   usb-stage.sh link               which of the two shells answer; repairs the PC's side of the network one (nmcli)
#   usb-stage.sh sh "<command>"     a command over whichever shell answers, the network one first
#   usb-stage.sh print <step>       a step's phone-side commands (tested in QEMU: common/usb/test)
# Every gadget change re-enumerates the phone. If harmony_net.sh or NetworkManager then has the PC's interface in a
# bad state, the serial shell (/dev/ttyACM*, no network, no root) still answers, and that is enough to confirm.
cd "$(dirname "$0")/.." || exit 1
E='export PATH=/asteroids/bin:$PATH; U=/run/usbguard/usbguard'
LOOK='echo "mode: $(cat /sys/bus/platform/devices/a600000.ssusb/mode)"; cd /sys/kernel/config/usb_gadget/m1 && echo "gadget: UDC=$(cat UDC) os_desc=$(cat os_desc/use) links: $(ls configs/c.1 | tr "\n" " ")"
for u in /sys/class/udc/*; do echo "udc: ${u##*/} $(cat $u/state) function=$(cat $u/function)"; done
for p in /sys/class/typec/port*; do echo "typec: ${p##*/} $(cat $p/data_role $p/power_role 2>/dev/null | tr "\n" " ")"; done; ls /sys/class/usb_role
echo "m1link: $(cat /sys/class/net/m1link/carrier)"; zcat /proc/config.gz | grep -E "CONFIG_USB_(CONFIGFS_F_FS|STORAGE|HID|XHCI_HCD)=|CONFIG_SND_USB_AUDIO="
pgrep -f "usbguard run" >/dev/null && echo "usbguard: running" || echo "usbguard: not running"; chroot /hmos-root /system/bin/param get persist.sys.usb.config'
START='chmod 755 $U; setsid sh -c "while true; do /run/usbguard/usbguard run; sleep 2; done" </dev/null >/dev/null 2>&1 & sleep 3; $U status'
HOLD='$U arm 90 && { setsid $U hold mtp 20 </dev/null >/run/usbguard/hold.log 2>&1 & }'
HOLDK='$U arm 90 && { setsid $U hold mtp 60 </dev/null >/run/usbguard/hold.log 2>&1 & }'
KILL='kill -9 $(pgrep -n -f "usbguard run")'
REBOOT='$U arm 5'

iface() { grep -l 02:a5:7e:00:00:02 /sys/class/net/*/address 2>/dev/null | head -1 | cut -d/ -f5; }
net() { timeout 8 python3 scripts/m0net.py sh "$E; $1" 6 2>/dev/null; }
serial() {
    local d; d=$(ls /dev/serial/by-id/*asteroids-m1-if00 2>/dev/null | head -1); [ -n "$d" ] || return 1
    M0SH_DEV=$d timeout 12 python3 scripts/m0sh.py "$E; $1" 8 2>/dev/null
}
# Commands that must not run twice go through ph only after a shell was seen to answer.
ph() { if [ "$(net 'echo up')" = up ]; then net "$1"; elif [ "$(serial 'echo up')" = up ]; then echo "(serial shell)" >&2; serial "$1"; else echo "NO SHELL ANSWERS" >&2; return 1; fi; }
link() {   # <seconds>: waits for a shell; says which answer
    local end=$((SECONDS + $1)) n= s= i next=0
    while [ $SECONDS -lt $end ]; do
        [ "$(net 'echo up')" = up ] && n=yes; [ "$(serial 'echo up')" = up ] && s=yes
        [ -n "$n" ] && [ -n "$s" ] && break
        i=$(iface)
        # No root needed: NetworkManager's own permissions. Not while it still has its first name (usb0), and again if taken again.
        if [ -z "$n" ] && [ -n "$i" ] && [ "$i" != usb0 ] && [ $SECONDS -ge $next ]; then
            echo "  network shell silent on $i: $(nmcli -g GENERAL.STATE,GENERAL.NM-MANAGED device show "$i" 2>&1 | tr '\n' ' '); taking it back"
            nmcli device set "$i" managed yes; nmcli -w 8 device connect "$i" >/dev/null 2>&1; next=$((SECONDS + 5))
        fi
        sleep 1
    done
    echo "  network shell: ${n:-NO}, serial shell: ${s:-NO}"; [ -n "$n$s" ]
}
# <seconds>: until usbguard itself says it is back to debug only; a fixed wait once looked just before the change.
debug_only() {
    local end=$((SECONDS + $1)) st
    while [ $SECONDS -lt $end ]; do
        st=$(ph '$U status' 2>/dev/null); case "$st" in *mode=debug*bound=1*lease=0*) echo "$st"; return 0;; esac; sleep 1
    done
    echo "${st:-no answer}"; return 1
}
giveup() { echo "NOT CONFIRMED: $*. The phone restores the gadget when the timer ends (90 s after the start) and reboots 60 s later."; exit 1; }
mtp_seen() { lsusb -v -d 1d6b:0104 2>/dev/null | grep -q 'iInterface.*MTP'; }

case $1 in
look) ph "$LOOK"; link 15 ;;
link) link 30 ;;
sh) ph "$2" ;;
print) case $2 in start) echo "$START";; hold) echo "$HOLD";; holdk) echo "$HOLDK";; kill) echo "$KILL";; reboot) echo "$REBOOT";; look) echo "$LOOK";; esac ;;
start)
    [ -f "$2" ] || { echo "usbguard binary?"; exit 1; }
    net 'pgrep -f "usbguard run"' | grep -q . && { echo "usbguard already runs"; exit 1; }
    net 'mkdir -p /run/usbguard' ; python3 scripts/m0net.py put "$2" /run/usbguard/usbguard || exit 1
    a=$(lsusb -d 1d6b:0104); ph "$START"; link 20 || exit 1
    [ "$a" = "$(lsusb -d 1d6b:0104)" ] && echo "gadget left alone" || echo "THE PHONE RE-ENUMERATED (it should not have)" ;;
hold|kill)
    link 15 || exit 1
    if [ "$1" = hold ]; then ph "$HOLD"; else ph "$HOLDK"; fi || exit 1
    sleep 4; mtp_seen && echo "the PC sees the MTP interface" || echo "THE PC DOES NOT SEE MTP"
    echo "with file transfer on:"; link 12 || giveup "no shell while file transfer was on"
    if [ "$1" = kill ]; then ph "$KILL"; fi
    debug_only 30 || giveup "not back to debug only"
    echo "after it:"; link 15 || giveup "no shell after file transfer"
    mtp_seen && giveup "the PC still sees MTP"
    ph '$U confirm; cat /run/usbguard/hold.log; grep "usbguard: " /data/local/tmp/asteroids-boot.log | tail -12' ;;
reboot)
    link 15 || exit 1; b=$(ph 'cat /proc/sys/kernel/random/boot_id'); [ -n "$b" ] || exit 1
    ph "$REBOOT"; echo "waiting for the phone to reboot by itself (65 s, then the boot)"; sleep 75
    link 200 || { echo "NOT BACK: hold the power key"; exit 1; }
    n=$(ph 'cat /proc/sys/kernel/random/boot_id'); [ -n "$n" ] && [ "$b" != "$n" ] && echo "rebooted by itself" || { echo "NOT REBOOTED"; exit 1; } ;;
*) sed -n '2,16p' "$0"; exit 1 ;;
esac
