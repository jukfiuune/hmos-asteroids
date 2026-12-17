#!/bin/bash
# Stops a boot loop without hands (laptop, phone on USB): retries M1's network shell until it answers (about 10 s into
# every boot) and, once userdata is mounted, creates /data/asteroids/hold, so the next boot waits in M1 for /tmp/m1-go (docs/boot.md, "Boot
# loop"). Then restore an image with write-super.sh, rm /data/asteroids/hold, touch /tmp/m1-go.
cd "$(dirname "$0")/.."
for i in $(seq 1 600); do
    if python3 scripts/m0net.py sh 'grep -q " /data " /proc/mounts && mkdir -p /data/asteroids && touch /data/asteroids/hold && sync && echo HOLD_SET' 3 2>/dev/null | grep -q HOLD_SET; then
        echo "hold set (try $i); the next boot waits in M1"; exit 0
    fi
    sleep 0.5
done
echo "M1 shell never answered"; exit 1
