#!/bin/bash
# Static aarch64 helpers for tests on the phone (OpenHarmony SDK clang and sysroot under $HARMONY_BUILD/ohos/sdk), put to
# /data/local/tmp when needed and removed afterwards; never part of an image.
#   xa:  a path's xattrs as one line; set one; make one path's set exactly another's (docs-backup.sh uses it)
#   tok: run a command with a given access token, uid, gid and groups (root only), e.g. aa and uinput under a native
#        token that may start abilities and inject input, or a file read as an app with its token (DEC tests)
#   dmabuf-ledger: who holds each display dma-buf, by inode (scripts/anco-mem-compare.py; gaps L6, L22)
#   wifi-roam-test: asks the Wi-Fi firmware to roam within the connected network; listens for EAPOL-Key frames
#        (docs/wifi.md, "Roaming")
# docs-backup.sh: save / restore / verify a tree with owners, modes, xattrs and a manifest (stage 2 and 3 backups;
# the 2026-12-18 copy of user 100's hmdfs trees and its own copy of this script and xa are in /data/asteroids/backup).
set -e
. "$(dirname "$0")/../../build/env.sh"
SDK=$HB/ohos/sdk/native
for t in xa tok dmabuf-ledger wifi-roam-test; do
    $SDK/llvm/bin/clang --target=aarch64-linux-ohos --sysroot=$SDK/sysroot -static -O2 \
        -o $WORK/phone-tools/$t "$(dirname "$0")/$t.c" 2>/dev/null || { mkdir -p $WORK/phone-tools; \
        $SDK/llvm/bin/clang --target=aarch64-linux-ohos --sysroot=$SDK/sysroot -static -O2 -o $WORK/phone-tools/$t "$(dirname "$0")/$t.c"; }
    echo $WORK/phone-tools/$t
done
