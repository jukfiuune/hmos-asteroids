#!/usr/bin/env python3
# Adds Bulgarian (phonetic layout, bg-phonetic.json) to Celia Keyboard's main HAP (com.huawei.hmos.inputmethod,
# /system/app/CeliaKeyboard/CeliaKeyboard.hap). Celia reads its language list, per-language subtype files and key
# layouts only from the HAP's rawfile resources, so Bulgarian needs:
#   rawfile/subtype/base/language_list_config.json  + the bg item (what Settings > Manage > Add keyboard offers)
#   rawfile/subtype/base/bg.json                    new, modelled on ru.json (engine multi_language = the HAP's AOSP
#                                                   LatinIME port; dictionary resource bg_0 -> files/dict/bg/bg_0/bg_0)
#   rawfile/config/<device>/0/<mode>/bg_phonetic.json  new, one per Russian compact layout variant, on the same
#                                                   31-letter template with every letter key overridden
#   rawfile/config/subtype/inputMethodLayoutById.json, inputMethodSubtypeParam.json, base/profile/
#   input_method_config.json                        + InputBgService next to InputRuService (the profile reuses the
#                                                   Russian label and icon resources: the index can't gain strings)
# Everything else stays byte for byte: the original is copied and only these entries are replaced or added (zip -0,
# stored like the originals). module.json is untouched (same version, so BMS keeps its install record).
# Not enough on its own (tested 2026-12-17, docs/apps.md): with this HAP running, Bulgarian shows in Celia's
# Settings > Manage but not in the keyboard's language switcher, because the ArkTS bytecode (ets/modules.abc) holds
# its own per-subtype tables (@ime/base keyboard/subtype/SubType, bottomPanel/SettingConfigData) and language lists
# (@ime/sync LanguageCloneUtils) without bg; and BMS only learns the new subtype from an install, which it refuses.
#   patch-celia.py <CeliaKeyboard.hap> <out.hap>
import copy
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

# Subtype file, from ru.json.
ru = json.loads(read(R + "subtype/base/ru.json"))
bg = {
    "language": "bg",
    "languageName": "Български",
    "local": "Bulgarian",
    "localId": "",
    "layout": "bg_phonetic",
    "isShadowSelect": False,
    "enterLongPressContent": "Нов ред",
    "defaultLayouts": [{
        "locale": "bg", "languageName": "Български", "layout": "bg_phonetic", "layoutName": "Фонетична",
        "shadowLocale": "bg", "subtypeId": "InputBgService"}],
    "engineTypeKey": ru["engineTypeKey"],
    "subtypeRes": {"resName": "bg", "childResList": [{"resId": "bg_0"}]},
    "regExpInfo": {"pattern": "[^А-Яа-яЍѝ]", "flags": "g"},
    "hardInputRegExpInfo": {"pattern": "^[А-Яа-яЍѝ]+$"},
}
files[R + "subtype/base/bg.json"] = json.dumps(bg, ensure_ascii=False, indent=2) + "\n"

item = {k: bg[k] for k in ("language", "languageName", "local", "localId", "layout")}
files[R + "subtype/base/language_list_config.json"] = insert_before_last(
    read(R + "subtype/base/language_list_config.json"), "]",
    "\n  " + json.dumps(item, ensure_ascii=False, indent=2).replace("\n", "\n  ") + "\n")

name = R + "config/subtype/inputMethodLayoutById.json"
files[name] = insert_before_last(read(name), "]", "\n  " + json.dumps(
    {"isDefault": True, "layout": "bg_phonetic", "locale": "bg", "subtypeId": "InputBgService"},
    ensure_ascii=False) + "\n")
name = R + "config/subtype/inputMethodSubtypeParam.json"
files[name] = insert_before_last(read(name), "]", "\n  " + json.dumps(
    {"name": "com.huawei.hmos.inputmethod", "id": "InputBgService", "locale": "bg", "language": "Bulgarian",
     "mode": "lower", "extra": "Български"}, ensure_ascii=False) + "\n")
name = "resources/base/profile/input_method_config.json"
prof = json.loads(read(name))
ru_sub = next(s for s in prof["subtypes"] if s["id"] == "InputRuService")
bg_sub = dict(ru_sub, id="InputBgService", locale="bg", extra="Български")
files[name] = insert_before_last(read(name), "]", json.dumps(bg_sub, ensure_ascii=False, separators=(",", ":")))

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
