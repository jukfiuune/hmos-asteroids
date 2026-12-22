#!/asteroids/bin/busybox sh
# The browser's full-screen crash (gaps L25) on the phone, from M1's shell; needs the phone unlocked and its screen on.
# A local page (fullscreen.html) is taken in and out of full screen by taps; every round trip makes 3 swapchains, counted
# from kgsl's trace (5 images of over 1 MB each). Before the fix the browser died after about 186. No screenshots; only
# this page's own reports and the kernel's GPU page faults are logged, and nothing is tapped unless the page has just
# reported from the front.
#   swapchains.sh start            the page's server (127.0.0.1:8099) and the trace; opens the page in the browser
#   swapchains.sh run <count>      taps until <count> swapchains, in the background; writes /run/l25/result
# The result also counts the browser's GPU page faults (gaps L26: a window image unmapped while the GPU drew into it; must be
# 0) and the images the kernel freed late because the GPU was still busy (kgsl_mem_timestamp_free; with the fixed Turnip it
# must not be 0, or the test never met the case; before it, always 0).
#   swapchains.sh stop             ends both and removes /run/l25 and the trace (the browser tab stays, for the user to close)
# Needs in /run/l25: this file, fullscreen.html, tok (scripts/phone-tools).
# For L26 put fullscreen-heavy.html there as fullscreen.html: it keeps the GPU busy for some milliseconds a frame. The light page
# can't tell a good driver from a bad one by its faults (0 in 940 swapchains with the old one); the heavy page faulted in 9 bursts in 632.
export PATH=/asteroids/bin
D=/run/l25; I=/sys/kernel/debug/tracing/instances/l25; B=com.huawei.hmos.browser
crashes() { ls /hmos-root/data/log/faultlog/faultlogger/ 2>/dev/null | grep "^cppcrash-$B"; }
# The process that maps the page's buffers, and how many it mapped.
count() {
    awk '/kgsl_mem_map:/ { delete v; for (i = 1; i <= NF; i++) { split($i, a, "="); v[a[1]] = a[2] }
        if (v["type"] == "ion" && v["size"] > 1000000) n[v["tgid"]]++ }
        END { for (p in n) print p, n[p] }' $I/trace | while read p n; do
        case "$(tr '\0' ' ' < /proc/$p/cmdline 2>/dev/null)" in $B*) echo "$p $((n / 5))";; esac; done | sort -k2 -n | tail -1
}
faults() {  # GPU page faults since the start: the browser's, everyone else's
    awk -F'[,;]' -v t0="$(cat $D/t0)" '$3 + 0 > t0 + 0 && /GPU PAGE FAULT/ { if (/hmos.browser/) b++; else o++ }
        END { print "browser page faults " b + 0 ", others " o + 0 }' $D/kernel.log; }
late() {    # the event names no process: its buffer is found again among those process $1 mapped
    awk -v p="$1" '/kgsl_mem_(map|timestamp_free):/ { delete v; for (i = 1; i <= NF; i++) { split($i, a, "="); v[a[1]] = a[2] }
        k = v["gpuaddr"] " " v["id"] " " v["size"]
        if (/kgsl_mem_map:/) { if (v["tgid"] == p) m[k] = 1 } else if (k in m) { n++; delete m[k] } }
        END { print n + 0 }' $I/trace; }
fresh() {   # the page reported from the front within 7 s
    [ -f $D/page.log ] && [ $(($(date +%s) - $(stat -c %Y $D/page.log))) -le 7 ] && ! tail -1 $D/page.log | grep -q "k=hidden"
}
case $1 in
serve)  # one HTTP request (nc -e): the page, or a report line into the log
    read -r m u v
    while read -r h; do h=$(printf %s "$h" | tr -d '\r'); [ -z "$h" ] && break; done
    case $u in
    /r\?*) echo "$(date +%T) $u" >> $D/page.log; printf 'HTTP/1.0 204 No Content\r\n\r\n' ;;
    /) printf 'HTTP/1.0 200 OK\r\nContent-Type: text/html\r\nContent-Length: %s\r\n\r\n' $(wc -c < $D/fullscreen.html); cat $D/fullscreen.html ;;
    *) printf 'HTTP/1.0 404 Not Found\r\nContent-Length: 0\r\n\r\n' ;;
    esac ;;
