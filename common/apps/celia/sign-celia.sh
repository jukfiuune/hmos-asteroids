#!/bin/bash
# Celia Keyboard (com.huawei.hmos.inputmethod) with Bulgarian added (patch-celia.py), all four of its packages signed
# with our developer identity as a system app (sign-hap.sh, SYSTEM_APP=1): the main HAP, previewscanHap, clipboardHap
# and the skin HSP. A bundle's modules must share one signature, so the three untouched ones are re-signed too. Their
# contents stay byte for byte; only the main HAP's language files change. Output:
# $HARMONY_BUILD/apps/celia/CeliaKeyboard/ (stage-celia.sh). The signatures are ECDSA, so the bytes differ per run.
# BMS won't install these over the preinstalled Celia (docs/apps.md, "Celia Keyboard languages").
#   sign-celia.sh
set -e
HB=${HARMONY_BUILD:-$HOME/harmony-build}
HERE=$(cd "$(dirname "$0")" && pwd)
SRC=$HB/donor/pura70proplus-7.0.0.107/x/system/system/app/CeliaKeyboard
OUT=$HB/apps/celia/CeliaKeyboard
W=$HB/apps/celia/work
mkdir -p $OUT $W
python3 -I $HERE/patch-celia.py $SRC/CeliaKeyboard.hap $W/CeliaKeyboard.hap
cp $SRC/previewscanHap.hap $SRC/clipboardHap-default-release-signed.hap $SRC/skin-default-release-signed.hsp $W/
for f in CeliaKeyboard.hap previewscanHap.hap clipboardHap-default-release-signed.hap skin-default-release-signed.hsp; do
    SYSTEM_APP=1 bash $HERE/../../signing/sign-hap.sh $W/$f $OUT/$f
done
rm -rf $W
(cd $OUT && sha256sum *.hap *.hsp)
