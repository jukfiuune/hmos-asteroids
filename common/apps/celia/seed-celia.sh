#!/bin/bash
# Enables English (US), Russian and Bulgarian in Celia Keyboard and installs their dictionaries (laptop; HarmonyOS
# running, reached with ./port). Celia's own "Add keyboard" downloads each language's pack from Huawei's cloud, which
# needs device attestation, so it always fails here; the languages are written straight into its active list instead
# (pref_active_language_list in el1 preferences/setting.xml: each item is the language's subtype JSON from the HAP
# # plus selectedLayouts), with Celia stopped (killed from the root shell right before the write). Dictionaries
# (build-dicts.sh) go where its engine opens them: el1 files/dict/<code>/<code>_0/<code>_0. English uses the dictionary
# bundled in the HAP. Bulgarian exists only in the patched HAP (prep.d/25-celia.sh), under Filipino's code "fil"
# (patch-celia.py), so its item is fil.json and its dictionary goes to dict/fil. Owner and modes follow Celia's own
# files; setting.xml is rewritten in place. Languages already listed are left alone.
#   seed-celia.sh [lang...]    default: en_US ru bg
set -e
cd "$(dirname "$0")/../../.."
. scripts/conf.sh
LANGS=${*:-en_US ru bg}
# Celia's language code for each: Bulgarian is the patched HAP's "fil".
code() { case $1 in bg) echo fil;; *) echo $1;; esac; }
B=com.huawei.hmos.inputmethod
E1=/hmos-root/data/app/el1/100/base/$B
P=$E1/preferences/setting.xml
T=$(mktemp -d)
trap 'rm -rf $T' EXIT
CODES=
for l in $LANGS; do
    c=$(code $l); CODES="$CODES $c"
    pc "unzip -p apps/celia/CeliaKeyboard/CeliaKeyboard.hap resources/rawfile/subtype/base/$c.json" > $T/$c.json
    [ -s $T/$c.json ] || { echo "no subtype file for $l in the staged HAP" >&2; exit 1; }
    case $l in ru|bg) pc_get $T apps/celia/dict/${l}_0/${l}_0;; esac
done
./port get $P $T/setting.xml | tail -1
python3 -I - $T/setting.xml $T/setting.new.xml $T $CODES <<'EOF'
import html, json, re, sys
src, dst, tdir, langs = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4:]
t = open(src, encoding="utf-8").read()
m = re.search(r'(<string key="pref_active_language_list">)(.*?)(</string>)', t, re.S)
if not m:
    sys.exit("pref_active_language_list not found")
raw = m.group(2)
have = [x["language"] for x in json.loads(html.unescape(raw))]
esc = lambda s: s.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;").replace('"', "&quot;")
add = []
for l in langs:
    if l in have:
        continue
    d = json.load(open("%s/%s.json" % (tdir, l), encoding="utf-8"))
    d["selectedLayouts"] = [d["defaultLayouts"][0]]
    add.append(esc(json.dumps(d, ensure_ascii=False, separators=(",", ":"))))
new = raw if not add else raw.rstrip()[:-1] + "," + ",".join(add) + "]"
open(dst, "w", encoding="utf-8").write(t[:m.start(2)] + new + t[m.end(2):])
print("active languages: %s, added: %s" % (have, [l for l in langs if l not in have]))
EOF
./port put $T/setting.new.xml /data/local/tmp/celia-setting.new.xml | tail -1
# Celia is restarted by the input method service at any time and writes its in-memory list back: it is stopped again
# (from the root shell) right before the file is written, in the same command.
cmd="pkill -9 -f '$B:inputMethod'; cat /hmos-root/data/local/tmp/celia-setting.new.xml > $P && rm /hmos-root/data/local/tmp/celia-setting.new.xml"
for l in $LANGS; do
    case $l in ru|bg) ;; *) continue;; esac
    c=$(code $l)
    ./port put $T/${l}_0 /data/local/tmp/celia-${l}_0 | tail -1
    D=$E1/files/dict/$c/${c}_0
    cmd="$cmd; mkdir -p $D && mv /hmos-root/data/local/tmp/celia-${l}_0 $D/${c}_0 && chown -R \$O $E1/files/dict/$c &&
         chmod 770 $E1/files/dict/$c $D && chmod 660 $D/${c}_0"
done
./port sh "O=\$(stat -c %u:%g $E1/files); $cmd; sync; ls -ln $P; find $E1/files/dict -type f | xargs ls -ln"
