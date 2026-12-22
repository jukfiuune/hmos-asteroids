#!/bin/bash
# The stock Email app (com.huawei.hmos.email) with Gmail and four other domains allowed (patch-email.py), both of its
# packages signed with our developer identity as a system app (sign-hap.sh, SYSTEM_APP=1), like Celia Keyboard's
# (../celia/sign-celia.sh): a bundle's modules must share one signature. Every entry of the signed packages is compared
# with the donor's; only MailSuffix.json may differ. Output: $HARMONY_BUILD/apps/email/<build>/ (stage-email.sh), never
# over an existing build. The signatures are ECDSA, so the bytes differ per run. Not for installing:
# install_list_capability.json pins the app to Huawei's signature.
#   sign-email.sh [build]      default domains5 ("AppEmail" is the first build, 2026-12-22, Gmail only)
set -e
BUILD=${1:-domains5}
HB=${HARMONY_BUILD:-$HOME/harmony-build}
HERE=$(cd "$(dirname "$0")" && pwd)
SRC=$HB/donor/pura70proplus-7.0.0.107/x/system/system/app/AppEmail
OUT=$HB/apps/email/$BUILD
W=$HB/apps/email/work
[ ! -e "$OUT" ] || { echo "$OUT exists: give another build name" >&2; exit 1; }
trap 'rm -rf $W' EXIT
mkdir -p $OUT $W
for f in AppEmail.hap ExchangeService.hap; do
    python3 -I $HERE/patch-email.py $SRC/$f $W/$f
    SYSTEM_APP=1 bash $HERE/../../signing/sign-hap.sh $W/$f $OUT/$f
    python3 -I - $SRC/$f $OUT/$f <<'PY'
import sys, zipfile
a, b = (zipfile.ZipFile(p) for p in sys.argv[1:3])
diff = sorted(n for n in set(a.namelist()) | set(b.namelist())
              if n not in a.namelist() or n not in b.namelist() or a.read(n) != b.read(n))
if diff != ["resources/rawfile/MailSuffix.json"]:
    sys.exit("%s: unexpected differences from the donor: %s" % (sys.argv[2], diff))
print("checked: differs from the donor in %s" % ", ".join(diff))
PY
done
(cd $OUT && sha256sum *.hap)
