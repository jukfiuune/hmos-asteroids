#!/bin/bash
# Brings the Android container (anco) back to its staged state on the phone, from the laptop, e.g. after a userdata
# wipe (docs/gaps.md Q1): the one entry point for what the hand steps in common/apps/ put on /data.
#   port anco-stage [--dry-run] [--no-reboot]
# Steps, each logged, each skipped when already in place (so a rerun only finishes what is missing):
#   1. sources on the build machine: the preset package, the gapps tar, the signed DroiTong HAP. A missing one is
#      refused with where it comes from; nothing is built or downloaded here (the build scripts that make them name
#      their own sources, README.md lists them)
#   2. common/apps/stage-anco.sh        preset package, anco_hmos.part, rvt.img on /data/asteroids/anco
#   3. common/apps/stage-anco-gapps.sh  Google Play's trees on /data/asteroids/anco/gapps, labelled
#   4. common/apps/stage-droitong.sh    DroiTong installed (asteroids_bundle)
#   5. the build identity (gaps Q8): nothing to stage, it is in asteroids.img (device/<dev>/boot/anco-identity); only
#      looked at, and the off-switch /data/asteroids/no-anco-identity reported if set
#   6. one reboot when 2 or 3 changed something or the container was not prepared this boot, then the guest's
#      boot_completed (up to 4 min)
#   7. checks: scripts/anco-check.sh and health.sh's anco lines
# --dry-run: only the comparisons (each stage script's --check), the phone's state and the checks; stages nothing, no
# reboot (the checks still copy anco-check.sh to /data/local/tmp).
# Not done: accepting DroiTong's agreement once after a wipe (the user's decision; the container starts after it).
# Not restored: anything inside the container (the Google account and its sign-in, apps installed from the Play Store
# and every Android app's data, Android settings), DroiTong's own settings, and anything outside anco. The Google
# sign-in stays the user's. Log: out/anco-stage-<time>.log.
set -e
cd "$(dirname "$0")/.."
DRY=; REBOOT=1
for a in "$@"; do case $a in --dry-run) DRY=1 ;; --no-reboot) REBOOT= ;; *) echo "usage: port anco-stage [--dry-run] [--no-reboot]" >&2; exit 2 ;; esac; done
. scripts/conf.sh
mkdir -p out
LOG=out/anco-stage-$(date +%Y%m%d-%H%M%S).log
exec > >(tee -a "$LOG") 2>&1
# The stage scripts copy their sources into a temporary directory (the preset image is 1.2 GB): not /tmp.
export TMPDIR=$HOME/.cache/hmos-anco-stage
mkdir -p "$TMPDIR"
step() { echo "$(date +%T) anco-stage: $*"; }
refuse() { step "REFUSED: $*"; exit 2; }
step "start${DRY:+ (dry run: nothing is staged)}; build machine $BUILD_HOST:$BUILD_ROOT; log $LOG"

# 1. Sources.
need() { pc "test -s '$1'" || refuse "$1 is missing on the build machine. It comes from $2"; step "source ok: $1"; }
for f in anco_hmos.img config.zip compatible_version_in.json rvt.img SHA256SUMS; do
    need fw/bre-al80/anco-preset/$f "common/apps/build-anco-preset.sh, run on the build machine (it carves the package \
from Huawei's BRE-AL80 full base OTA, whose URL and SHA-256 are in that script and README.md)"
done
need fw/anco-gapps/anco-gapps.tar "common/apps/build-anco-gapps.sh, run on the build machine (from \
MindTheGapps-16.0.0-arm64-20261023_034858.zip in fw/gapps/dl/, README.md)"
need apps/droitong-signed.hap "common/apps/sign-droitong.sh <decrypted DroiTong HAP>, run on the build machine; the \
HAP is supplied by hand (README.md), it cannot be downloaded"

# The phone: reachable, HarmonyOS up (DroiTong goes in through HarmonyOS's bundle manager, and the gapps labels are
# read in its root).
up=$(./port sh 'echo up' 20 2>/dev/null | tr -d '\r\n') || true
[ "$up" = up ] || refuse "the phone does not answer ./port sh (USB link, M1 shell)"
bc=$(./port sh 'chroot /hmos-root /system/bin/param get bootevent.boot.completed 2>/dev/null' 20 | tr -d ' \r\n')
[ "$bc" = true ] || refuse "HarmonyOS has not completed its boot (bootevent.boot.completed: ${bc:-unset}); stage from the running desktop"
step "phone ok: HarmonyOS boot completed"

