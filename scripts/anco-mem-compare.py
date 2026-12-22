#!/usr/bin/env python3
"""Compares dmabuf-ledger snapshots (scripts/phone-tools/dmabuf-ledger.c) by dma-buf identity (gaps L6, L22).

    anco-mem-compare.py [--tolerance MB] snap...     snapshots of the SAME screen state, one per pass, in order
    anco-mem-compare.py --self-test

A pass: the same videos in the same order, Home, 30 s idle, ledger. Every render_service GPU import falls in one class:
    copy-pool    a live slot of our converter's copy table (the broker maps it and it carries the video marker)
    broker       held by anco_service_broker, but not a copy slot (an RGB window buffer handed on, a stale copy handle)
    elsewhere    not in the broker; some other process holds it (the guest, composer_host, an app)
    rs-only      no descriptor, mapping or KGSL entry in any other process
    unknown      the broker's buffer couldn't be read, so pool or not is undecided
A class says who holds a buffer when the snapshot is taken. It does not say why render_service keeps it.

The verdict needs 4 passes, one boot and unchanged pids. It judges the steps after the first pass (warm-up):
    growing       the last three passes each grew by more than the tolerance
    plateau       no pass after the first exceeds it by more than the tolerance
    inconclusive  anything else, or too few passes
"""
import sys

CLASSES = ("copy-pool", "broker", "elsewhere", "rs-only", "unknown")
MB = 1048576


def load(text, name="-"):
    head, bufs, ended = {}, {}, False
    for line in text.splitlines():
        f = line.split()
        if not f:
            continue
        if f[0] == "H" and len(f) >= 3:
            head[f[1]] = " ".join(f[2:])
        elif f[0] == "B" and len(f) == 10:
            v = [int(x) for x in f[1:]]
            bufs[v[0]] = dict(zip(("size", "refs", "kgsl", "rs", "broker", "copy", "frames", "others"), v[1:]))
        elif f[0] == "E":
            ended = True
    if not ended or "rs" not in head:
        raise SystemExit(f"{name}: not a complete ledger")
    return head, bufs


def klass(b):
    if b["broker"]:
        return "copy-pool" if b["copy"] == 1 else "unknown" if b["copy"] < 0 else "broker"
    return "elsewhere" if b["others"] else "rs-only"


def imports(bufs):
    return {i: b for i, b in bufs.items() if b["kgsl"]}


def total(bufs):
    return sum(b["size"] for b in bufs.values()) / MB


def verdict(totals, tolerance):
    if len(totals) < 4:
        return "inconclusive (fewer than 4 passes)"
    steps = [b - a for a, b in zip(totals, totals[1:])]
    if all(s > tolerance for s in steps[-3:]):
        return "growing"
    if max(totals[1:]) - totals[0] <= tolerance:
        return "plateau"
    if len(totals) >= 5 and max(totals[2:]) - totals[1] <= tolerance:
        return "plateau (after a warm-up pass)"
    return "inconclusive"


