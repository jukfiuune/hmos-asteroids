#!/bin/bash
# Runtime A/B of render_service-side libraries without a deploy: bind a file over its path in HarmonyOS's root (M1's
# root is shared, so composer_host and render_service see it), or remove such binds, then restart render_service
# (graphic.cfg's restart job also resets foundation, allocator_host and composer_host: a UI restart to the lock
# screen), wake, unlock with a swipe (no PIN) and check that frames are presented. A reboot drops every bind.
#   scripts/gfx-rs-restart.sh bind <local file> <path on HarmonyOS, e.g. /vendor/lib64/x.so>
#   scripts/gfx-rs-restart.sh unbind <path on HarmonyOS>
#   scripts/gfx-rs-restart.sh restart
set -e
cd "$(dirname "$0")/.."
S="python3 scripts/m0net.py"
case $1 in
bind)    n=/data/asteroids/bind-$(basename "$3")
         $S put "$2" $n >/dev/null
         $S sh "chmod 755 $n; f=/hmos-root$3; for i in 1 2 3; do grep -q \" \$f \" /proc/mounts && umount \$f; done; mount --bind $n \$f; sha256sum \$f | cut -c1-16" 20 ;;
unbind)  $S sh "f=/hmos-root$2; for i in 1 2 3; do grep -q \" \$f \" /proc/mounts && umount \$f; done; sha256sum \$f | cut -c1-16" 20 ;;
restart) ;;
*) echo "usage: $0 bind <file> <path> | unbind <path> | restart" >&2; exit 2 ;;
esac
$S sh 'kill -9 $(pidof render_service); sleep 14; echo "render_service $(pidof render_service) composer_host $(pidof composer_host)"' 30
./port hsh 'power-shell wakeup; power-shell timeout -o 600000' >/dev/null
sleep 2
$S sh '/asteroids/bin/tap swipe 540 2300 540 900 200; sleep 3' 20 >/dev/null
./port hsh 'hidumper -s RenderService -a "composer fpsClear" | grep -c cleared; sleep 2; echo frames in 2 s: $(hidumper -s RenderService -a "composer fps" | grep -c "^[0-9]\{10,\}")'
