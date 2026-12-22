#!/usr/bin/env python3
"""Drives the donor's supplicant through firmware roams (run.sh builds and starts this). Each case is its own process
with its own simulated kernel and access points."""
import os, shlex, struct, sys, time
from concurrent.futures import ThreadPoolExecutor
sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from simkernel import *

DONOR, BIN, WORK = sys.argv[1:4]
only = sys.argv[4:]


def launch(work, preload):
    """preload: 0 without the fix, 1 with it, 2 with it and a libwpa that has another build ID."""
    x, lib = DONOR, "/vendor/lib64/libwpa.z.so"
    other = ""
    if preload == 2:
        b, bid = open(x + lib, "rb").read(), bytes.fromhex("eb722fe57583d75b107d35195457beb5")
        assert b.count(bid) == 1
        open(work + "/libwpa.z.so", "wb").write(b.replace(bid, bid[::-1]))
        other = f"--ro-bind {work}/libwpa.z.so {lib}"
    return shlex.split(f"bwrap --unshare-all --die-with-parent --tmpfs / --ro-bind {x}/system/system /system "
        f"--ro-bind {x}/vendor /vendor --ro-bind {x}/system/system/lib /lib --symlink /system/etc /etc "
        f"--ro-bind {BIN} /vendor/bin --dir /data/local/tmp --bind {work} /data/local/tmp --proc /proc --dev /dev "
        f"--tmpfs /tmp {other} --chdir /data/local/tmp") + \
        (["--setenv", "LD_PRELOAD", "/vendor/bin/libasteroids_wpa_roam_auth.so"] if preload else []) + \
        ["/vendor/bin/qemu", "/vendor/bin/donor_wpa", "-iwlan0", "-Dnl80211", "-c/data/local/tmp/wpa.conf", "-dd"]


def good(s, order="vendor-first", gap=0.0):
    """A roam the firmware authenticated: completed at once, never timed out, and the new keys really in use."""
    ap, keys = s.roam(order, replay=5, gap=gap)
    assert s.until(lambda: s.status().get("wpa_state") == "COMPLETED", 3), "not completed: %s" % s.status()
    st = s.status()
    assert st["bssid"] == ap.hex(":"), "wrong AP: %s" % st
    return ap, keys


def settle(s, t=13):
    time.sleep(max(0, s.t_roam + t - time.monotonic()))
    assert not s.disconnects(), "disconnected %s s after the roam" % s.disconnects()
    assert s.status().get("wpa_state") == "COMPLETED"


def rekeys(s, ap, keys, old):
    # The replay counter came with the roam (5): the same number again is a replay.
    assert s.group_rekey(ap, keys, 5, 1.5) == (False, False), "a replayed group key frame was accepted"
    assert s.group_rekey(ap, old, 6, 1.5) == (False, False), "a frame under the previous AP's keys was accepted"
    assert s.group_rekey(ap, keys, 6) == (True, True), "group rekey failed"
    assert s.group_rekey(ap, keys, 6, 1.5) == (False, False), "a replayed group key frame was accepted after a rekey"
    new = s.handshake(ap, 7)
    assert new, "4-way rekey failed"
    assert s.group_rekey(ap, new, 9) == (True, True), "group rekey after the 4-way rekey failed"
    assert s.group_rekey(ap, keys, 10, 1.5) == (False, False), "the keys from before the 4-way rekey still work"


def refused(change=None, order="vendor-first", why=None, **kw):
    """Not a usable authorization: the supplicant is not told so, and its own timeout stays in force."""
    def run(s):
        s.roam(order, change=change, **kw)
        time.sleep(1.5)
        st = s.status().get("wpa_state")
        assert st != "COMPLETED", "reported as authenticated"
        assert s.until(s.disconnects, 14), "the 10 s timeout is gone"
        assert 8.5 < s.disconnects()[0] - kw.get("gap", 0) < 13, "timeout after %s s" % s.disconnects()[0]
        if why:
            assert why in s.shim_log(), "log: " + s.shim_log()
        assert "roam: authenticated" not in s.shim_log()
    return run


def baseline(s):
    s.roam()
    time.sleep(1.5)
    assert s.status().get("wpa_state") == "ASSOCIATED"
    assert s.until(s.disconnects, 14) and 8.5 < s.disconnects()[0] < 13, "not reproduced: %s" % s.disconnects()


def other_build(s):
    baseline(s)
    assert "another build, off" in s.shim_log() and "roam: on" not in s.shim_log()


def vendor_first(s):
    old = s.keys
    ap, keys = good(s)
    rekeys(s, ap, keys, old)
    settle(s)


def roam_first(s):
    old = s.keys
    ap, keys = good(s, "roam-first", 0.05)
    rekeys(s, ap, keys, old)
    settle(s)


def back_and_forth(s):
    old = s.keys
    for i in range(6):
        ap, keys = good(s, ("vendor-first", "roam-first")[i % 2])
        assert s.group_rekey(ap, old, 6, 1) == (False, False)
        assert s.group_rekey(ap, keys, 6) == (True, True), "round %d" % i
        old = s.handshake(ap, 7, pmkid=False)   # the roam itself must have switched to this AP's PMK
        assert old, "4-way rekey, round %d" % i
    settle(s)