start)
    chmod 755 $D/*; rm -f $D/page.log $D/result; crashes > $D/crashes.before
    mkdir -p $I && echo 16384 > $I/buffer_size_kb
    for e in kgsl_mem_alloc kgsl_mem_map kgsl_mem_free kgsl_mem_timestamp_free; do echo 1 > $I/events/kgsl/$e/enable; done
    awk '{ printf "%.0f", $1 * 1000000 }' /proc/uptime > $D/t0; : > $D/kernel.log
    (setsid $D/swapchains.sh kernel </dev/null >/dev/null 2>&1 &)
    (setsid nc -lk -s 127.0.0.1 -p 8099 -e $D/serve </dev/null >/dev/null 2>&1 &)
    printf '#!/asteroids/bin/busybox sh\nexec /asteroids/bin/busybox sh %s/swapchains.sh serve\n' $D > $D/serve; chmod 755 $D/serve
    mkdir -p /hmos-root/data/local/tmp/l25 && cp $D/tok /hmos-root/data/local/tmp/l25/tok && chmod 755 /hmos-root/data/local/tmp/l25/tok
    chroot /hmos-root /data/local/tmp/l25/tok 671477505 3351 3351 - /system/bin/aa start -A ohos.want.action.viewData -U http://127.0.0.1:8099/ -b $B
    i=0; while [ $i -lt 15 ] && ! fresh; do sleep 1; i=$((i + 1)); done
    fresh && echo "page in front" || { echo "PAGE NOT SEEN (phone unlocked, screen on?)"; exit 1; } ;;
kernel) # keeps the fault lines: the kernel's own buffer wraps within minutes
    cat /dev/kmsg | while read -r l; do case $l in *"GPU PAGE FAULT"*|*"already freed by"*) echo "$l" >> $D/kernel.log;; esac; done ;;
run)
    (setsid $0 loop $2 </dev/null >/dev/null 2>&1 &) ;;
loop)
    want=$2; n=0; pid=; why=; sc=0
    while [ -z "$why" ]; do
        [ -n "$pid" ] && [ ! -d /proc/$pid ] && { why="BROWSER $pid DIED"; break; }
        fresh || { why="stopped: the page isn't in front any more"; break; }
        /asteroids/bin/tap 540 1400 2>/dev/null; n=$((n + 1)); usleep 700000
        [ $((n % 20)) = 0 ] || continue
        set -- $(count)
        [ -z "$pid" ] && pid=$1
        [ -n "$1" ] && [ "$1" = "$pid" ] && sc=$2
        echo "taps $n, swapchains $sc, browser $pid, freed late $(late $pid), $(faults)" > $D/progress
        [ $sc -ge $want ] && why="done"
        [ $n -ge 900 ] && why="stopped: too many taps"
    done
    crashes | grep -vxF -f $D/crashes.before > $D/crashes.new
    echo "$why: taps $n, swapchains $sc, freed late $(late $pid), $(faults), new crash reports $(grep -c . $D/crashes.new)" > $D/result ;;
result) cat $D/result 2>/dev/null || cat $D/progress 2>/dev/null || echo running ;;
libs)   # the GPU libraries the browser and render_service really run on
    for p in $(pidof $B) $(pidof render_service); do
        grep -oE "/[^ ]*(vulkan.hvgr_v200|libgallium-25.0.1|libEGL_impl)\.so" /proc/$p/maps | sort -u | while read f; do echo "$p $(sha256sum < /proc/$p/root$f | cut -c1-16) $f"; done; done | sort -u -k2 ;;
stop)
    for p in $(pgrep -f "l25/swapchains.sh loop"); do kill $p; done; pkill -f "l25/swapchains.sh kernel"; pkill -f "cat /dev/kmsg"; pkill -f "nc -lk -s 127.0.0.1 -p 8099"
    [ -d $I ] && { for e in kgsl_mem_alloc kgsl_mem_map kgsl_mem_free kgsl_mem_timestamp_free; do echo 0 > $I/events/kgsl/$e/enable; done; rmdir $I; }
    rm -rf $D /hmos-root/data/local/tmp/l25; echo stopped ;;
esac
