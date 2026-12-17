#!/usr/bin/env python3
"""Summary of a scripts/gfx-measure.sh run: scripts/gfx-summary.py recordings/gfx/<stamp> [gesture...]

Per gesture, during the animations only (frames closer than 100 ms to the previous one):
- present: render_service's own present timestamps (hidumper "composer fps"), intervals in refresh periods
- vblank: drm_vblank_event spacing (the panel's real refresh period while animating)
- RS: RSUniRenderThread RenderFrame and RSMainThread slice durations (trace_marker, graphic tag)
- GPU: per KGSL context, GPU execution time per submission (adreno_cmdbatch_retired retire-start, 19.2 MHz ticks),
  GPU busy share per frame, GPU clock (devfreq cur_freq samples every 50 ms and kgsl_gpu_frequency events)
- CPU: policy clocks while animating, and the threads of render_service, composer_host, SceneBoard by CPU time
"""
import collections
import os
import re
import statistics
import sys

ROOT = sys.argv[1]
GESTURES = sys.argv[2:] or sorted(d for d in os.listdir(ROOT) if os.path.isdir(os.path.join(ROOT, d)))
EV = re.compile(r"^\s*(.+?)-(\d+)\s+(?:\(\s*[\d-]+\)\s+)?\[(\d+)\]\s+\S+\s+([\d.]+): (\w+): (.*)$")
MARK = re.compile(r"^([BEC])\|(\d+)\|(?:H:)?([^|]*)")
TICK = 19.2e6


def pct(xs, p):
    xs = sorted(xs)
    return xs[min(len(xs) - 1, int(len(xs) * p))] if xs else float("nan")


def stats(xs, unit="ms"):
    if not xs:
        return "n=0"
    return f"n={len(xs)} p50 {pct(xs, .5):.2f} p90 {pct(xs, .9):.2f} max {max(xs):.2f} {unit}"


