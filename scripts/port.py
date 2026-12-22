#!/usr/bin/env python3
"""The port's workflow from the laptop: the repo is the only place files are edited; the build PC builds from a copy
of it, and the phone gets the results through M1's USB network shell (m0net.py).

The build machine is BUILD_HOST in port.conf (port.conf.example): user@host over ssh, or "local".

    port sync                         repo -> build machine: the whole repo to BUILD_ROOT/repo, which the builds read
    port build <target>...            sync, then build on the PC from that copy: boot (build/assemble-boot.sh),
                                      asteroids (build/build-asteroids.sh: the components that changed and
                                      asteroids.img), android (platform/qcom/android/build-android-helpers.sh), or
                                      one component of asteroids.img by name (build/asteroids/<name>.sh: audio,
                                      gpu, display, ...), without making the image
    port deploy <part>...             puts built images on the phone: asteroids, android and the donor's system,
                                      vendor, sys_prod, chip_prod, preload and cust go into super
                                      (make-super.sh, write-super.sh), boot, init_boot and vendor_boot into their
                                      _b partitions; then reboots and waits for the desktop (--no-reboot to skip)
    port reboot                       reboots, waits for the desktop, prints M1's and the helpers' log lines
    port log                          the hmos-* kernel log lines
    port sh "<cmd>" [timeout]         a command in M1's root shell
    port hsh "<cmd>" [timeout]        a command in HarmonyOS's root as uid shell with a native access token (the
                                      asteroids_hsh service, a development aid): for power-shell, hidumper and
                                      other tools that refuse M1's tokenless shell; prints the output, exits with
                                      the command's status
    port put <local> <phone> | get <phone> <local>
    port screens [N] [out.png]        the newest panel captures, side by side
    port snap [out.jpeg]              one full-size screenshot through HarmonyOS's own snapshot_display (display
                                      manager and render_service, as the screenshot tile; run through hsh, whose
                                      token has CAPTURE_SCREEN), fetched to the laptop
    port backup <out.tar>             on the build machine (local): the inputs that can't be downloaded again
                                      (build/backup-inputs.txt), checked, into one tar to copy off-disk; no secrets
    port anco-stage [--dry-run] [--no-reboot]
                                      the Android container's staged files on /data back after a wipe
                                      (scripts/anco-stage.sh): preset image, gapps, DroiTong, then a reboot if
                                      needed and anco-check; each step skipped when in place; no downloads
    port check                        host-side checks of the built tree (scripts/check.py), no phone
    port flash <args>                 scripts/flash.py: make-super, android-prep, port|android --dry-run, and the
                                      real flash (--confirm-flash-the-phone); see docs/flashing.md
"""
import os
import shlex
import subprocess
import sys
import time

R = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(R, "scripts"))
import m0net  # noqa: E402



def conf():
    """BUILD_HOST and BUILD_ROOT from port.conf, overridden by the environment. No defaults: port.conf is required, so
    nothing builds in (or `port sync` empties the repo/ of) a tree nobody named."""
    p = os.path.join(R, "port.conf")
    if not os.path.exists(p):
        sys.exit(f"no {p}: copy port.conf.example to port.conf and set BUILD_HOST and BUILD_ROOT")
    c = {"BUILD_HOST": "", "BUILD_ROOT": "", "ASTEROIDS_ROOT_CA": ""}
    for line in open(p):
        k, _, v = line.strip().partition("=")
        if k in c and v:
            c[k] = v.strip().strip('"')
    c = {k: os.environ.get(k) or v for k, v in c.items()}
    for k, v in c.items():
        if not v and k != "ASTEROIDS_ROOT_CA":
            sys.exit(f"{k} is not set in {p}")
    return c


# Trees port must never write to: the frozen reference build tree (read-only since 2026-12-16).
PROTECTED = ("harmony-build-ref",)


def guard_root():
    """Refuses a BUILD_ROOT that is, or resolves to, a protected tree, the home directory or /."""
    b = CONF["BUILD_ROOT"].rstrip("/")
    if LOCAL:
        home = os.path.expanduser("~")
        path = os.path.realpath(os.path.join(home, b))
        if path in (home, "/") or os.path.basename(path) in PROTECTED or not os.path.isdir(path):
            sys.exit(f"refusing BUILD_ROOT {b} ({path}): protected, home, / or not a directory")
    elif not b or b in ("~", "/", ".") or os.path.basename(os.path.normpath(b)) in PROTECTED:
        sys.exit(f"refusing BUILD_ROOT {b}")