def host_handshake(s):
    """The firmware roamed but left the handshake to the supplicant."""
    for order in ("vendor-first", "roam-first"):
        ap, _ = s.roam(order, authorized=0)
        time.sleep(0.5)
        assert s.status().get("wpa_state") != "COMPLETED", "completed without a handshake"
        keys = s.handshake(ap, 1)
        assert keys and s.until(lambda: s.status().get("wpa_state") == "COMPLETED", 3), "handshake: " + order
        assert s.group_rekey(ap, keys, 3) == (True, True)
    settle(s)


def disconnected_between(s):
    """The connection ends between the two events: the late one must not bring it back."""
    s.roam("roam-first", gap=0.5, between=lambda: s.event(CMD["DISCONNECT"], attr(1, 0) + attr(3, IFINDEX) +
                                                          attr(54, struct.pack("<H", 3)) + attr(71, b"")))
    time.sleep(0.3)
    assert "roam: authenticated" not in s.shim_log()


def setv(k, v):
    return lambda d: d.update({k: v})


def dropv(*ks):
    return lambda d: [d.pop(k) for k in ks]


CASES = {  # name: (WPA3?, with roam_auth?, function)
    "without the fix: disconnect after 10 s": (1, 0, baseline),
    "without the fix, WPA2": (0, 0, baseline),
    "another libwpa: off, as without the fix": (1, 2, other_build),
    "WPA3, vendor event first": (1, 1, vendor_first),
    "WPA3, roam event first": (1, 1, roam_first),
    "WPA2, vendor event first": (0, 1, vendor_first),
    "WPA2, roam event first": (0, 1, roam_first),
    "WPA3, six roams": (1, 1, back_and_forth),
    "WPA3, handshake left to the host": (1, 1, host_handshake),
    "WPA2, handshake left to the host": (0, 1, host_handshake),
    "disconnected between the events": (1, 1, disconnected_between),
    "not authenticated, no handshake": (1, 1, refused(authorized=0, why="not authenticated by the firmware")),
    "no vendor event": (1, 1, refused(vendor=False)),
    "keys but status 0": (1, 1, refused(setv(4, b"\0"), why="not authenticated by the firmware")),
    "status 2": (1, 1, refused(setv(4, b"\2"), why="no authorization status")),
    "status missing": (1, 1, refused(dropv(4), why="no authorization status")),
    "another BSSID": (1, 1, refused(setv(1, bytes(6)), why="another roam's")),
    "another BSSID, roam event first": (1, 1, refused(setv(1, bytes(6)), "roam-first")),
    "another request IE": (1, 1, refused(setv(2, ie(0, SSID) + rsne(8, 0xc0)), why="another roam's")),
    "another response IE": (1, 1, refused(setv(3, ie(1, b"\x8c\x13")), why="another roam's")),
    "another interface": (1, 1, refused(setv("ifindex", 9))),
    "not from the kernel": (1, 1, refused(setv("pid", 4242))),
    "no replay counter": (1, 1, refused(dropv(5), why="no replay counter")),
    "short replay counter": (1, 1, refused(setv(5, bytes(4)), why="no replay counter")),
    "no KCK": (1, 1, refused(dropv(6), why="bad KCK")),
    "short KCK": (1, 1, refused(setv(6, b"\1" * 8), why="bad KCK")),
    "zero KCK": (1, 1, refused(setv(6, bytes(16)), why="bad KCK")),
    "no KEK": (1, 1, refused(dropv(7), why="bad KEK")),
    "long KEK": (1, 1, refused(setv(7, b"\1" * 65), why="bad KEK")),
    "multi-link": (1, 1, refused(setv(15, bytes(4)), why="multi-link")),
    "truncated": (1, 1, refused(setv("raw", b"\xff\0\1\0ab"), why="malformed")),
    "stale: events 3 s apart": (1, 1, refused(gap=3)),
}


def one(name):
    sae, fix, f = CASES[name]
    work = "%s/%02d" % (WORK, list(CASES).index(name))
    os.makedirs(work, exist_ok=True)
    s = Sim(work, launch, bool(sae), fix)
    try:
        s.connect()
        f(s)
        if fix == 1:
            assert "roam: on" in s.shim_log()
        assert s.p.poll() is None, "the supplicant died"
        return name, None
    except Exception as e:
        return name, "%s: %s (%s)" % (type(e).__name__, e, work)
    finally:
        s.close()


names = [n for n in CASES if not only or any(o in n for o in only)]
bad = 0
with ThreadPoolExecutor(int(os.environ.get("JOBS", "4"))) as ex:
    for name, err in ex.map(one, names):
        bad += err is not None
        print("%-4s %s%s" % ("FAIL" if err else "ok", name, ": " + err if err else ""), flush=True)
print("%d of %d passed" % (len(names) - bad, len(names)))
sys.exit(bool(bad))
