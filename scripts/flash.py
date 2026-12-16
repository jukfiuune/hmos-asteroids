#!/usr/bin/env python3
"""Flashes the port onto a phone in the bootloader, or puts stock Android back, from fastboot. Run on the machine the
phone is plugged into, with the build tree local (port.conf BUILD_HOST=local). docs/flashing.md says when and why.

    flash.py make-super                  builds BUILD_ROOT/flash/super.img (sparse, the layout of make-super.sh) and
                                         flash/super.manifest (its own and its eight images' sha256)
    flash.py port --dry-run              checks every image and prints the fastboot commands that install the port
    flash.py android-prep                unpacks the downloaded stock set (restore-android/dl) into restore-android/images,
                                         checks it, and makes restore-android/super_empty.img (stock super's
                                         geometry, groups and empty logical partitions) for fastbootd's wipe-super
    flash.py android --dry-run [--ksu]   the same for stock Android (Nothing OS Asteroids_C5.0-261023-2146) on slot b
    flash.py port|android --confirm-flash-the-phone [--ksu]
                                         runs them: the phone must be in the bootloader, unlocked

Every image is checked before anything is written: the boot chain, asteroids.img and android.img against
build/expected-hashes.txt, the donor's images against build/backup-inputs.txt and preload.sha256, super.img against
its manifest, the stock images against Nothing Archive's published hash file. Every partition written or erased must
be in ALLOW; NEVER (firmware and the partitions that hold this unit's own data) is refused even if it were. Only
slot b is written; slot a's partitions and every firmware partition are left as they are.
"""
import hashlib
import os
import re
import subprocess
import sys

R = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DONOR = "donor/pura70proplus-7.0.0.107"
STOCK = "Asteroids_C5.0-261023-2146"

# Partitions a plan may write or erase. super's logical partitions are written through fastbootd (no _b suffix: it
# writes the active slot's, which the plan has set to b).
ALLOW = {"boot_b", "vendor_boot_b", "init_boot_b", "dtbo_b", "super", "userdata", "metadata",
         "system", "system_ext", "product", "vendor", "odm", "system_dlkm", "vendor_dlkm"}
# Never written by anything here: boot firmware (a bad one can hard-brick), and the partitions holding data unique
# to this phone that no download restores (docs/flashing.md, "Before you start").
NEVER = {"xbl", "xbl_config", "abl", "tz", "hyp", "modem", "aop", "aop_config", "devcfg", "keymaster", "qupfw",
         "uefi", "uefisecapp", "shrm", "cpucp", "cpucp_dtb", "featenabler", "imagefv", "multiimgoem", "multiimgqti",
         "pvmfw", "xbl_ramdump", "dsp", "bluetooth", "vm-bootsys", "qweslicstore", "cdt", "ddr", "apdp", "apdpb",
         "modemst1", "modemst2", "fsg", "fsc", "persist", "vm-persist", "devinfo", "frp", "keystore", "misc", "ssd",
         "secdata", "storsec", "uefivarstore", "spunvm", "connsec", "tzsc", "binfo", "qmcs", "dpm", "logfs",
         "toolsfv", "rawdump", "nt_log", "nt_kmsg", "nt_uefi", "nt_reserve1", "nt_reserve2", "mdcompress",
         "xbl_sc_test_mode", "xbl_sc_logs", "recovery", "vbmeta", "vbmeta_system", "vbmeta_vendor"}
LOGICAL = ["system", "system_ext", "product", "vendor", "odm", "system_dlkm", "vendor_dlkm"]
SUPER_PARTS = ["system", "vendor", "sys_prod", "chip_prod", "preload", "cust", "asteroids", "android"]


def build_root():
    c = {}
    for line in open(os.path.join(R, "port.conf")):
        k, _, v = line.strip().partition("=")
        c[k] = v.strip().strip('"')
    c = {k: os.environ.get(k) or c.get(k, "") for k in ("BUILD_HOST", "BUILD_ROOT")}
    if c["BUILD_HOST"] != "local":
        sys.exit("flash.py needs the build tree on this machine (port.conf BUILD_HOST=local)")
    root = os.path.realpath(os.path.join(os.path.expanduser("~"), c["BUILD_ROOT"]))
    if os.path.basename(root) == "harmony-build-ref":
        sys.exit("BUILD_ROOT is the read-only reference tree")
    return root