CONF = conf()
PC, B = CONF["BUILD_HOST"], CONF["BUILD_ROOT"]
LOCAL = PC == "local"
OUT = os.path.join(R, "out")
SUPER = ["system", "vendor", "sys_prod", "chip_prod", "preload", "cust", "asteroids", "android"]
# Built image -> path on the PC.
IMAGES = {"asteroids": "m2/asteroids.img", "android": "android-b/android.img",
          "boot": "src/out/images-m1/boot.img", "init_boot": "src/out/images-m1/init_boot.img",
          "vendor_boot": "src/out/images-m1/vendor_boot.img"}
# The donor's partitions, unmodified (build/unpack-donor.sh); written once, on the first install.
DONOR = "donor/pura70proplus-7.0.0.107"
IMAGES.update({p: f"{DONOR}/images/{p}.img" for p in ("system", "vendor", "sys_prod", "chip_prod", "cust")})
IMAGES["preload"] = f"{DONOR}/preload-pkg/x/preload.img"
BUILDS = {"boot": "bash repo/build/assemble-boot.sh", "asteroids": "bash repo/build/build-asteroids.sh",
          "android": "bash repo/platform/qcom/android/build-android-helpers.sh"}


def run(*cmd, **kw):
    print("+", " ".join(cmd) if len(" ".join(cmd)) < 160 else " ".join(cmd)[:157] + "...", flush=True)
    return subprocess.run(cmd, check=True, **kw)


def on_pc(cmd, check=True, **kw):
    """Runs a shell command on the build machine in BUILD_ROOT, with HARMONY_BUILD set to it."""
    guard_root()
    ca = CONF["ASTEROIDS_ROOT_CA"]
    cmd = f'cd {B} && export HARMONY_BUILD="$PWD" && ' + (f"export ASTEROIDS_ROOT_CA={shlex.quote(ca)} && " if ca else "") + cmd
    if LOCAL:
        return subprocess.run(["bash", "-c", cmd], cwd=os.path.expanduser("~"), check=check, **kw)
    return subprocess.run(["ssh", PC, cmd], check=check, **kw)


def phone(cmd, timeout=30):
    return m0net.sh(cmd, timeout)


def hsh(cmd, timeout=60):
    """Runs cmd through the asteroids_hsh init service (common/init/asteroids-dev.cfg), which has the native token M1's
    shell lacks. One at a time: the script and its output are fixed files in HarmonyOS's /data/local/tmp."""
    d = "/hmos-root/data/local/tmp"
    phone(f"rm -f {d}/asteroids-hsh.txt; cat > {d}/asteroids-hsh.sh <<'ASTEROIDS_HSH'\n{cmd}\n"
          f"echo \"__hsh_rc=$?\"\nASTEROIDS_HSH\nchroot /hmos-root /system/bin/begetctl start_service asteroids_hsh",
          15)
    t0 = time.time()
    while True:
        out = phone(f"cat {d}/asteroids-hsh.txt 2>/dev/null", 15)
        m = out.rsplit("__hsh_rc=", 1)
        if len(m) == 2:
            sys.stdout.write(m[0])
            return int(m[1].split()[0])
        if time.time() - t0 > timeout:
            sys.stdout.write(out)
            sys.exit("hsh: timed out (is asteroids_hsh in the image? begetctl start_service asteroids_hsh)")
        time.sleep(0.5)


def sync():
    guard_root()
    files = subprocess.run(["git", "-C", R, "ls-files", "-z", "--cached", "--others", "--exclude-standard"],
                           capture_output=True, check=True).stdout
    # The copy is the working tree, not HEAD: say so when they differ, as the images then don't match any commit.
    local = subprocess.run(["git", "-C", R, "status", "--porcelain"], capture_output=True, text=True).stdout.splitlines()
    if local:
        print(f"note: {len(local)} uncommitted or untracked file(s) go into this build:", *local[:10],
              *(["..."] if len(local) > 10 else []), sep="\n  ", file=sys.stderr)
    names = [f for f in files.decode().split("\0") if f and os.path.isfile(os.path.join(R, f))]
    import tempfile
    # The list goes to tar as a file: written to its stdin while its output isn't read yet, both can block (pipes
    # shrink to one page when the user's pipe buffers run short).
    with tempfile.NamedTemporaryFile() as lst:
        lst.write("\0".join(names).encode())
        lst.flush()
        tar = subprocess.Popen(["tar", "-C", R, "--null", "-T", lst.name, "-cz"], stdout=subprocess.PIPE)
        on_pc("rm -rf repo.new && mkdir -p repo.new && tar -xz -C repo.new && rm -rf repo && mv repo.new repo",
              stdin=tar.stdout)
        tar.stdout.close()
        if tar.wait():
            sys.exit("tar failed")
    print(f"{len(names)} files in {B}/repo")


