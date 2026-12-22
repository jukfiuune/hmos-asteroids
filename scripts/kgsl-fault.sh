#!/bin/sh
# Names the buffer behind a kgsl "GPU PAGE FAULT" of render_service (gaps L18). In M1's root shell, armed before the
# first Android app is opened after a boot (the fault comes with that app's first frames):
#   sh kgsl-fault.sh on       trace render_service's GPU memory (alloc, import, free), keep its present memory list
#   ... open the app, play ...
#   sh kgsl-fault.sh dump     trace, memory lists and fault lines into /data/local/tmp/kgsl-fault/
#   sh kgsl-fault.sh off      stop tracing
# Then on the laptop, with that folder's files fetched: scripts/kgsl-fault-owner.py <folder>
# Only render_service's buffers are traced: the L18 addresses are another process's (the Android app's; display.md).
T=/sys/kernel/debug/tracing; I=$T/instances/kgslfault; O=/data/local/tmp/kgsl-fault
EV="kgsl_mem_alloc kgsl_mem_map kgsl_mem_free"
RS=$(pidof render_service); [ -n "$RS" ] || { echo "no render_service"; exit 1; }
stop() {
    [ -d $I ] || return
    echo 0 > $I/tracing_on
    for e in $EV; do echo 0 > $I/events/kgsl/$e/enable; echo 0 > $I/events/kgsl/$e/filter; done
    rmdir $I
}
case $1 in
on)
    # The trace clock stays "local", the clock printk stamps the fault lines with.
    stop; rm -rf $O; mkdir -p $O; mkdir $I || exit 1
    echo 16384 > $I/buffer_size_kb
    for e in $EV; do
        echo "tgid == $RS" > $I/events/kgsl/$e/filter && echo 1 > $I/events/kgsl/$e/enable || { stop; exit 1; }
    done
    echo 1 > $I/tracing_on
    cat /sys/kernel/debug/kgsl/proc/$RS/mem > $O/mem-on.txt; echo "$RS" > $O/pid
    echo "armed: render_service $RS, uptime $(cut -d' ' -f1 /proc/uptime)" ;;
dump)
    [ -d $I ] || { echo "not armed"; exit 1; }
    [ "$(cat $O/pid)" = "$RS" ] || echo "WARNING: render_service restarted since arming ($(cat $O/pid) -> $RS)"
    cat $I/trace > $O/trace.txt
    cat $I/per_cpu/cpu*/stats | grep -E '^(overrun|dropped)' > $O/lost.txt
    cat /sys/kernel/debug/kgsl/proc/$RS/mem > $O/mem-dump.txt
    dmesg | grep -A 12 'GPU PAGE FAULT' > $O/faults.txt
    echo "$(grep -vc '^#' $O/trace.txt) events, $(grep -c 'GPU PAGE FAULT' $O/faults.txt) faults" ;;
off) stop; echo off ;;
*) echo "usage: $0 on|dump|off"; exit 2 ;;
esac
