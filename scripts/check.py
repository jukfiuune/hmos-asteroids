#!/usr/bin/env python3
"""Host-side checks of a built tree, without the phone (./port check).

    check.py <build root> [--accept-hashes] [-v]

Read-only: nothing in the build root or the repo changes, except build/expected-hashes.txt with --accept-hashes.
Checks (unittest, as sheng's tests/ are; the patch tables are read from the patch scripts' syntax trees, not run):
  patches   every byte/instruction patch: the bytes it expects are in the unpatched donor file, at a site whose 32
            surrounding bytes (8 before) occur there exactly once, and the patched output differs from the donor only
            there; the runtime patches' table (runtime_patches.py) against the donor and the phone-side code
  labels    every SELinux label the asteroids partition sets is a type in the donor's policy; files left unlabelled
  init      every .cfg/.json in the partition parses; every service a .cfg starts names a binary that exists in the
            root HarmonyOS sees (the partition over the donor) and is executable
  scripts   every shell script on the boot path passes sh -n (and shellcheck -S error, if installed)
  elf       every ELF in the partition resolves its NEEDED libraries in the libraries it can see (not anco/: the
            guest's libraries come with the container image on the phone)
Findings listed in build/check-known.txt are printed on every run but don't fail it; anything else does.
  hashes    the six images against build/expected-hashes.txt; --accept-hashes rewrites that file from the tree (do it
            on purpose, after checking why they changed, and commit it with the change)
"""
import ast
import hashlib
import json
import os
import re
import shutil
import stat
import struct
import subprocess
import sys
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HB = None
DONORDIR = os.path.join(REPO, "donor", "pura70proplus-7.0.0.107")
PATCHDIR = os.path.join(DONORDIR, "patches")


def paths():
    m2 = os.path.join(HB, "m2")
    return {
        "m2": m2,
        "root": os.path.join(m2, "asteroids-root"),
        "labels": os.path.join(m2, "asteroids-labels.txt"),
        "x": os.path.join(HB, "donor", "pura70proplus-7.0.0.107", "x"),
    }


def tables(script, names):
    """The module-level assignments `names` of a patch script, evaluated without running the script."""
    tree = ast.parse(open(os.path.join(PATCHDIR, script)).read())
    env = {}
    for node in tree.body:
        if isinstance(node, ast.Assign):
            targets = [t.id for t in node.targets if isinstance(t, ast.Name)]
            targets += [e.id for t in node.targets if isinstance(t, ast.Tuple) for e in t.elts]
            if set(targets) & set(names):
                exec(compile(ast.Module(body=[node], type_ignores=[]), script, "exec"), env)
    return env


def elf_offset(data, va):
    phoff, = struct.unpack_from("<Q", data, 0x20)
    phentsize, phnum = struct.unpack_from("<HH", data, 0x36)
    for i in range(phnum):
        p_type, _, p_offset, p_vaddr, _, p_filesz = struct.unpack_from("<IIQQQQ", data, phoff + i * phentsize)
        if p_type == 1 and p_vaddr <= va < p_vaddr + p_filesz:
            return va - p_vaddr + p_offset
    raise ValueError("%#x in no loadable segment" % va)


DONOR_INDEX = None


def donor_file(name, under=""):
    """The one file called `name` in the donor's partitions (optionally under a path prefix)."""
    global DONOR_INDEX
    if DONOR_INDEX is None:
        DONOR_INDEX = {}
        for dp, _, fns in os.walk(paths()["x"]):
            for n in fns:
                DONOR_INDEX.setdefault(n, []).append(os.path.join(dp, n))
    hits = [p for p in DONOR_INDEX.get(name, []) if under in p]
    if len(hits) != 1:
        raise AssertionError("%s: %d files of that name in the donor" % (name, len(hits)))
    return hits[0]


