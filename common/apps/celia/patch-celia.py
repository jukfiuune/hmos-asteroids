#!/usr/bin/env python3
# Bulgarian (phonetic layout, bg-phonetic.json) in Celia Keyboard's main HAP (com.huawei.hmos.inputmethod,
# /system/app/CeliaKeyboard/CeliaKeyboard.hap), in place of Filipino. Celia reads its language list, per-language
# subtype files and key layouts from the HAP's rawfile resources, but its language switcher only offers languages the
# input method framework has a subtype for (the framework learns them from BMS at install, which refuses a re-signed
# Celia: docs/apps.md), matched through tables in its bytecode by language code. So Bulgarian takes over Filipino's
# language code "fil" and subtype id InputFilService wholesale, and the bytecode stays as it is:
#   rawfile/subtype/base/fil.json                   Bulgarian: name Български, layout bg_phonetic, Cyrillic patterns,
#                                                   engine multi_language (the HAP's AOSP LatinIME port), dictionary
#                                                   resource fil_0 -> el1 files/dict/fil/fil_0/fil_0 (our bg dictionary)
#   rawfile/subtype/base/language_list_config.json  the fil item renamed and pointed at bg_phonetic
#   rawfile/config/subtype/inputMethodLayoutById.json  the InputFilService layouts (fil_*) replaced by bg_phonetic,
#                                                   labelled Български (SubTypeMapper's title for the switcher)
#   rawfile/config/<device>/0/<mode>/bg_phonetic.json  new, one per Russian compact layout variant, on the same
#                                                   31-letter template with every letter key overridden
# The framework's record for InputFilService (label "Filipino", locale fil) stays; Celia's switcher shows its own
# name. Filipino can't be used while this HAP runs. Everything else stays byte for byte: the original is copied and
# only these entries are replaced or added (zip -0, stored like the originals). module.json and the bytecode are
# untouched.
#   patch-celia.py <CeliaKeyboard.hap> <out.hap>
import json
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
src, out = sys.argv[1], sys.argv[2]
z = zipfile.ZipFile(src)
design = json.load(open(os.path.join(HERE, "bg-phonetic.json"), encoding="utf-8"))
R = "resources/rawfile/"


def read(name):
    return z.read(name).decode("utf-8")


def insert_before_last(text, closing, item):
    """Appends item to the JSON array that ends at the last `closing` in text, keeping the file's own formatting."""
    i = text.rstrip().rfind(closing)
    head = text[:i].rstrip()
    return head + "," + item + text[len(head):]


files = {}
CODE, SUBTYPE = "fil", "InputFilService"

# Filipino's subtype file becomes Bulgarian, modelled on ru.json.
ru = json.loads(read(R + "subtype/base/ru.json"))
bg = {
    "language": CODE,
    "languageName": "Български",
    "local": "Bulgarian",
    "localId": "",
    "layout": "bg_phonetic",
    "isShadowSelect": False,
    "enterLongPressContent": "Нов ред",
    "defaultLayouts": [{
        "locale": CODE, "languageName": "Български", "layout": "bg_phonetic", "layoutName": "Фонетична",
        "shadowLocale": CODE, "subtypeId": SUBTYPE}],
    "engineTypeKey": ru["engineTypeKey"],
    "subtypeRes": {"resName": CODE, "childResList": [{"resId": CODE + "_0"}]},
    "regExpInfo": {"pattern": "[^А-Яа-яЍѝ]", "flags": "g"},
    "hardInputRegExpInfo": {"pattern": "^[А-Яа-яЍѝ]+$"},
}
files[R + "subtype/base/%s.json" % CODE] = json.dumps(bg, ensure_ascii=False, indent=2) + "\n"

name = R + "subtype/base/language_list_config.json"
langs = json.loads(read(name))
for x in langs:
    if x["language"] == CODE:
        x.update({k: bg[k] for k in ("languageName", "local", "localId", "layout")})
files[name] = json.dumps(langs, ensure_ascii=False, indent=2) + "\n"

name = R + "config/subtype/inputMethodLayoutById.json"
ids = [x for x in json.loads(read(name)) if x.get("subtypeId") != SUBTYPE]
# The label is the switcher's key: it lists a subtype only when this label equals the language's languageName.
ids.append({"isDefault": True, "layout": "bg_phonetic", "label": bg["languageName"], "locale": CODE,
            "subtypeId": SUBTYPE})
files[name] = json.dumps(ids, ensure_ascii=False, indent=2) + "\n"

# Layouts: one per Russian compact variant, same template, every letter key set. Keys are matched by their Russian
# letter at the same position (the split thumb templates repeat some keys and number them differently): the template
# Key31PhoneNormal gives the order, row by row.
base = json.loads(read(R + "config/template/Key31PhoneNormal.json"))
ru_rows = {}
for key in base["keys"]:
    if key.get("type") == 1:
        ru_rows.setdefault(key["id"].split("_")[1], []).append(key["value"])
letters = {}
for r, row in enumerate(design["rows"]):
    ru_row = ru_rows[str(r + 1)]
    if len(ru_row) != len(row):
        sys.exit("row %d: %d letters, the template has %d" % (r + 1, len(row), len(ru_row)))
    for c, ch in enumerate(row):
        alts = []
        slip = ""
        if r == 0 and c < len(design["digits"]):
            slip = design["digits"][c]
            alts.append(slip)
        alts += design["extra"].get(ch, [])
        letters[ru_row[c]] = (ch, slip, alts)
variants = [n for n in z.namelist() if n.startswith(R + "config/") and n.endswith("/ru_pyccknn_com.json")]
for v in variants:
    lay = json.loads(read(v))
    tmpl = json.loads(read(R + "config/template/%s.json" % lay["baseConfig"]["template"]))
    by_index = {k["index"]: k for k in lay["keys"]}
    done = set()
    for i, key in enumerate(tmpl["keys"]):
        if key.get("type") != 1:
            continue
        if key.get("value") not in letters:
            sys.exit("%s: key %d (%s) is not a Russian compact letter" % (v, i, key.get("value")))
        ch, slip, alts = letters[key["value"]]
        o = by_index.setdefault(i, {"index": i})
        o.update({"value": ch, "slipPop": slip, "popList": alts, "popIndex": 0})
        done.add(key["value"])
    if done != set(letters):
        sys.exit("%s: template lacks %s" % (v, sorted(set(letters) - done)))
    lay["keys"] = [by_index[i] for i in sorted(by_index)]
    files[v.replace("ru_pyccknn_com.json", "bg_phonetic.json")] = json.dumps(lay, ensure_ascii=False, indent=2) + "\n"

# Write: copy the original, then replace/add the entries, stored like every rawfile entry in it.
work = tempfile.mkdtemp()
try:
    shutil.copyfile(src, out)
    for n, text in sorted(files.items()):
        p = os.path.join(work, n)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        open(p, "w", encoding="utf-8").write(text)
        os.utime(p, (1787931300, 1787931300))
    subprocess.run(["zip", "-q", "-0", "-X", os.path.abspath(out)] + sorted(files), cwd=work, check=True)
finally:
    shutil.rmtree(work)
for n in sorted(files):
    print(("replaced " if n in z.namelist() else "added    ") + n)
