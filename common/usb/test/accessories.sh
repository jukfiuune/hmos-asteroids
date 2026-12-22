#!/asteroids/bin/busybox sh
# Stage 3's recorder (docs/usb-stage3.md): runs on the phone, in M1's shell, while the port holds a stick, a keyboard, a mouse
# or a headset and no PC can look. Everything goes to /data/asteroids/usb3, which survives a reboot.
#   accessories.sh start [write]   records until a PC is back; "write": also a test file on the stick, in a folder of our own
#   accessories.sh report | stop
# Recorded: the port's roles; each device's USB id, class and driver; how the stick is mounted and, with "write", 20 MB there and back; the NUMBER of
# input events per device; the sound card's streams (rate, format, running or not); the kernel's USB lines. Never recorded: which keys, file names on the
# stick, sound, serial numbers. One buzz: this accessory is recorded, it can be unplugged. Three: something is wrong, unplug it too.
# The dead-man timer (usbguard arm) is renewed while the phone is the host and runs once the port is empty: no PC link
# within 10 minutes of the last accessory, or a dead recorder, ends in a reboot, which brings the debug gadget back.
export PATH=${TESTPATH:-/asteroids/bin}
D=${D:-/data/asteroids/usb3}; SYS=${SYS:-/sys}; G=${GUARD:-/asteroids/bin/usbguard}; H=${H-/hmos-root}; ASOUND=${ASOUND:-/proc/asound}
KMSG=${KMSG:-/dev/kmsg}; MOUNTS=${MOUNTS:-/proc/self/mountinfo}; CTRL=${CTRL:-a600000.}
up() { cut -d. -f1 /proc/uptime; }
log() { echo "$(up) $*" >> $D/log; }
r() { cat "$1" 2>/dev/null; }
chosen() { sed 's/.*\[\(.*\)\].*/\1/' "$1" 2>/dev/null; }      # "host [device]" -> device
buzz() { for i in $(seq $1); do ${BUZZ:-chroot $H /asteroids/bin/asteroids_vibrate} 350 >/dev/null 2>&1; sleep 1; done; log "buzz $1"; }
partner() { [ -e $SYS/class/typec/port0-partner ]; }