def word_patches():
    """(label, donor file, patched file, [(file offset, old bytes, new bytes)]) for the 4-byte instruction patches."""
    out = []
    fw = os.path.join(paths()["m2"], "out-framework")
    t = tables("patch-insns.py", ["PATCHES"])["PATCHES"]
    for lib, ps in t.items():
        donor = donor_file(lib)
        data = open(donor, "rb").read()
        out.append(("patch-insns " + lib, donor, os.path.join(fw, lib),
                    [(elf_offset(data, va), struct.pack("<I", o), struct.pack("<I", n)) for va, o, n, _ in ps]))
    t = tables("patch-code-sign.py", ["TEXT_DELTA", "VA", "OLD", "NEW"])
    out.append(("patch-code-sign", donor_file("libcode_sign_utils.z.so"), os.path.join(fw, "libcode_sign_utils.z.so"),
                [(t["VA"] - t["TEXT_DELTA"], struct.pack("<I", t["OLD"]), struct.pack("<I", t["NEW"]))]))
    t = tables("patch-key-enable.py", ["TEXT_DELTA", "VA", "PATCH"])
    out.append(("patch-key-enable", donor_file("libkey_enable.z.so"), os.path.join(fw, "libkey_enable.z.so"),
                [(va - t["TEXT_DELTA"], struct.pack("<I", o), struct.pack("<I", n)) for va, o, n, _ in t["PATCH"]]))
    t = tables("patch-bootanimation-fullpic.py", ["TEXT_DELTA", "PATCHES"])
    out.append(("patch-bootanimation-fullpic", donor_file("bootanimation", "/system/bin/"),
                os.path.join(paths()["m2"], "out-services", "bootanimation-real"),
                [(va - t["TEXT_DELTA"], struct.pack("<I", o), struct.pack("<I", n)) for va, o, n in t["PATCHES"]]))
    return out


def huks_patches():
    """(label, donor, patched, [(offset, old bytes, new bytes)]) for patch-huks-imports.py's string renames, with the
    libraries and names framework.sh hands it."""
    sh = open(os.path.join(REPO, "build", "asteroids", "framework.sh")).read()
    block = sh.split("<<'LIBS'\n", 1)[1].split("\nLIBS\n", 1)[0]
    out = []
    for line in block.splitlines():
        lib, prefix, *names = line.split()
        donor = donor_file(lib, "/lib64/")
        data = open(donor, "rb").read()
        subs = [(b"libhukssdk.z.so", b"libdbkeys.so\0\0\0")] + \
               [(b"Hks" + n.encode(), prefix.encode() + b"ks" + n.encode()) for n in names]
        ps = []
        for old, new in subs:
            hits = [m.start() for m in re.finditer(b"(?<=\x00)" + re.escape(old) + b"\x00", data)]
            ps.append((hits[0] if len(hits) == 1 else -len(hits), old, new))
        out.append(("patch-huks-imports " + lib, donor, os.path.join(paths()["m2"], "out-framework", lib), ps))
    return out


sys.path.insert(0, PATCHDIR)
KNOWN_FILE = os.path.join(REPO, "build", "check-known.txt")
SEEN_KNOWN = []


def known():
    """build/check-known.txt: findings already reported and left as they are on purpose, one per line as
    "<text the finding contains>  # why". They are printed on every run but don't fail it."""
    out = []
    if os.path.exists(KNOWN_FILE):
        for line in open(KNOWN_FILE):
            key = line.split("#", 1)[0].strip()
            if key:
                out.append((key, line.split("#", 1)[1].strip() if "#" in line else ""))
    return out


def new_findings(bad):
    """The findings in `bad` that build/check-known.txt doesn't list; the listed ones are kept for the summary."""
    fresh = []
    for b in bad:
        k = [w for key, w in known() if key in b]
        if k:
            SEEN_KNOWN.append("%s  [known: %s]" % (b, k[0]))
        else:
            fresh.append(b)
    return fresh


