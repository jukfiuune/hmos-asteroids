# bin/busybox: Alpine's static busybox (fetch-sources.sh tools) for M1 and the boot scripts, with its applets as links
# beside it (the scripts run with PATH=/asteroids/bin), from the binary's applet name table ("[\0[[\0acpid\0..."; the
# arm64 binary can't run here to list them).
SRC=""
EXT="$HB/tools/busybox/x/bin/busybox.static"
build() {
    install -D -m 755 $HB/tools/busybox/x/bin/busybox.static $R/bin/busybox
    python3 - $R/bin/busybox <<'PY'
import os, sys
data = open(sys.argv[1], "rb").read()
i = data.index(b"[\0[[\0")
names = data[i:data.index(b"\0\0", i)].split(b"\0")
for n in names:
    os.symlink("busybox", os.path.join(os.path.dirname(sys.argv[1]), n.decode()))
print(len(names), "busybox applets")
PY
}