def build(targets):
    comps = sorted(f[:-3] for f in os.listdir(os.path.join(R, "build", "asteroids")) if f.endswith(".sh") and f != "lib.sh")
    for t in targets:
        if t not in BUILDS and t not in comps:
            sys.exit(f"unknown target {t} (one of {', '.join(list(BUILDS) + comps)})")
    sync()
    for t in targets:
        log = f"/tmp/port-build-{t}.log"
        cmd = BUILDS.get(t, f"bash repo/build/build-asteroids.sh {t}")
        r = on_pc(f"({cmd}) > {log} 2>&1; rc=$?; tail -5 {log}; exit $rc", check=False)
        if r.returncode:
            sys.exit(f"build {t} failed (log on the build machine: {log})")


def fetch(part):
    os.makedirs(os.path.join(OUT, "super"), exist_ok=True)
    local = os.path.join(OUT, "super", f"{part}.img")
    if LOCAL:
        run("cp", os.path.join(os.path.expanduser("~"), B, IMAGES[part]), local)
    else:
        run("scp", "-q", f"{PC}:{B}/{IMAGES[part]}", local)
    return local


def wait_desktop(since):
    """Waits for after-boot.sh's 'desktop up' from a boot newer than `since` (phone uptime, s)."""
    deadline = time.time() + 300
    while time.time() < deadline:
        time.sleep(5)
        try:
            o = phone("cut -d' ' -f1 /proc/uptime; dmesg | grep -c 'hmos-after-boot: desktop up'", 8).split()
        except OSError:
            continue
        if len(o) == 2 and float(o[0]) < since + 600 and o[1] != "0":
            return float(o[0])
    sys.exit("no 'desktop up' within 5 minutes")


def reboot():
    phone("sync; chroot /hmos-root /system/bin/param set ohos.startup.powerctrl reboot", 8)
    time.sleep(15)
    up = wait_desktop(0)
    print(f"desktop up (uptime {up:.0f} s)")
    log()


def log():
    print(phone("dmesg | grep 'hmos-m1:' | grep -v 'modprobe .* failed'; cat /data/local/tmp/asteroids-boot.log", 15), end="")


def deploy(parts, reboot_after=True):
    boot = [p for p in parts if p in ("boot", "init_boot", "vendor_boot")]
    sup = [p for p in parts if p in SUPER]
    if len(boot) + len(sup) != len(parts):
        sys.exit(f"parts: {', '.join(list(IMAGES))}")
    if sup:
        run(os.path.join(R, "common/m1/super/make-super.sh"))
        d = "/data/local/tmp/super"
        phone(f"rm -rf {d}; mkdir -p {d}")
        for f in ("out/super/super-head.img", "out/super/layout.txt", "common/m1/super/write-super.sh"):
            m0net.put(os.path.join(R, f), f"{d}/{os.path.basename(f)}")
        for p in sup:
            m0net.put(fetch(p), f"{d}/{p}.img")
        o = phone(f"sh {d}/write-super.sh {d} {' '.join(sup)}; echo rc=$?; rm -rf {d}", 900)
        print(o, end="")
        if "rc=0" not in o:
            sys.exit("write-super.sh failed")
    for p in boot:
        local = fetch(p)
        m0net.put(local, f"/data/local/tmp/{p}.img")
        o = phone(f"""set -e; n={p}_b; dev=
            for u in /sys/class/block/*/uevent; do grep -q "^PARTNAME=$n$" $u && dev=/dev/$(basename $(dirname $u)); done
            f=/data/local/tmp/{p}.img; dd if=$f of=$dev bs=1M conv=fsync 2>/dev/null; sync
            [ "$(head -c $(stat -c %s $f) $dev | sha256sum | cut -c1-64)" = "$(sha256sum < $f | cut -c1-64)" ] &&
                echo "$n ($dev) written and checked"; rm $f""", 120)
        print(o, end="")
        if "checked" not in o:
            sys.exit(f"writing {p} failed")
    if reboot_after:
        reboot()


