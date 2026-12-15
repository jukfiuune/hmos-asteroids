#!/bin/bash
# Extracts what build-anco-adreno.sh and build-anco-gapps.sh read from the BRE-AL80 full BASE OTA (the source of the
# anco guest image, build-anco-preset.sh): its vendor partition (for vendor/anco_spec/vendor and its SELinux
# file_contexts) and its anco_hmos partition (the guest's Android system), into $HARMONY_BUILD/fw/bre-al80/{vendor_x,
# anco_x}. The two partitions are carved from the OTA's update.bin (the L2 format build-anco-preset.sh parses) and
# extracted with fsck.erofs.
#
#   extract-bre-al80.sh [update_full_base.zip]     (default: fw/bre-al80/update_full_base.zip; README.md has its URL)
set -e
umask 022
HB=${HARMONY_BUILD:-$HOME/harmony-build}
E=$HB/tools/erofs-utils/bin
W=$HB/fw/bre-al80
ZIP=$(realpath "${1:-$W/update_full_base.zip}")
mkdir -p $W && cd $W
[ -d vendor_x ] && [ -d anco_x ] && exit 0
echo "d1703a5985eccaac8ec1e3a067debb50f0fd23a02ee9d94250c3c2f29ec8e795  $ZIP" | sha256sum -c --quiet
T=$W/extract.tmp
rm -rf $T && mkdir -p $T && cd $T
unzip -p "$ZIP" update.bin > update.bin
python3 -I - <<'PY'
import struct
want = {"vendor", "anco_hmos"}
with open("update.bin", "rb") as f:
    f.seek(178); comp_all = struct.unpack("H", f.read(2))[0]
    f.seek(178 + 2 + comp_all + 16); t = struct.unpack("H", f.read(2))[0]
    if t == 0x08:
        hs = struct.unpack("I", f.read(4))[0]; data = 178 + 2 + comp_all + 16 + 2 + 4 + hs
    else:
        f.read(16); hs = struct.unpack("I", f.read(4))[0]; data = 178 + 2 + comp_all + 16 + 18 + 4 + hs
    OFF = 178 + 2; csz = 0
    for i in range(comp_all // 87):
        if i: data += csz
        f.seek(OFF); name = f.read(87).split(b"\x00")[0].decode().lstrip("/")
        f.seek(OFF + 47); csz = struct.unpack("Q", f.read(8))[0]; OFF += 87
        if name in want:
            with open(name + ".img", "wb") as o:
                f.seek(data); rem = csz
                while rem > 0:
                    b = f.read(min(rem, 1 << 20))
                    if not b: break
                    o.write(b); rem -= len(b)
            print("carved %s.img %d bytes" % (name, csz))
PY
rm update.bin
# The partitions as the last build had them (carved and hashed 2026-11-16).
sha256sum -c --quiet <<'SUMS'
8878bf166100266e793664123ccbec95c9acafacd5b10a4f12e7f06e64afec25  vendor.img
b9e62a5e57b6c195b2c28e00334fc0a95b329192131b19769dc94e47410837bb  anco_hmos.img
SUMS
for p in vendor:vendor_x anco_hmos:anco_x; do
    $E/fsck.erofs --no-preserve --extract=${p#*:} ${p%%:*}.img >/dev/null
    chmod -R u+rwX ${p#*:}
done
rm -rf $W/vendor_x $W/anco_x && mv vendor_x anco_x $W/
cd $W && rm -rf $T
du -sh vendor_x anco_x