class Patches(unittest.TestCase):
    def check_patch(self, label, donor, patched, ps, unique_window=32):
        data = open(donor, "rb").read()
        if not os.path.exists(patched):
            for off, old, _ in ps:
                self.assertEqual(data[off:off + len(old)], old, "%s %#x: donor differs" % (label, off))
            bad = new_findings(["%s: in the patch table, but no component applies it" % label])
            self.assertFalse(bad, "; ".join(bad))
            return
        out = open(patched, "rb").read()
        self.assertEqual(len(data), len(out), "%s: patched output has another size" % label)
        allowed = set()
        for off, old, new in ps:
            self.assertGreaterEqual(off, 0, "%s: %r found %d times in the donor (must be once)" % (label, old, -off))
            self.assertEqual(data[off:off + len(old)], old, "%s %#x: donor has %s, the patch expects %s"
                             % (label, off, data[off:off + len(old)].hex(), old.hex()))
            site = data[max(off - 8, 0):off + max(unique_window - 8, len(old))]
            self.assertEqual(data.count(site), 1, "%s %#x: the 32 bytes around the site occur %d times in the donor"
                             % (label, off, data.count(site)))
            self.assertEqual(out[off:off + len(new)], new, "%s %#x: output has %s, the patch writes %s"
                             % (label, off, out[off:off + len(new)].hex(), new.hex()))
            allowed.update(range(off, off + len(new)))
        changed = [i for i in range(len(data)) if data[i] != out[i]] if data != out else []
        stray = [i for i in changed if i not in allowed]
        self.assertFalse(stray, "%s: bytes changed outside the patches at %s" % (label, ", ".join(hex(i) for i in stray[:8])))

    def test_build_time(self):
        for label, donor, patched, ps in word_patches() + huks_patches():
            with self.subTest(label):
                self.check_patch(label, donor, patched, ps)

    def test_runtime_tables(self):
        """The runtime patches (applied on the phone): the donor file matches the table, and the bytes the phone-side
        code carries are the table's (runtime_patches.py)."""
        import runtime_patches
        for name, problems in runtime_patches.check(paths()["x"], REPO).items():
            with self.subTest(name):
                self.assertFalse(problems, "; ".join(problems))


def cil_types():
    types = set()
    x = paths()["x"]
    for d in (os.path.join(x, "system", "system", "etc", "selinux"), os.path.join(x, "vendor", "etc", "selinux")):
        for dp, _, fns in os.walk(d):
            for n in fns:
                if n.endswith(".cil"):
                    for m in re.finditer(r"\((?:type|typealias)\s+([A-Za-z0-9_]+)\)", open(os.path.join(dp, n)).read()):
                        types.add(m.group(1))
    return types


class Labels(unittest.TestCase):
    def test_labels_are_policy_types(self):
        types = cil_types()
        self.assertGreater(len(types), 1000, "no policy types read from the donor's CIL")
        bad = []
        for line in open(paths()["labels"]):
            label, path = line.split()
            t = label.split(":")[2] if label.count(":") >= 3 else ""
            if t not in types:
                bad.append("%s %s" % (label, path))
        self.assertFalse(bad, "labels that are no type in the donor's policy: " + "; ".join(bad[:10]))

    def test_unlabelled(self):
        """Only the anco/ guest tree is labelled per file (the rest is bound into a permissive HarmonyOS root, where
        prep.sh labels what needs it); the guest's own files must all be labelled."""
        labelled = {l.split()[1] for l in open(paths()["labels"])}
        root = paths()["root"]
        missing = []
        for dp, dns, fns in os.walk(os.path.join(root, "anco")):
            for n in dns + fns:
                p = os.path.relpath(os.path.join(dp, n), root)
                if p not in labelled:
                    missing.append(p)
        bad = new_findings(["anco/ path without a label: " + m for m in sorted(missing)])
        self.assertFalse(bad, "; ".join(bad[:10]))


def root_lookup(p, depth=0):
    """A path as HarmonyOS sees it -> the host file: the partition's system/ and vendor/ over the donor's, /asteroids
    itself, the donor's other partitions. Follows symlinks inside that view."""
    r, x = paths()["root"], paths()["x"]
    if depth > 8:
        return None
    cands = []
    if p.startswith("/asteroids/"):
        cands.append(os.path.join(r, p[len("/asteroids/"):]))
    else:
        if p.startswith("/system/") or p.startswith("/vendor/"):
            cands.append(r + p)
        for part in ("vendor", "sys_prod", "chip_prod", "cust"):
            if p.startswith("/%s/" % part):
                cands.append(os.path.join(x, p[1:]))
        cands.append(os.path.join(x, "system", p.lstrip("/")))
    for c in cands:
        if os.path.islink(c):
            t = os.readlink(c)
            return root_lookup(t if t.startswith("/") else os.path.normpath(os.path.join(os.path.dirname(p), t)), depth + 1)
        if os.path.exists(c):
            return c
    return None


