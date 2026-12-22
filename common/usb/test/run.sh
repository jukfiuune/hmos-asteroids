#!/bin/bash
# Tests usbguard and the MTP transport on the phone's own kernel source (USB gadget, FunctionFS, configfs) in QEMU,
# with dummy_hcd standing in for the cable: no phone needed. Groups of scenarios run at the same time, one machine each.
#   common/usb/test/run.sh <Image.gz> <dir with usbguard, mtpdev, mtphost, audiotest> [group...]
# The image: build-kernel.sh next to this file.
set -e
here=$(cd "$(dirname "$0")" && pwd)
HB=${HARMONY_BUILD:-$HOME/harmony-build}
IMG=$1 BIN=$2; shift 2
LIMIT=${LIMIT:-100}      # seconds per machine
[ $# -gt 0 ] || set -- strings,ptp,unbound audio sizes put hostrole hostsame stage locked,speed hdideath,workerdeath guarddeath noenum unplug deadman reboot hupearly
T=$(mktemp -d ${TMPDIR:-/tmp}/usbtest.XXXX); trap 'rm -rf $T' EXIT
mkdir -p $T/root/{bin,proc,sys,dev,tmp,run}
cp $HB/tools/busybox/x/bin/busybox.static $T/root/bin/busybox
cp $BIN/usbguard $BIN/mtpdev $BIN/mtphost $BIN/audiotest $T/root/bin/
install -m 755 $here/init.sh $T/root/init
mkdir $T/root/stage; for s in start hold holdk kill; do $here/../../../scripts/usb-stage.sh print $s > $T/root/stage/$s; done
(cd $T/root && find . | cpio -o -H newc --quiet | gzip > $T/initrd.gz)
gzip -dc $IMG > $T/Image
for g; do
    while [ $(jobs -rp | wc -l) -ge ${JOBS:-4} ]; do sleep 1; done
    # A USB sound card for the audio scenario; what it is played ends in a WAV file, checked below.
    card=; [ $g = audio ] && card="-audiodev wav,id=a,path=$T/audio.wav -device qemu-xhci -device usb-audio,audiodev=a"
    timeout $LIMIT qemu-system-aarch64 -M virt,gic-version=3 -cpu cortex-a76 -smp 2 -m ${MEM:-512} -nographic -no-reboot -kernel $T/Image \
        -initrd $T/initrd.gz $card -append "console=ttyAMA0 panic=-1 quiet dummy_hcd.num=3 t=$g" > $T/$g.log 2>&1 &
done
wait
rc=0
for g; do
    echo "#### $g"
    tr -d '\r' < $T/$g.log | if [ -n "$VERBOSE" ]; then cat; else grep -E '^(PASS|FAIL|==|20 MB)'; fi
    # The reboot scenario ends in the reboot itself (-no-reboot: QEMU exits); the others must get to the end.
    if grep -q '^PASS-IF-REBOOTS' $T/$g.log; then ! grep -q 'no reboot without' $T/$g.log && grep -q 'reboot: Restarting system' $T/$g.log && echo "PASS: rebooted, unconfirmed" || { echo "FAIL: no reboot"; rc=1; }
    elif ! grep -q '^== DONE' $T/$g.log; then echo "FAIL: $g did not finish"; rc=1; fi
    if grep -q '^FAIL' $T/$g.log; then rc=1; fi
    if [ $g = audio ]; then python3 -I $here/tone.py $T/audio.wav || rc=1; fi
done
[ $rc = 0 ] && echo "ALL PASSED" || echo "FAILURES"
exit $rc