def sha256(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for b in iter(lambda: f.read(1 << 22), b""):
            h.update(b)
    return h.hexdigest()


def table(path, fmt):
    """{relative path: sha256} from expected-hashes.txt ("sha path"), backup-inputs.txt ("where path sha bytes") or
    a sha256sum file of "./name" entries ("sha *./name")."""
    t = {}
    for line in open(path):
        f = line.split()
        if not f or f[0].startswith("#"):
            continue
        if fmt == "sum" and len(f) == 2 and re.fullmatch(r"[0-9a-f]{64}", f[0]):
            t[f[1].lstrip("*").removeprefix("./")] = f[0]
        elif fmt == "inputs" and len(f) == 4:
            t[f[1]] = f[2]
    return t


def expected(root):
    t = table(os.path.join(R, "build/expected-hashes.txt"), "sum")
    t.update(table(os.path.join(R, "build/backup-inputs.txt"), "inputs"))
    pre = open(os.path.join(R, DONOR, "preload.sha256")).read().split()
    t[f"{DONOR}/preload-pkg/x/preload.img"] = pre[pre.index("preload.img") - 1]
    return t


def super_images(root):
    m = {"preload": f"{DONOR}/preload-pkg/x/preload.img", "asteroids": "m2/asteroids.img",
         "android": "android-b/android.img"}
    return {p: m.get(p, f"{DONOR}/images/{p}.img") for p in SUPER_PARTS}


def check(path, want, errors, label=None):
    label = label or path
    if not os.path.exists(path):
        errors.append(f"missing: {label}")
        return None
    got = sha256(path)
    if got != want:
        errors.append(f"hash mismatch: {label}: {got[:16]}... != expected {want[:16]}...")
    else:
        print(f"  ok  {got[:16]}  {label}")
    return got


def make_super(root):
    """super.img: the layout make-super.sh computes (the one `port deploy` writes), with the images in it, sparse."""
    exp, imgs = expected(root), super_images(root)
    errors = []
    for p, rel in imgs.items():
        check(os.path.join(root, rel), exp[rel], errors, rel)
    if errors:
        sys.exit("\n".join(errors))
    subprocess.run(["bash", os.path.join(R, "common/m1/super/make-super.sh")], check=True, stdout=subprocess.DEVNULL)
    layout = {l.split()[0]: int(l.split()[2]) * 512 for l in open(os.path.join(R, "out/super/layout.txt"))}
    g = 9659482112
    args = ["lpmake", "--metadata-size", "65536", "--metadata-slots", "3", "--device-size", "9663676416",
            "--super-name", "super", "--virtual-ab", "--group", f"qti_dynamic_partitions_a:{g}",
            "--group", f"qti_dynamic_partitions_b:{g}"]
    for p in SUPER_PARTS:
        args += ["--partition", f"{p}_b:readonly:{layout[p + '_b']}:qti_dynamic_partitions_b",
                 "--image", f"{p}_b={os.path.join(root, imgs[p])}"]
    out = os.path.join(root, "flash")
    os.makedirs(out, exist_ok=True)
    img = os.path.join(out, "super.img")
    subprocess.run(args + ["--sparse", "--output", img], check=True, stdout=subprocess.DEVNULL)
    # lpdump can't read a sparse image: check the same arguments' metadata (the layout doesn't depend on --image).
    meta = os.path.join(out, "super-meta.img")
    margs = [x for i, x in enumerate(args) if x != "--image" and (i == 0 or args[i - 1] != "--image")]
    subprocess.run(margs + ["--output", meta], check=True, stdout=subprocess.DEVNULL)
    dump = subprocess.run(["lpdump", meta], check=True, capture_output=True, text=True).stdout
    os.remove(meta)
    got = {m[1]: int(m[2]) * 512 for m in re.finditer(r"^super: \d+ \.\. \d+: ([a-z_]+) \((\d+) sectors\)$", dump, re.M)}
    if got != layout:
        sys.exit(f"super.img's layout differs from make-super.sh's: {got} != {layout}")
    with open(os.path.join(out, "super.manifest"), "w") as f:
        f.write(f"{sha256(img)}  flash/super.img\n")
        for p in SUPER_PARTS:
            f.write(f"{exp[imgs[p]]}  {imgs[p]}\n")
    print(open(os.path.join(out, "super.manifest")).read(), end="")


def plan_port(root, errors):
    exp = expected(root)
    print("Images:")
    for p in ("boot", "vendor_boot", "init_boot", "dtbo"):
        rel = f"src/out/images-m1/{p}.img"
        check(os.path.join(root, rel), exp[rel], errors, rel)
    man = os.path.join(root, "flash/super.manifest")
    if not os.path.exists(man):
        errors.append("missing: flash/super.manifest (run: ./port flash make-super)")
    else:
        m = [l.split() for l in open(man)]
        for sha, rel in m[1:]:
            if exp.get(rel) != sha:
                errors.append(f"super.img was built from a {rel} that is no longer the expected one: ./port flash make-super")
        check(os.path.join(root, m[0][1]), m[0][0], errors, m[0][1])
    d = os.path.join(root, "src/out/images-m1")
    return [
        ("bootloader", ["flash", "boot_b", f"{d}/boot.img"]),
        ("bootloader", ["flash", "vendor_boot_b", f"{d}/vendor_boot.img"]),
        ("bootloader", ["flash", "init_boot_b", f"{d}/init_boot.img"]),
        ("bootloader", ["flash", "dtbo_b", f"{d}/dtbo.img"]),
        ("bootloader", ["flash", "super", os.path.join(root, "flash/super.img")]),
        ("bootloader", ["erase", "userdata"]),
        ("bootloader", ["--set-active=b"]),
        ("bootloader", ["reboot"]),
    ]


def plan_android(root, errors, ksu):
    d = os.path.join(root, "restore-android")
    sums = os.path.join(d, "dl", f"{STOCK}-hash.sha256")
    print("Images:")
    if not os.path.exists(sums):
        errors.append(f"missing: {sums} (docs/flashing.md, 'Go back to Android')")
        t = {}
    else:
        t = table(sums, "sum")
    for p in ["boot", "vendor_boot", "init_boot", "dtbo"] + LOGICAL:
        check(os.path.join(d, "images", f"{p}.img"), t.get(f"{p}.img", "?"), errors, f"restore-android/images/{p}.img")
    init_boot = f"{d}/images/init_boot.img"
    if ksu:
        ks = table(os.path.join(d, "SHA256SUMS"), "sum") if os.path.exists(os.path.join(d, "SHA256SUMS")) else {}
        init_boot = f"{d}/init_boot_ksu.img"
        check(init_boot, ks.get("init_boot_ksu.img", "?"), errors, "restore-android/init_boot_ksu.img")
    check(f"{d}/super_empty.img", sha_of_file_list(d).get("super_empty.img", "?"), errors,
          "restore-android/super_empty.img")
    steps = [
        ("bootloader", ["flash", "boot_b", f"{d}/images/boot.img"]),
        ("bootloader", ["flash", "vendor_boot_b", f"{d}/images/vendor_boot.img"]),
        ("bootloader", ["flash", "init_boot_b", init_boot]),
        ("bootloader", ["flash", "dtbo_b", f"{d}/images/dtbo.img"]),
        ("bootloader", ["--set-active=b"]),
        ("bootloader", ["reboot", "fastboot"]),
        ("fastbootd", ["wipe-super", f"{d}/super_empty.img"]),
    ]
    steps += [("fastbootd", ["flash", p, f"{d}/images/{p}.img"]) for p in LOGICAL]
    steps += [("fastbootd", ["erase", "userdata"]), ("fastbootd", ["erase", "metadata"]),
              ("fastbootd", ["reboot"])]
    return steps


def android_prep(root):
    d = os.path.join(root, "restore-android")
    dl, img = os.path.join(d, "dl"), os.path.join(d, "images")
    t = table(os.path.join(dl, f"{STOCK}-hash.sha256"), "sum")
    os.makedirs(img, exist_ok=True)
    want = ["boot", "vendor_boot", "init_boot", "dtbo"] + LOGICAL
    for arc in (f"{STOCK}-image-boot.7z", f"{STOCK}-image-logical.7z.001"):
        subprocess.run(["7z", "x", "-y", "-o" + img, os.path.join(dl, arc)] + [f"{p}.img" for p in want],
                       check=True, stdout=subprocess.DEVNULL)
    errors = []
    for p in want:
        check(os.path.join(img, f"{p}.img"), t[f"{p}.img"], errors, f"restore-android/images/{p}.img")
    if errors:
        sys.exit("\n".join(errors))
    g = 9659482112
    args = ["lpmake", "--metadata-size", "65536", "--metadata-slots", "3", "--device-size", "9663676416",
            "--super-name", "super", "--virtual-ab", "--group", f"qti_dynamic_partitions_a:{g}",
            "--group", f"qti_dynamic_partitions_b:{g}"]
    for s in "ab":
        args += [x for p in LOGICAL for x in ("--partition", f"{p}_{s}:readonly:0:qti_dynamic_partitions_{s}")]
    se = os.path.join(d, "super_empty.img")
    subprocess.run(args + ["--output", se], check=True, stdout=subprocess.DEVNULL)
    with open(os.path.join(d, "restore.sha256"), "w") as f:
        f.write(f"{sha256(se)}  super_empty.img\n")
    print("ok: images/ and super_empty.img")


def sha_of_file_list(d):
    p = os.path.join(d, "restore.sha256")
    return table(p, "sum") if os.path.exists(p) else {}


def target(cmd):
    if cmd[0] in ("flash", "erase"):
        return cmd[1]
    if cmd[0] == "wipe-super":
        return "super"
    return None


def guard(steps):
    for _, cmd in steps:
        t = target(cmd)
        if t is None:
            continue
        base = re.sub(r"_[ab]$", "", t)
        if t not in ALLOW or base in NEVER or t in NEVER:
            sys.exit(f"refused: the plan writes {t}, which is not in the allow-list")


def fastboot(*a):
    return subprocess.run(["fastboot", *a], capture_output=True, text=True, timeout=30)


def preflight():
    """The phone in the bootloader, unlocked, one device. Prints product and current slot."""
    devs = subprocess.run(["fastboot", "devices"], capture_output=True, text=True).stdout.split("\n")
    devs = [d for d in devs if d.strip()]
    if len(devs) != 1:
        sys.exit(f"expected exactly one phone in fastboot, found {len(devs)}")
    v = {}
    for k in ("product", "unlocked", "current-slot", "is-userspace"):
        out = fastboot("getvar", k).stderr
        m = re.search(rf"^{k}:\s*(\S+)", out, re.M)
        v[k] = m[1] if m else "?"
    print(f"phone: product={v['product']} unlocked={v['unlocked']} slot={v['current-slot']} "
          f"fastbootd={v['is-userspace']}")
    if v["unlocked"] != "yes" or v["is-userspace"] == "yes":
        sys.exit("the phone must be in the bootloader (not fastbootd) with the bootloader unlocked")


def main():
    a = sys.argv[1:]
    if not a or a[0] not in ("make-super", "android-prep", "port", "android"):
        sys.exit(__doc__)
    root = build_root()
    if a[0] == "make-super":
        return make_super(root)
    if a[0] == "android-prep":
        return android_prep(root)
    dry, go, ksu = "--dry-run" in a, "--confirm-flash-the-phone" in a, "--ksu" in a
    if dry == go:
        sys.exit("pass exactly one of --dry-run and --confirm-flash-the-phone")
    errors = []
    steps = plan_port(root, errors) if a[0] == "port" else plan_android(root, errors, ksu)
    guard(steps)
    print("\nPartitions written or erased:", " ".join(sorted({target(c) for _, c in steps if target(c)})))
    print("\nCommands, in order:")
    mode = None
    for where, cmd in steps:
        if where != mode:
            print(f"# in the {where}" + (" (it reboots there by itself)" if where == "fastbootd" else ""))
            mode = where
        print("fastboot " + " ".join(cmd))
    if errors:
        sys.exit("\nNOT READY:\n  " + "\n  ".join(errors))
    if dry:
        print("\nDry run: every image is present and matches; nothing was sent to a phone.")
        return
    preflight()
    for _, cmd in steps:
        print("+ fastboot " + " ".join(cmd), flush=True)
        subprocess.run(["fastboot", *cmd], check=True)


if __name__ == "__main__":
    main()
