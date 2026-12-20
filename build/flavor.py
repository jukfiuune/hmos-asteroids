#!/usr/bin/env python3
"""The build flavor: ASTEROIDS_FLAVOR=dev (the default) or user, read from the environment by build-asteroids.sh and
assemble-boot.sh (`ASTEROIDS_FLAVOR=user ./port build asteroids boot`). dev is the port as it is developed, with every
way in and every test aid. user leaves out what only development needs; this file is the one list of it (docs/gaps.md
S2, F6). A user build writes beside the dev one, never over it: m2/asteroids-user.img and src/out/images-m1-user/.

    flavor.py asteroids <root> <labels>   the assembled asteroids tree, edited in place (and its labels file)
    flavor.py m1-init <in> <out>          M1's init (common/m1/init) for init_boot.img

Every edit must find what it edits, or the build stops: a change to the files below must be made here too.
"""
import json
import os
import shutil
import sys

# asteroids.img: test binaries and scripts, and the init services that run them.
REMOVE = [
    "init/asteroids-dev.cfg",                       # asteroids_hsh: shell with a system_core token (./port hsh)
    "system/bin/native_system_audio_check",         # asteroids_audio_check, asteroids_audio_tone
    "system/bin/native_audio_rec_check",            # asteroids_audio_rec, asteroids_audio_rec_call
    "system/bin/native_sensor_check",               # asteroids_sensor_check
    "system/bin/capture_scanout",                   # asteroids_capture: the panel capture loop
    "boot/svc/capture.sh",
    "boot/svc/bundle-install.sh",                   # asteroids_bundle: installs staged HAPs as system
    "bin/tap",                                      # touch and key injection
    "bin/ssc_probe",                                # reads the sensors directly
    "boot/wake.sh",                                 # power key and unlock swipe, for tests
    "boot/shell.sh",                                # a root shell on the USB serial port
    "boot/blackbox.sh",                             # root logger switched on by /data/asteroids/blackbox
    "stress",                                       # the UI stress test
]
SERVICES = {
    "init/asteroids-desktop.cfg": ["asteroids_audio_check", "asteroids_audio_tone", "asteroids_audio_rec",
                                   "asteroids_audio_rec_call", "asteroids_sensor_check", "asteroids_bundle"],
    "init/asteroids-common.cfg": ["asteroids_capture"],
}
# (file, exact text, replacement)
EDITS = [
    ("boot/prep.sh", "[ -f /data/asteroids/m2-test.sh ] && . /data/asteroids/m2-test.sh\n", ""),
    ("vendor/etc/param/asteroids.para", "const.security.developermode.state=true\n",
     "const.security.developermode.state=false\n"),
    ("vendor/etc/param/asteroids.para", "const.debuggable=1\n", "const.debuggable=0\n"),
]
# M1's init: the root shells on USB (serial and TCP 2323) and the /data/asteroids hooks it acts on as root.
M1_EDITS = [
    ("setsid sh -c 'while true; do sh -l </dev/ttyGS0 >/dev/ttyGS0 2>&1; sleep 1; done' &\n"
     'log "serial shell on ttyGS0"\n', 'log "user build: no serial shell"\n'),
    ("setsid sh -c 'while true; do nc -lk -s fe80::a5:7eff:fe00:1%m1link -p 2323 -e sh; sleep 1; done' </dev/null >/dev/null 2>&1 &\n"
     'log "network shell on [fe80::a5:7eff:fe00:1%m1link]:2323"\n', 'log "user build: no network shell"\n'),
    ("if [ -e /data/asteroids/hold ]; then\n"
     '    log "waiting for /tmp/m1-go (touch it from the serial shell)"\n'
     "    while [ ! -e /tmp/m1-go ]; do sleep 1; done\n"
     "fi\n", ""),
    ("[ -e /data/asteroids/blackbox ] && setsid /asteroids/bin/busybox sh /asteroids/boot/blackbox.sh </dev/null >/dev/null 2>&1 &\n", ""),
]


def edit(text, old, new, where):
    if text.count(old) != 1:
        sys.exit(f"flavor.py: {where}: expected exactly one {old.splitlines()[0]!r}")
    return text.replace(old, new)


def asteroids(root, labels):
    gone = []
    for p in REMOVE:
        f = os.path.join(root, p)
        if not os.path.lexists(f):
            sys.exit(f"flavor.py: {p} is not in the tree")
        shutil.rmtree(f) if os.path.isdir(f) and not os.path.islink(f) else os.remove(f)
        gone.append(p)
    for cfg, names in SERVICES.items():
        f = os.path.join(root, cfg)
        c = json.load(open(f))
        have = [s["name"] for s in c["services"]]
        missing = set(names) - set(have)
        if missing:
            sys.exit(f"flavor.py: {cfg}: no service {', '.join(sorted(missing))}")
        c["services"] = [s for s in c["services"] if s["name"] not in names]
        with open(f, "w") as out:
            json.dump(c, out, indent=4)
            out.write("\n")
    for p, old, new in EDITS:
        f = os.path.join(root, p)
        t = edit(open(f).read(), old, new, p)
        open(f, "w").write(t)
    keep = [l for l in open(labels) if not any(l.split()[1] == g or l.split()[1].startswith(g + "/") for g in gone)]
    open(labels, "w").writelines(keep)


def m1_init(src, dst):
    t = open(src).read()
    for old, new in M1_EDITS:
        t = edit(t, old, new, "common/m1/init")
    open(dst, "w").write(t)
    os.chmod(dst, 0o755)


if __name__ == "__main__":
    a = sys.argv[1:]
    if a[:1] == ["asteroids"] and len(a) == 3:
        asteroids(a[1], a[2])
    elif a[:1] == ["m1-init"] and len(a) == 3:
        m1_init(a[1], a[2])
    else:
        sys.exit(__doc__)