class Init(unittest.TestCase):
    def configs(self):
        root = paths()["root"]
        for dp, _, fns in os.walk(root):
            if "/anco" in dp[len(root):]:
                continue
            for n in fns:
                f = os.path.join(dp, n)
                # .json files, init's .cfg files (init/), and any other .cfg that is JSON (some are plain text)
                if n.endswith(".json") or n.endswith(".cfg") and (
                        os.path.relpath(dp, root).split("/")[0] == "init" or open(f, "rb").read(64).lstrip()[:1] == b"{"):
                    yield f

    def test_parse(self):
        bad = []
        for f in self.configs():
            try:
                json.load(open(f))
            except ValueError as e:
                bad.append("%s: %s" % (os.path.relpath(f, paths()["root"]), e))
        self.assertFalse(bad, "; ".join(bad))

    def test_service_binaries(self):
        bad = []
        n = 0
        for f in self.configs():
            if not f.endswith(".cfg"):
                continue
            try:
                cfg = json.load(open(f))
            except ValueError:
                continue
            for s in cfg.get("services", []) if isinstance(cfg, dict) else []:
                path = (s.get("path") or [None])[0]
                if not path:
                    continue
                n += 1
                host = root_lookup(path)
                if host is None:
                    bad.append("%s (%s): %s missing" % (s.get("name"), os.path.basename(f), path))
                elif not os.stat(host).st_mode & 0o111:
                    bad.append("%s (%s): %s not executable" % (s.get("name"), os.path.basename(f), path))
        self.assertGreater(n, 0, "no services found")
        self.assertFalse(bad, "%d of %d services: %s" % (len(bad), n, "; ".join(bad)))


def boot_scripts():
    """The shell scripts on the boot path: M1's init and its helpers, and the partition's boot/ (lib.sh, prep.sh,
    prep.d/, svc/, the wake and shell scripts)."""
    out = [os.path.join(REPO, "common", "m1", "init"), os.path.join(REPO, "common", "m1", "migrate-userdata.sh")]
    b = os.path.join(paths()["root"], "boot")
    for dp, _, fns in os.walk(b):
        for n in fns:
            p = os.path.join(dp, n)
            if n.endswith(".sh") or open(p, "rb").read(2) == b"#!":
                out.append(p)
    return sorted(out)


class Scripts(unittest.TestCase):
    def test_sh_n(self):
        bad = []
        files = boot_scripts()
        self.assertGreater(len(files), 10)
        for f in files:
            r = subprocess.run(["sh", "-n", f], capture_output=True, text=True)
            if r.returncode:
                bad.append(r.stderr.strip())
        self.assertFalse(bad, "\n".join(bad))

    @unittest.skipUnless(shutil.which("shellcheck"), "shellcheck not installed")
    def test_shellcheck(self):
        r = subprocess.run(["shellcheck", "-S", "error", "-s", "sh"] + boot_scripts(), capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stdout[-3000:])

    def test_analysers(self):
        # The graphics analysers of phone captures (gaps L6, L18) carry their own cases.
        for f in ("anco-mem-compare.py", "kgsl-fault-owner.py"):
            r = subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), f), "--self-test"],
                               capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, f + ": " + r.stderr)


