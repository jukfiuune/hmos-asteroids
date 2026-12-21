#!/bin/sh
# Container video check (gaps L22, L23; part of overlay acceptance since 2026-12-21). Put a video from an Android app
# on screen first (a Reel, a trailer; the user's own app: view only, never sign in or clear data), then run it in M1's
# root shell:
#   ./port put scripts/anco-video-check.sh /data/local/tmp/anco-video-check.sh && ./port sh 'sh /data/local/tmp/anco-video-check.sh' 60
# For 10 s it counts the broker's buffer conversions (uprobe on convert_buffer_handle in our libgralloc_priv, with the
# QTI format and the result), the guest's surface-delegator dequeue failures and its audio-socket failures, and reads
# render_service's planes. A playing video shows as conversions with result 0 and no dequeue failures.
G=$(pgrep -f '^/system/bin/init second_stage' | head -1)
[ -n "$G" ] || { echo "no container"; exit 1; }
E="nsenter -t $G -m -u -i -n -p --"
P=$(pidof anco_service_broker); [ -n "$P" ] || { echo "no anco_service_broker"; exit 1; }
L=/proc/$P/root/vendor/lib64/passthrough/libgralloc_priv.z.so
# File offset of convert_buffer_handle in libgralloc_priv 87fc5e61 (readelf: address 0x1bec, text segment address -
# offset 0x1000). Another build of the library needs AVC_OFFSET from readelf on the PC.
T=/sys/kernel/debug/tracing; I=$T/instances/avc
off=$AVC_OFFSET
if [ -z "$off" ]; then
    case "$(sha256sum $L | cut -c1-8)" in 87fc5e61) off=0xbec ;; *) echo "libgralloc_priv changed: set AVC_OFFSET"; exit 1 ;; esac
fi
mkdir -p $I
echo "p:avc_in $L:$off fmt=+44(%x0):s32 w=+28(%x0):s32 h=+32(%x0):s32" >> $T/uprobe_events
echo "r:avc_out $L:$off ret=\$retval:s32" >> $T/uprobe_events
echo 1 > $I/events/uprobes/avc_in/enable; echo 1 > $I/events/uprobes/avc_out/enable
$E /system/bin/logcat -c
echo 1 > $I/tracing_on; sleep 10; echo 0 > $I/tracing_on
echo "== conversions in 10 s (format as fourcc/HAL number, size)"
grep -o 'avc_in.*' $I/trace | sed 's/^avc_in: ([^)]*) *//' | sort | uniq -c | sort -rn | head -6
echo "== results"
grep -o 'ret=-\?[0-9]*' $I/trace | sort | uniq -c
for e in avc_in avc_out; do echo 0 > $I/events/uprobes/$e/enable; echo "-:$e" >> $T/uprobe_events; done; rmdir $I
echo "== guest"
echo "delegator dequeue failures: $($E /system/bin/logcat -d 2>/dev/null | grep -c 'dequeueBuffer failed')"
echo "audio socket failures:      $($E /system/bin/logcat -d 2>/dev/null | grep -c 'connect_to_out_stream connection is NULL')"
echo "== planes"
for p in 86 117 121 125; do printf '%s:%s ' $p "$(grep -A12 "plane\[$p\]" /sys/kernel/debug/dri/0/state | grep -m1 -o 'fb=[0-9]*')"; done; echo
