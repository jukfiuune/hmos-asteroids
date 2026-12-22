#!/bin/sh
# Container video check (gaps L22, L23; part of overlay acceptance since 2026-12-21). Put a video from an Android app
# on screen first (a Reel, a trailer; the user's own app: view only, never sign in or clear data), then run it in M1's
# root shell:
#   ./port put scripts/anco-video-check.sh /data/local/tmp/anco-video-check.sh && ./port sh 'sh /data/local/tmp/anco-video-check.sh' 60
# A video that does not show: give a longer time and open it only after "sampling", so the codec's selection and the
# first buffers are in the sample:  ./port sh 'sh /data/local/tmp/anco-video-check.sh 40' 80
# For 10 s (or $1) it reports the codecs the guest's log names and the codec warnings, the broker's buffer conversions
# (uprobe on convert_buffer_handle in our libgralloc_priv, with the QTI format and the result: each guest buffer is
# converted once, so a playing video shows a few at its start and then none; VP9 in hardware goes on, media.md), the frames refreshed into the video copies
# (successful anco_refresh_copy returns), the guest's surface-delegator dequeue and audio-socket failures, the
# unsupported-format markers, and render_service's planes. A playing video: about its frame rate in refreshes, no
# dequeue failures, no markers. Reading a failure:
#   no codec named, or codec errors               the guest never decoded: not a buffer format
#   conversions with ret=-1, a marker             a format or layout the converter refuses
#   codec running, no video conversion or refresh  the video does not reach the broker as YUV (e.g. the app draws it
#                                                 into its own RGB window), or the player stalled: compare planes
#   refreshes at the frame rate, nothing seen     past the converter: render_service or the planes
SECS=${1:-10}
case $SECS in ''|0|*[!0-9]*) echo "usage: $0 [seconds]"; exit 2 ;; esac
G=$(pgrep -f '^/system/bin/init second_stage' | head -1)
[ -n "$G" ] || { echo "no container"; exit 1; }
E="nsenter -t $G -m -u -i -n -p --"
P=$(pidof anco_service_broker); [ -n "$P" ] || { echo "no anco_service_broker"; exit 1; }
L=/proc/$P/root/vendor/lib64/passthrough/libgralloc_priv.z.so
# File offsets = symbol value minus executable LOAD segment (vaddr - file offset). Keyed on the .text bytes (offset and
# size from readelf -SW): the whole file's hash changes with every edited comment, through the debug line numbers.
# For a different build supply both offsets from readelf -Ws and -lW.
T=/sys/kernel/debug/tracing; I=$T/instances/avc; LOG=/data/local/tmp/avc-guest.log
off=$AVC_OFFSET; refresh=$AVC_REFRESH
text() { dd if=$L bs=4 skip=$(($1 / 4)) count=$(($2 / 4)) 2>/dev/null | sha256sum | cut -c1-8; }
if [ "$(text 0x1344 0x15f0)" = b863044f ]; then off=0x147c; refresh=0x1f14          # YV12 only (to 02192bda)
elif [ "$(text 0x1404 0x1864)" = 02087b46 ]; then off=0x153c; refresh=0x21ac; fi    # with the decoder's NV12 and P010
[ -n "$off" ] && [ -n "$refresh" ] || { echo "libgralloc_priv changed: set AVC_OFFSET and AVC_REFRESH"; exit 1; }
mkdir $I || exit 1
cleanup() {
    for e in avc_in avc_out avc_refresh; do
        [ -e $I/events/uprobes/$e/enable ] || continue
        echo 0 > $I/events/uprobes/$e/enable
        echo "-:$e" >> $T/uprobe_events
    done
    rmdir $I
    rm -f $LOG
}
trap cleanup EXIT
echo "p:avc_in $L:$off fmt=+44(%x0):x32 w=+36(%x0):s32 h=+40(%x0):s32 pitch=+28(%x0):s32 rows=+32(%x0):s32 usage=+64(%x0):x64" >> $T/uprobe_events
echo "r:avc_out $L:$off ret=\$retval:s32" >> $T/uprobe_events
echo "r:avc_refresh $L:$refresh ok=\$retval:s32" >> $T/uprobe_events
for e in avc_in avc_out avc_refresh; do echo 1 > $I/events/uprobes/$e/enable || exit 1; done
echo 1 > $I/tracing_on
# timeout runs inside the guest: killing nsenter from here would leave logcat behind.
$E /system/bin/timeout "$SECS" /system/bin/logcat -v threadtime -T 1 > $LOG 2>/dev/null &
echo "sampling $SECS s from uptime $(cut -d' ' -f1 /proc/uptime)"
sleep "$SECS"; echo 0 > $I/tracing_on; wait
[ -s $LOG ] || echo "WARNING: no guest log in the sample: the codec and guest counts below are blind"
C='CodecTracker|CCodec|ACodec|MediaCodec|Codec2|C2Soft|OMX|hisi|SurfaceDelegator|dav1d|libgav1|vpx'
echo "== codecs named by the guest (lines)"
grep -oE '(c2|OMX)\.[A-Za-z0-9]+\.[A-Za-z0-9.-]+' $LOG | sort | uniq -c | sort -rn | head -12
echo "== codec warnings and errors"
grep -E '^[0-9-]+ +[0-9:.]+ +[0-9]+ +[0-9]+ [WEF] ' $LOG | grep -E "$C" | cut -c32-230 | sort | uniq -c | sort -rn | head -20
frames=$(grep -c "avc_refresh:.*ok=1" $I/trace)
echo "== conversions in $SECS s (HAL format; 0x32315659 YV12: software codec; 0x7fa30c04 NV12, 0x36 P010: hardware)"
grep -o 'avc_in.*' $I/trace | sed 's/^avc_in: ([^)]*) *//' | sort | uniq -c | sort -rn | head -12
echo "== results"
grep -o 'ret=-\?[0-9]*' $I/trace | sort | uniq -c

echo "== video copies: $(( frames / SECS )) frames refreshed a second"
echo "== unsupported formats (markers outlive reboots: check the date)"
for m in /data/asteroids/anco-video/unsupported-*; do [ -e "$m" ] && echo "$(date -r "$m" '+%F %T') $(cat "$m")"; done
echo "== guest, this sample"
echo "delegator dequeue failures: $(grep -c 'dequeueBuffer failed' $LOG)"
echo "audio socket failures:      $(grep -c 'connect_to_out_stream connection is NULL' $LOG)"
echo "== planes"
for p in 86 117 121 125; do printf '%s:%s ' $p "$(grep -A12 "plane\[$p\]" /sys/kernel/debug/dri/0/state | grep -m1 -o 'fb=[0-9]*')"; done; echo