def elf_info(path):
    """(is ELF, NEEDED names) for a 64-bit little-endian ELF; None for anything else."""
    with open(path, "rb") as f:
        head = f.read(64)
        if head[:4] != b"\x7fELF" or head[4] != 2:
            return None
        data = head + f.read()
    phoff, = struct.unpack_from("<Q", data, 0x20)
    phentsize, phnum = struct.unpack_from("<HH", data, 0x36)
    dyn = None
    loads = []
    for i in range(phnum):
        p_type, _, p_offset, p_vaddr, _, p_filesz = struct.unpack_from("<IIQQQQ", data, phoff + i * phentsize)
        if p_type == 2:
            dyn = (p_offset, p_filesz)
        if p_type == 1:
            loads.append((p_vaddr, p_offset, p_filesz))
    if not dyn:
        return []

    def off(va):
        for v, o, s in loads:
            if v <= va < v + s:
                return va - v + o
        return None
    needed, strtab = [], None
    for i in range(dyn[1] // 16):
        tag, val = struct.unpack_from("<qQ", data, dyn[0] + i * 16)
        if tag == 0:
            break
        if tag == 1:
            needed.append(val)
        if tag == 5:
            strtab = off(val)
    return [data[strtab + n:data.index(b"\0", strtab + n)].decode() for n in needed]


class Elf(unittest.TestCase):
    def test_needed(self):
        r, x, m2 = paths()["root"], paths()["x"], paths()["m2"]

        def libs(*dirs):
            names = set()
            for d in dirs:
                for dp, _, fns in os.walk(d):
                    names.update(fns)
            return names
        # What each part of the partition can load from: HarmonyOS's lib64 trees (partition over donor), the Android
        # helpers' Bionic libraries (the Android root's, as linked against), the guest's own trees.
        ohos = libs(r + "/system/lib64", r + "/vendor/lib64", x + "/system/system/lib64", x + "/vendor/lib64",
                    x + "/chip_prod/lib64", x + "/sys_prod/lib64") | {"ld-musl-aarch64.so.1"}
        android = libs(r + "/android", m2 + "/bionic-link")
        # android/ files prep.d binds into HarmonyOS's root (built with the OHOS SDK) load there.
        bound = set()
        for dp, _, fns in os.walk(r + "/boot"):
            for n in fns:
                bound.update(re.findall(r"mount --bind \$A/(android/\S+)", open(os.path.join(dp, n), errors="replace").read()))
        bad, n = [], 0
        for dp, _, fns in os.walk(r):
            rel = os.path.relpath(dp, r)
            for f in fns:
                p = os.path.join(dp, f)
                if os.path.islink(p):
                    continue
                needed = elf_info(p)
                if needed is None:
                    continue
                n += 1
                if os.path.join(rel, f) in bound:
                    have = ohos
                elif rel.startswith("android"):
                    have = android
                elif rel.startswith("anco"):
                    continue  # the guest's libraries are in the container's image, installed on the phone
                elif rel.startswith("dhcp"):
                    have = libs(r + "/dhcp")
                else:
                    have = ohos
                miss = [l for l in needed if l not in have]
                if miss:
                    bad.append("%s: %s" % (os.path.join(rel, f), ", ".join(miss)))
        self.assertGreater(n, 50)
        bad = new_findings(bad)
        self.assertFalse(bad, "%d of %d ELF files: %s" % (len(bad), n, "; ".join(bad[:15])))


IMAGES = ["m2/asteroids.img", "android-b/android.img", "src/out/images-m1/boot.img", "src/out/images-m1/dtbo.img",
          "src/out/images-m1/init_boot.img", "src/out/images-m1/vendor_boot.img"]
EXPECTED = os.path.join(REPO, "build", "expected-hashes.txt")


def sha(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


class Hashes(unittest.TestCase):
    def test_images(self):
        want = {l.split()[1]: l.split()[0] for l in open(EXPECTED) if l.strip() and not l.startswith("#")}
        bad = []
        for img in IMAGES:
            got = sha(os.path.join(HB, img))
            if want.get(img) != got:
                bad.append("%s: %s, expected %s" % (img, got, want.get(img)))
        hint = " (boot.img alone: another builder's kernel key?)" if [b for b in bad if "boot.img" in b and "/boot.img" in b] == bad and bad else ""
        self.assertFalse(bad, "\n".join(bad) + hint + "\nif intended: ./port check --accept-hashes, and commit build/expected-hashes.txt")


def accept():
    head = [l for l in open(EXPECTED) if l.startswith("#")] if os.path.exists(EXPECTED) else []
    with open(EXPECTED, "w") as f:
        f.writelines(head)
        for img in IMAGES:
            f.write("%s  %s\n" % (sha(os.path.join(HB, img)), img))
    print("wrote", EXPECTED)


def main():
    global HB
    args = [a for a in sys.argv[1:] if not a.startswith("-")]
    if len(args) != 1 or not os.path.isdir(args[0]):
        sys.exit(__doc__)
    HB = os.path.realpath(args[0])
    if "--accept-hashes" in sys.argv:
        return accept()
    suite = unittest.defaultTestLoader.loadTestsFromModule(sys.modules[__name__])
    r = unittest.TextTestRunner(verbosity=2 if "-v" in sys.argv else 1).run(suite)
    if SEEN_KNOWN:
        print("\nknown findings (build/check-known.txt):\n  " + "\n  ".join(SEEN_KNOWN))
    if not r.wasSuccessful():
        print("\nCHECK FAILED", file=sys.stderr)
        sys.exit(1)


if __name__ == "__main__":
    main()