def summary(g):
    d = os.path.join(ROOT, g)
    print(f"\n### {g}")
    runs = [l.split() for l in open(f"{d}/runs.txt")]
    t0, t1 = float(runs[0][2]), float(runs[-1][1])

    # Parse the trace.
    vbl, freq, gpu, slices, sw = [], [], [], [], collections.defaultdict(float)
    stacks = collections.defaultdict(list)
    last_switch = {}
    switches = []
    for line in (open(f"{d}/trace.txt", errors="replace") if os.path.exists(f"{d}/trace.txt") else []):
        m = EV.match(line)
        if not m:
            continue
        comm, tid, cpu, t, ev, args = m.group(1), int(m.group(2)), int(m.group(3)), float(m.group(4)), m.group(5), m.group(6)
        if ev == "drm_vblank_event":
            vbl.append(t)
        elif ev == "kgsl_gpu_frequency":
            f = re.search(r"gpu_freq=(\d+)", args)
            if f:
                freq.append((t, int(f.group(1)) // 1000))  # kHz -> MHz
        elif ev == "adreno_cmdbatch_retired":
            f = dict(re.findall(r"(\w+)=(\S+)", args))
            try:
                gpu.append((t, int(f["ctx"]), (int(f["retire"]) - int(f["start"])) / TICK * 1000))
            except (KeyError, ValueError):
                pass
        elif ev == "tracing_mark_write" and comm != "<...>" or ev == "tracing_mark_write":
            mm = MARK.match(args)
            if not mm:
                continue
            kind, name = mm.group(1), mm.group(3)
            if kind == "B":
                stacks[tid].append((name, t, comm))
            elif kind == "E" and stacks[tid]:
                name, start, c = stacks[tid].pop()
                slices.append((c, tid, start, t, len(stacks[tid]), name))
        elif ev == "sched_switch":
            f = re.search(r"prev_comm=(.+?) prev_pid=(\d+) .*prev_state=(\S+) ==> next_comm=(.+?) next_pid=(\d+)", args)
            if f:
                p, n = int(f.group(2)), int(f.group(5))
                switches.append((t, cpu, p, n))
                if cpu in last_switch:
                    lt, lp, lc = last_switch[cpu]
                    sw[(lc, lp)] += t - lt
                last_switch[cpu] = (t, n, f.group(4))

    # Present timestamps (ns, CLOCK_MONOTONIC like the trace clock here).
    # Present timestamps are CLOCK_MONOTONIC; runs.txt is /proc/uptime (boottime, counts suspend): clock_offset
    # (written by gfx-trace-phone.sh) is boottime - monotonic. The trace's clock matches monotonic here.
    off = float(open(f"{d}/clock_offset").read()) if os.path.exists(f"{d}/clock_offset") else 0.0
    pres = sorted(int(x) / 1e9 + off for x in re.findall(r"^\s*(\d{10,})\s*$", open(f"{d}/present.txt").read(), re.M))
    pres = [p for p in pres if t0 - 0.5 <= p <= t1 + 0.5]
    vp = [b - a for a, b in zip(vbl, vbl[1:]) if b - a < 0.1]
    period = statistics.median(vp) if vp else None
    print(f"window {t1 - t0:.1f} s, {len(runs) - 1} runs; vblank events {len(vbl)}, "
          f"period while running {1000 * period:.2f} ms" if period else "no vblank events")
    if vp:
        hz = collections.Counter(round(1 / x / 10) * 10 for x in vp)
        print("  vblank rate share:", ", ".join(f"{k} Hz {100 * v // len(vp)}%" for k, v in hz.most_common(4)))
    iv = [b - a for a, b in zip(pres, pres[1:]) if b - a < 0.1]
    if iv:
        ms = [1000 * x for x in iv]
        print(f"present intervals (animating, <100 ms): {stats(ms)}; frames {len(iv)} in {sum(iv):.2f} s = "
              f"{len(iv) / sum(iv):.0f} fps")
        # The refresh period while animating: the shortest common present interval (vblank events are sparse and
        # mix the idle 60 Hz with the 120 Hz of the animation).
        fp = pct(iv, .1)
        if fp:
            k = collections.Counter(min(4, max(1, round(x / fp))) for x in iv)
            print("  in refresh periods: " + ", ".join(f"{p}{'+' if p == 4 else ''}x {k[p]} ({100 * k[p] // len(iv)}%)"
                                                     for p in (1, 2, 3, 4)))
        worst = []
        for i, a in enumerate(pres):
            j = i
            while j < len(pres) and pres[j] - a < 0.25 and (j == i or pres[j] - pres[j - 1] < 0.1):
                j += 1
            if j < len(pres) and pres[j] - a >= 0.25 and all(pres[k + 1] - pres[k] < 0.1 for k in range(i, j)):
                worst.append((j - i - 1) / 0.25)
        if worst:
            print(f"  fps over 250 ms windows while animating: worst {min(worst):.0f}, p10 {pct(worst, .1):.0f}")
        print(f"  (render_service keeps only its last ~{len(pres)} present records: the last runs)")
    else:
        print(f"present timestamps in window: {len(pres)} (none usable)")

    # RS slices.
    def sl(thread_prefix, name_prefix):
        return [1000 * (s[3] - s[2]) for s in slices if s[0].startswith(thread_prefix) and s[5].startswith(name_prefix)
                and t0 <= s[2] <= t1]
    print("RS RenderFrame:", stats(sl("RSUniRenderThre", "RenderFrame")))
    rtids = {s[1] for s in slices if s[0].startswith("RSUniRenderThre")}
    run, on = [], {}
    for t, cpu, p, n in switches:
        if n in rtids:
            on[n] = (t, cpu)
        if p in rtids and p in on:
            run.append((on[p][0], t, on[p][1])); del on[p]
    frames = [(s[2], s[3]) for s in slices if s[0].startswith("RSUniRenderThre") and s[4] == 0
              and s[5].startswith("RenderFrame") and t0 <= s[2] <= t1]
    for label, fs in (("over 8.33 ms", [f for f in frames if f[1] - f[0] > 0.00833]),
                      ("within 8.33 ms", [f for f in frames if f[1] - f[0] <= 0.00833])):
        tot = sum(b - a for a, b in fs); oncpu = 0; cl = collections.Counter()
        for a, b in fs:
            for s0, s1, cpu in run:
                x = min(b, s1) - max(a, s0)
                if x > 0:
                    oncpu += x; cl["silver" if cpu < 4 else "gold" if cpu < 7 else "prime"] += x
        if tot and oncpu:
            print(f"  RenderFrame {label}: n={len(fs)}, mean {1000 * tot / len(fs):.1f} ms, render thread on CPU "
                  f"{100 * oncpu / tot:.0f}% of it; " + ", ".join(f"{k} {100 * v / oncpu:.0f}%" for k, v in cl.most_common()))
    main = [s for s in slices if s[0].startswith("render_service") and s[4] == 0 and t0 <= s[2] <= t1]
    top = collections.Counter()
    for s in main:
        top[re.sub(r"\d+", "#", s[5])[:40]] += 1000 * (s[3] - s[2])
    print("RS main thread top-level slices (ms total):", "; ".join(f"{k} {v:.0f}" for k, v in top.most_common(4)))
    rt = [s for s in slices if s[0].startswith("RSUniRenderThre") and t0 <= s[2] <= t1]
    inner = collections.Counter()
    for s in rt:
        if s[4] in (1, 2):
            inner[(s[4], re.sub(r"\d+", "#", s[5])[:50])] += 1000 * (s[3] - s[2])
    print("RS render thread, depth 1-2 slices (ms total):",
          "; ".join(f"[{k[0]}] {k[1]} {v:.0f}" for k, v in inner.most_common(8)))

    # GPU.
    gw = [x for x in gpu if t0 <= x[0] <= t1]
    byctx = collections.defaultdict(list)
    for t, c, ms in gw:
        byctx[c].append(ms)
    for c, xs in sorted(byctx.items(), key=lambda kv: -sum(kv[1]))[:4]:
        print(f"GPU ctx {c}: submissions {stats(xs)}, total {sum(xs):.0f} ms")
    if gw and freq:
        import bisect
        ft = [f[0] for f in freq]
        byf = collections.defaultdict(list)
        for t, c, ms in gw:
            i = bisect.bisect_right(ft, t) - 1
            if i >= 0:
                byf[freq[i][1]].append(ms)
        print("GPU time per submission by GPU clock (MHz: n p50 ms):",
              "; ".join(f"{k}: {len(v)} {pct(v, .5):.1f}" for k, v in sorted(byf.items()) if len(v) >= 10))
    if gw:
        busy = sum(x[2] for x in gw) / 1000 / (t1 - t0)
        print(f"GPU executing (sum of retire-start over the window): {100 * busy:.0f}% of wall time")
    clocks = [l.split() for l in open(f"{d}/clocks.txt") if len(l.split()) >= 6]
    cw = [c for c in clocks if t0 <= float(c[0]) <= t1]
    if cw:
        gf = collections.Counter(int(c[1]) // 1000000 for c in cw)
        print("GPU cur_freq samples (50 ms):", ", ".join(f"{k}:{100 * v // len(cw)}%" for k, v in sorted(gf.items())),
              f"| gpu_busy_percentage avg {statistics.mean(int(c[2]) for c in cw):.0f}%")
        for i, name in ((3, "policy0"), (4, "policy4"), (5, "policy7")):
            print(f"  CPU {name} MHz: p50 {pct([int(c[i]) // 1000 for c in cw], .5)} max {max(int(c[i]) // 1000 for c in cw)}")
        for i, name in ((3, "policy0"), (4, "policy4"), (5, "policy7")):
            h = collections.Counter(int(c[i]) // 100000 * 100 for c in cw)
            print(f"  {name} MHz histogram (50 ms samples, %): " + ", ".join(f"{k}:{100 * v // len(cw)}" for k, v in sorted(h.items()) if 100 * v // len(cw)))
    pw = [c for c in cw if len(c) >= 10]
    if pw:
        # System power ~ USB input power minus what goes into the battery (charger losses ignored; relative only).
        sysw = [int(c[6]) * int(c[7]) / 1e12 - int(c[8]) * int(c[9]) / 1e12 for c in pw]
        print(f"power: USB in {statistics.mean(int(c[6]) for c in pw) / 1000:.0f} mA, battery "
              f"{statistics.mean(int(c[8]) for c in pw) / 1000:+.0f} mA (+ charging), system ~{statistics.mean(sysw):.2f} W")
    print(f"kgsl_gpu_frequency events in window: {sum(1 for t, f in freq if t0 <= t <= t1)}")

    # Threads by CPU time (ticks of 10 ms) over the window.
    def threads(fn):
        r = {}
        for l in open(f"{d}/{fn}"):
            p = l.split()
            if len(p) == 5:
                r[(p[0], p[1])] = (int(p[2]) + int(p[3]), p[4])
        return r
    a, b = threads("threads.before"), threads("threads.after")
    dt = sorted(((b[k][0] - a.get(k, (0,))[0], k, b[k][1]) for k in b), reverse=True)[:8]
    print("thread CPU over window (ms, % of one core):",
          "; ".join(f"{k[0].split('.')[-1]}/{n} {10 * x} ({100 * 10 * x / 1000 / (t1 - t0):.0f}%)" for x, k, n in dt))


for g in GESTURES:
    summary(g)