device() {   # <sysfs dir>: one line per device, one per interface
    log "device $(r $1/idVendor):$(r $1/idProduct) class $(r $1/bDeviceClass) speed $(r $1/speed) power $(r $1/bMaxPower) configuration $(r $1/bConfigurationValue)"
    for i in $1:*; do [ -d $i ] || continue
        log "  interface class $(r $i/bInterfaceClass)/$(r $i/bInterfaceSubClass)/$(r $i/bInterfaceProtocol) driver $(basename "$(readlink $i/driver)" 2>/dev/null)"; done
}
sticks() { awk '$5 ~ "/mnt/data/external(_fuse)?/[^/]+$" && $5 !~ "/mtp$" { print $3, $5, $6; }' $MOUNTS | sort -u -k2,2; }
stick() {    # <maj:min> <mount point> <options>, in the background
    t=$(awk -v p="$2" '$5 == p { for (i = 7; i <= NF; i++) if ($i == "-") print $(i + 1) }' $MOUNTS | tail -1)
    case $(readlink $SYS/dev/block/$1 2>/dev/null) in *$CTRL*) b="on the USB port";; *) b="not seen as a USB disk (FUSE?)";; esac
    set -- $1 $2 $3 $(df -k $2 | awk 'END { print $(NF-4), $(NF-2) }')
    log "stick mounted: type $t, $b, size $(($4 / 1000)) MB, free $(($5 / 1000)) MB, options $3"
    [ -e $D/write ] || { log "stick: result ok (mounted, nothing written)"; buzz 1; return; }
    [ $5 -gt 40000 ] || { log "stick: result ok (mounted, too full for the test file)"; buzz 1; return; }
    f=$2/asteroids-usb-test-$(date +%s)
    res=$(timeout 90 sh -c '
        f=$1; mkdir "$f" 2>/dev/null || { echo "no folder can be made"; exit; }
        head -c 20000000 /dev/urandom > "$2/20mb"; a=$(sha256sum < "$2/20mb")
        t0=$(cut -d. -f1 /proc/uptime); cp "$2/20mb" "$f/20mb" && sync || { echo "write failed"; rm -f "$f/20mb"; rmdir "$f"; exit; }
        t1=$(cut -d. -f1 /proc/uptime); echo 1 > /proc/sys/vm/drop_caches; b=$(sha256sum < "$f/20mb"); t2=$(cut -d. -f1 /proc/uptime)
        rm -f "$f/20mb"; rmdir "$f"; sync
        [ "$a" = "$b" ] && echo "ok (20 MB written in $((t1 - t0)) s, read in $((t2 - t1)) s, same checksum, removed)" || echo "CHECKSUM DIFFERS"' _ "$f" $D 2>&1) || res="${res:-hung or gone after 90 s}"
    res=$(echo "$res" | tr '\n' ' '); rm -f $D/20mb; log "stick: result $res"
    case $res in ok*) buzz 1;; *) buzz 3;; esac
}
input() {    # <event>: only counts; ends when the device goes
    n=$(r $SYS/class/input/$1/device/name)
    log "input $1: $n"
    { a=$(dd bs=24 count=20 2>/dev/null | wc -c)      # evdev: one read, at least one event of 24 bytes
      [ $a = 480 ] && { log "input $1: result ok (20 events)"; mkdir $D/buzzed.$1 2>/dev/null && buzz 1; }
      b=$(dd bs=24 2>/dev/null | wc -c); log "input $1: gone, $(((a + b) / 24)) events in all"; } < ${DEV:-/dev}/input/$1
}
sound() {    # <card directory>: what its streams do, once a second while it is there
    c=${1##*/}; log "sound $c: USB $(r $1/usbid), playback $(ls -d $1/pcm*p 2>/dev/null | wc -l), capture $(ls -d $1/pcm*c 2>/dev/null | wc -l)"
    grep -hE "Playback|Capture|Format|Channels|Rates" $1/stream0 2>/dev/null | sort -u | head -12 | while read -r l; do log "  $l"; done
    old=; np=0; nc=0; told=
    while [ -d $1 ]; do
        for p in $1/pcm*; do
            case "$(r $p/sub0/status)" in *RUNNING*) case $p in *p) np=$((np + 1));; *) nc=$((nc + 1));; esac
                new="${p##*/} $(grep -E "^(rate|format|channels)" $p/sub0/hw_params 2>/dev/null | tr '\n' ' ')"
                case "$old" in *"$new"*) ;; *) log "sound $c: running $new"; old="$old|$new";; esac;; esac
        done
        [ $np = 5 ] && [ -z "$told" ] && { told=1; log "sound $c: result ok (5 s of playback)"; buzz 1; }
        sleep 1
    done
    log "sound $c: gone; playback ran $np s, recording $nc s"
}

case $1 in
start)
    [ -e $D/pid ] && [ -d /proc/$(r $D/pid) ] && { echo "already running"; exit 1; }
    mkdir -p $D && rm -rf $D/buzzed.* && rm -f $D/log $D/kernel.log $D/write $D/done $D/20mb
    [ "$2" = write ] && : > $D/write
    cp "$0" $D/accessories.sh
    $G arm 900 >/dev/null || { echo "usbguard doesn't answer"; exit 1; }
    (setsid sh $D/accessories.sh loop </dev/null >/dev/null 2>&1 &); (setsid sh $D/accessories.sh kernel </dev/null >/dev/null 2>&1 &)
    sleep 2; [ -d /proc/$(r $D/pid) ] && echo "recording" || echo "NOT RECORDING" ;;