def compare(snaps, tolerance, out=print):
    first = snaps[0][0]
    for h, _ in snaps[1:]:
        if (h["rs"], h.get("broker")) != (first["rs"], first.get("broker")) or float(h["uptime"]) < float(first["uptime"]):
            raise SystemExit(f"{h.get('label')}: render_service or the broker restarted: not comparable")
    previous, seen = None, set()
    for h, bufs in snaps:
        imp = imports(bufs)
        by = {c: {i: b for i, b in imp.items() if klass(b) == c} for c in CLASSES}
        out(f"{h.get('label')} at {h['uptime']} s: {len(imp)} imports {total(imp):.1f} MiB | " +
            ", ".join(f"{c} {len(by[c])} ({total(by[c]):.1f})" for c in CLASSES if by[c]) +
            f" | render_service RSS {int(h['rssKb']) // 1024} MiB")
        pool = {i: b for i, b in bufs.items() if b["copy"] == 1}
        idle = {i: b for i, b in pool.items() if not b["kgsl"]}
        out(f"    converter pool: {len(pool)} slots {total(pool):.1f} MiB, {len(idle)} not imported by render_service")
        if h.get("unreadable", "0") != "0":
            out(f"    WARNING: {h['unreadable']} entries without an identity were skipped")
        if previous is not None:
            new = {i: b for i, b in imp.items() if i not in previous}
            gone = {i: b for i, b in previous.items() if i not in imp}
            moved = {}
            for i in imp.keys() & previous.keys():
                a, b = klass(previous[i]), klass(imp[i])
                if a != b:
                    moved[a, b] = moved.get((a, b), 0) + 1
            out(f"    since the last: +{len(new)} ({total(new):.1f}) -{len(gone)} ({total(gone):.1f}), "
                f"{len(new.keys() & seen)} re-imported" +
                "".join(f", {n} {a} -> {b}" for (a, b), n in sorted(moved.items())))
        seen |= imp.keys()
        previous = imp
    out(f"tolerance {tolerance} MiB")
    out(f"all imports: {verdict([total(imports(b)) for _, b in snaps], tolerance)}")
    for c in CLASSES:
        t = [total({i: b for i, b in imports(s).items() if klass(b) == c}) for _, s in snaps]
        if any(t):
            out(f"{c}: {verdict(t, tolerance)} ({', '.join(f'{x:.1f}' for x in t)})")


def self_test():
    def snap(n, rows, rs=1):
        return load(f"H label p{n}\nH uptime {n}\nH rs {rs}\nH broker 2\nH rssKb 1024\nH unreadable 0\n" +
                    "".join("B " + " ".join(map(str, r)) + "\n" for r in rows) + "E\n")
    # ino size refs kgsl rs broker copy frames others
    pool = (1, 8 * MB, 5, 1, 1, 2, 1, 30, 0)
    rgb = (2, 8 * MB, 5, 1, 1, 1, 0, 0, 2)
    app = (3, 8 * MB, 5, 1, 1, 0, 0, 0, 1)
    unread = (4, 8 * MB, 5, 1, 1, 1, -1, 0, 0)
    unimported = (5, 8 * MB, 2, 0, 0, 2, 1, 0, 0)

    def only(i):
        return (i, 8 * MB, 2, 1, 1, 0, 0, 0, 0)
    _, b = snap(1, [pool, rgb, app, unread, unimported, only(6)])
    assert [klass(b[i]) for i in (1, 2, 3, 4, 6)] == ["copy-pool", "broker", "elsewhere", "unknown", "rs-only"]
    assert set(imports(b)) == {1, 2, 3, 4, 6}
    text = []
    compare([snap(n, [pool] + [only(10 + k) for k in range(n)]) for n in range(1, 5)], 4, text.append)
    assert "copy-pool: plateau (8.0, 8.0, 8.0, 8.0)" in text and any(t.startswith("rs-only: growing") for t in text)
    # Same total, but a slot was evicted: its buffer moves class and a new one takes its place.
    text = []
    compare([snap(1, [pool]), snap(2, [only(1), (7,) + pool[1:]])], 4, text.append)
    assert any("+1 (8.0) -0 (0.0)" in t and "1 copy-pool -> rs-only" in t for t in text)
    assert verdict([100, 100, 100], 4).startswith("inconclusive") and verdict([100, 101, 99, 102], 4) == "plateau"
    assert verdict([100, 140, 141, 140, 142], 4) == "plateau (after a warm-up pass)"
    assert verdict([100, 100, 100, 140], 4) == "inconclusive" and verdict([1, 11, 21, 31], 4) == "growing"
    for bad in (lambda: load("H rs 1\nB 1\n"), lambda: compare([snap(1, [pool]), snap(2, [pool], rs=9)], 4, text.append)):
        try:
            bad()
        except SystemExit:
            continue
        raise AssertionError("accepted")
    print("ok")


if __name__ == "__main__":
    args = sys.argv[1:]
    if args == ["--self-test"]:
        self_test()
        sys.exit()
    tol = 16.0
    if args[:1] == ["--tolerance"]:
        tol, args = float(args[1]), args[2:]
    if not args:
        sys.exit(__doc__)
    compare([load(open(a).read(), a) for a in args], tol)