def screens(n="6", out="/tmp/screens.png"):
    run(os.path.join(R, "scripts/screens.sh"), n, out)


def snap(out="/tmp/snap.jpeg"):
    """A screenshot the way HarmonyOS takes one: snapshot_display (DMS GetDisplaySnapshot) as asteroids_hsh, then the
    JPEG fetched and deleted from the phone."""
    f = "/data/local/tmp/asteroids-snap.jpeg"
    rc = hsh(f"rm -f {f}; snapshot_display -f {f}", 30)
    if rc:
        sys.exit(f"snap: snapshot_display failed ({rc})")
    m0net.get("/hmos-root" + f, out)
    phone(f"rm -f /hmos-root{f}", 10)
    print(out)


def backup(out):
    """Packs the inputs listed in build/backup-inputs.txt (cache and build tree), each checked against its sha256,
    with the list itself, into one uncompressed tar: cache/<name>, tree/<path>, backup-inputs.txt."""
    import tempfile
    if not LOCAL:
        sys.exit("port backup runs where the build tree is (BUILD_HOST=local)")
    guard_root()
    out = os.path.abspath(out)
    if os.path.exists(out):
        sys.exit(f"{out} exists")
    home = os.path.expanduser("~")
    where = {"cache": os.environ.get("FETCH_CACHE") or os.path.join(home, "harmony-cache", "files"),
             "tree": os.path.join(home, B)}
    lst = os.path.join(R, "build", "backup-inputs.txt")
    with tempfile.TemporaryDirectory() as t:
        sums = []
        for line in open(lst):
            if line.startswith("#") or not line.strip():
                continue
            w, path, sha, size = line.split()
            src = os.path.join(where[w], path)
            if os.path.getsize(src) != int(size):
                sys.exit(f"{src}: size differs from {lst}")
            dst = os.path.join(t, w, path)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            os.symlink(os.path.realpath(src), dst)
            sums.append(f"{sha}  {w}/{path}\n")
        open(os.path.join(t, "SHA256SUMS"), "w").writelines(sums)
        print(f"checking {len(sums)} files", flush=True)
        subprocess.run(["sha256sum", "-c", "--quiet", "SHA256SUMS"], cwd=t, check=True)
        run("cp", lst, os.path.join(t, "backup-inputs.txt"))
        run("tar", "-chf", out, "-C", t, "SHA256SUMS", "backup-inputs.txt", "cache", "tree")
    print(f"{out}: {os.path.getsize(out) / 1e9:.1f} GB; restore: tar -xf, sha256sum -c SHA256SUMS, cache/ into FETCH_CACHE, "
          "tree/ into the build tree")


def main():
    a = sys.argv[1:]
    if not a:
        sys.exit(__doc__)
    c, a = a[0], a[1:]
    if c == "sync":
        sync()
    elif c == "build":
        build(a)
    elif c == "deploy":
        deploy([p for p in a if p != "--no-reboot"], "--no-reboot" not in a)
    elif c == "reboot":
        reboot()
    elif c == "log":
        log()
    elif c == "sh":
        print(phone(a[0], int(a[1]) if len(a) > 1 else 30), end="")
    elif c == "hsh":
        sys.exit(hsh(a[0], int(a[1]) if len(a) > 1 else 60))
    elif c == "put":
        m0net.put(a[0], a[1])
    elif c == "get":
        m0net.get(a[0], a[1])
    elif c == "screens":
        screens(*a)
    elif c == "snap":
        snap(*a)
    elif c == "backup" and len(a) == 1:
        backup(a[0])
    elif c == "anco-stage":
        sys.exit(subprocess.run(["bash", os.path.join(R, "scripts", "anco-stage.sh")] + a).returncode)
    elif c == "check":
        sys.exit(subprocess.run([sys.executable, "-I", os.path.join(R, "scripts", "check.py"),
                                 os.path.join(os.path.expanduser("~"), B) if LOCAL else B] + a).returncode)
    elif c == "flash":
        sys.exit(subprocess.run([sys.executable, "-I", os.path.join(R, "scripts", "flash.py")] + a).returncode)
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