kernel)
    echo $$ > $D/kpid
    cat $KMSG 2>/dev/null | while read -r l; do
        case $l in *SerialNumber:*|*audit:*|*SUBSYSTEM=*|*DEVICE=*) continue;; esac
        case $l in *usb*|*USB*|*xhci*|*dwc3*|*typec*|*ucsi*|*scsi*|*" sd "*|*hid*|*exfat*|*exFAT*|*FAT-fs*|*snd*) ;; *) continue;; esac
        [ $(stat -c %s $D/kernel.log 2>/dev/null || echo 0) -lt 2000000 ] && echo "$l" >> $D/kernel.log; done ;;
loop)
    echo $$ > $D/pid; old=; host=; seen=" "; armed=$(up); empty=0
    for i in $SYS/class/input/event*; do seen="$seen${i##*/} "; done; for i in $ASOUND/card*; do [ -d $i ] && seen="$seen${i##*/} "; done
    sticks | while read -r m p o; do echo "$p"; done > $D/mounts.before
    log "recorder started, write test: $([ -e $D/write ] && echo yes || echo no)"
    while :; do
        role=$(chosen $SYS/class/typec/port0/data_role); partner && p="attached" || p="empty"
        s="port $p, data $role, power $(chosen $SYS/class/typec/port0/power_role), controller $(r $SYS/bus/platform/devices/a600000.ssusb/mode), accessory mode $(r $SYS/class/typec/port0-partner/accessory_mode)"
        [ "$s" = "$old" ] || { log "$s"; old=$s; }
        if [ $p = attached ] && [ "$role" = host ]; then
            host=1; [ $(($(up) - armed)) -ge 60 ] && { $G arm 600 >/dev/null; armed=$(up); }
        elif [ -n "$host" ] && [ $p = attached ]; then
            case "$($G status)" in *bound=1*state=configured*link=1*) $G confirm >/dev/null; log "a PC is back, debug link up; timer off"; : > $D/done; break;; esac
        fi
        now=" "
        for d in $SYS/bus/usb/devices/*; do n=${d##*/}
            case $n in usb*|*:*|'*') continue;; esac; [ -n "$(r $d/devnum)" ] || continue
            now="$now$n:$(r $d/devnum) "; case "$seen" in *" $n:$(r $d/devnum) "*) ;; *) sleep 1; device $d; seen="$seen$n:$(r $d/devnum) ";; esac; done
        for i in $SYS/class/input/event*; do n=${i##*/}
            [ -e $i ] || continue
            case "$seen" in *" $n "*) ;; *) seen="$seen$n "; case $(readlink $i) in *$CTRL*) (input $n &) ;; esac;; esac; done
        for c in $ASOUND/card[0-9]*; do n=${c##*/}
            [ -e $c/usbid ] || { [ -d $c ] || seen=$(echo "$seen" | sed "s/ $n / /g"); continue; }
            case "$seen" in *" $n "*) ;; *) seen="$seen$n "; (sound $c &) ;; esac; done
        # gone event numbers and cards may come back for another device
        for n in $seen; do case $n in event*) [ -e $SYS/class/input/$n ] || seen=$(echo "$seen" | sed "s/ $n / /g");; card*) [ -d $ASOUND/$n ] || seen=$(echo "$seen" | sed "s/ $n / /g");; esac; done
        sticks > $D/mounts.now
        while read -r m p o; do grep -qxF "$p" $D/mounts.before && continue
            echo "$p" >> $D/mounts.before; (stick $m $p $o &); done < $D/mounts.now
        awk '{ print $2 }' $D/mounts.now > $D/mounts.before      # gone and back counts as new
        sleep 1
    done
    kill -- -$(r $D/kpid) 2>/dev/null; rm -f $D/pid $D/kpid ;;
report) r $D/log; echo "--- kernel"; tail -${2:-60} $D/kernel.log 2>/dev/null ;;
stop) kill $(r $D/pid) 2>/dev/null; kill -- -$(r $D/kpid) 2>/dev/null;       # the reader with its cat; a stick test under way ends by itself
    rm -f $D/pid $D/kpid; $G confirm; echo stopped ;;
esac