# 2-4. Each stage script: in place -> skipped; else run (or, dry, report).
changed=
stage() {  # name script
    local rc=0
    step "$1: comparing (common/apps/$2 --check)"
    common/apps/$2 --check || rc=$?
    case $rc in
        0) step "$1: in place, skipped" ;;
        3) if [ -n "$DRY" ]; then step "$1: would run common/apps/$2"; else
               step "$1: running common/apps/$2"
               common/apps/$2 || refuse "$1: common/apps/$2 failed (rerun to resume; its output is above)"
               step "$1: done"
           fi
           [ "$1" = droitong ] || changed="$changed $1" ;;
        *) refuse "$1: the comparison itself failed (exit $rc; output above)" ;;
    esac
}
stage "preset" stage-anco.sh
stage "gapps" stage-anco-gapps.sh
stage "droitong" stage-droitong.sh

# 5. Identity.
id=$(./port sh 'f=/asteroids/boot/anco-identity/identity.prop; [ -f $f ] && sed -n "s/^ro\.build\.fingerprint=//p" $f
    [ -e /data/asteroids/no-anco-identity ] && echo OFF' 20 | tr -d '\r')
case "$id" in
    *OFF*) step "identity: in the image, but switched off by /data/asteroids/no-anco-identity (left as found)" ;;
    "") step "identity: none in this image (no /asteroids/boot/anco-identity/identity.prop): the guest keeps the preset's" ;;
    *) step "identity: in the image, nothing to stage ($id)" ;;
esac

# 6. Reboot when the container has to install what was staged.
prepared=$(./port sh 'grep -c "anco: container prepared" /data/local/tmp/asteroids-boot.log 2>/dev/null' 20 | tr -d '\r\n')
[ "${prepared:-0}" -gt 0 ] || changed="$changed container-not-prepared-this-boot"
if [ -z "$changed" ]; then step "reboot: not needed"
elif [ -n "$DRY" ]; then step "reboot: would reboot (because:$changed)"
elif [ -z "$REBOOT" ]; then step "reboot: needed (because:$changed) but --no-reboot; the checks below show the old boot"
else
    step "reboot: rebooting (because:$changed)"
    ./port reboot
    i=0
    while [ $i -lt 48 ]; do
        g=$(./port sh 'G=$(pgrep -f "^/system/bin/init second_stage" | head -1); [ -n "$G" ] &&
            nsenter -t $G -m -u -i -n -p -- /system/bin/getprop sys.boot_completed' 20 2>/dev/null | tr -d '\r\n') || true
        [ "$g" = 1 ] && break
        sleep 5; i=$((i + 1))
    done
    [ "$g" = 1 ] && step "reboot: guest boot_completed after ~$((i * 5)) s" || step "reboot: guest not booted after 4 min. \
After a wipe the container starts only once DroiTong's agreement is accepted on the phone (the user's decision, not done \
here): open DroiTong, accept, then ./port anco-stage again for the checks"
fi

# 7. Checks.
step "checks: scripts/anco-check.sh"
./port put scripts/anco-check.sh /data/local/tmp/anco-check.sh | tail -1
./port sh 'sh /data/local/tmp/anco-check.sh' 180 | tee "$TMPDIR/anco-check.txt"
step "checks: health.sh, anco lines"
scripts/health.sh 2>&1 | grep -iE "anco|android container" | tee "$TMPDIR/health-anco.txt" || true
bad=$(grep -c '^ *!' "$TMPDIR/health-anco.txt" || true)
if grep -q "anco staged" "$TMPDIR/health-anco.txt"; then step "end: health anco lines with \"!\": ${bad:-0}${DRY:+ (dry run)}"
else step "end: health.sh printed no \"anco staged\" line (health.sh itself failed: run it alone); anco-check above${DRY:+ (dry run)}"; fi
[ -n "$DRY" ] || ./port sh "echo \"\$(date '+%m-%d %T') anco-stage: staged:${changed:- nothing}\" >> /data/local/tmp/asteroids-anco-stage.log" 20 > /dev/null
