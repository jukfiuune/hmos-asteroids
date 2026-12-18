#!/usr/bin/env python3
"""Results of a scripts/anim-bench.sh run: anim-bench-summary.py recordings/anim/<stamp>

Writes results.tsv (one row per animation) and results.md (per animation type: medians over the runs, and per
gesture the thermal state, GPU frequency residency, CPU frequency residency and power), and prints results.md.

An animation is the burst of render_service presents (hidumper "composer fps", CLOCK_MONOTONIC, shifted to the
touches' boottime by clock_offset) that starts after a logged touch: from the first present after the touch while
presents follow each other by less than 100 ms. Per animation:
  start   ms from the injected touch to the first present (input + app + RS + display)
  frames  presents in the burst; fps = (frames - 1) / burst duration
  period  the refresh period the burst ran at (8.33 or 16.67 ms, from its 10th-percentile interval)
  janks   intervals longer than 1.5 periods; dropped = refresh periods missed in them
  p95/max present interval (ms)
With a trace (-t): kick, ms from the touch's trace marker to the display's first kickoff after it (SDE
encoder_kickoff: the frame handed to the panel, on the kernel's clock; independent of present-fence timestamps);
RS RenderFrame p50/p90 (render thread, top level) and the GPU time per frame (sum of
adreno_cmdbatch_retired retire - start over the burst, all contexts, / frames).
"""
import collections
import gzip
import os
import re
import statistics
import sys

ROOT = sys.argv[1]
GESTURES = sorted(d for d in os.listdir(ROOT) if os.path.isdir(os.path.join(ROOT, d)))
TICK = 19.2e6


def pct(xs, p):
    xs = sorted(xs)
    return xs[min(len(xs) - 1, int(len(xs) * p))] if xs else float("nan")


def med(xs):
    return statistics.median(xs) if xs else float("nan")


def trace_events(path):
    """RenderFrame slices (start, end) of RSUniRenderThread at depth 0 and GPU retirements (time, ms)."""
    ev = re.compile(r"^\s*(.+?)-(\d+)\s+(?:\(\s*[\d-]+\)\s+)?\[\d+\]\s+\S+\s+([\d.]+): (\w+): (.*)$")
    frames, gpu, stacks, touches, kicks = [], [], collections.defaultdict(list), [], []
    for line in gzip.open(path, "rt", errors="replace"):
        m = ev.match(line)
        if not m:
            continue
        comm, tid, t, name, args = m.group(1), int(m.group(2)), float(m.group(3)), m.group(4), m.group(5)
        if name == "adreno_cmdbatch_retired":
            f = dict(re.findall(r"(\w+)=(\S+)", args))
            try:
                gpu.append((t, (int(f["retire"]) - int(f["start"])) / TICK * 1000))
            except (KeyError, ValueError):
                pass
        elif name == "tracing_mark_write" and "anim:touch" in args:
            touches.append(t)
        elif name == "tracing_mark_write" and args.startswith("B|") and "|encoder_kickoff" in args:
            kicks.append(t)
        elif name == "tracing_mark_write" and comm.startswith("RSUniRenderThre"):
            mm = re.match(r"([BE])\|\d+\|?(?:H:)?(.*)", args)
            if not mm:
                continue
            if mm.group(1) == "B":
                stacks[tid].append((mm.group(2), t))
            elif stacks[tid]:
                n, s = stacks[tid].pop()
                if not stacks[tid] and n.startswith("RenderFrame"):
                    frames.append((s, t))
    first_kick = []
    for i, t in enumerate(touches):
        nxt = touches[i + 1] if i + 1 < len(touches) else float("inf")
        k = next((x for x in kicks if t <= x < nxt), None)
        first_kick.append(1000 * (k - t) if k is not None else float("nan"))
    return frames, gpu, first_kick


def residency(before, after, parse):
    a, b = parse(before), parse(after)
    d = {k: b[k] - a.get(k, 0) for k in b}
    tot = sum(d.values()) or 1
    return {k: 100 * v / tot for k, v in d.items()}


def kgsl(path):
    r = {}
    for l in open(path):
        m = re.match(r"\s*\*?\s*(\d+):.*\s(\d+)\s*$", l)
        if m:
            r[int(m.group(1)) // 1000000] = int(m.group(2))
    return r


def cpufreq(path, policy):
    r = {}
    for l in open(path):
        p = l.split()
        if len(p) == 3 and p[0] == policy:
            r[int(p[1]) // 1000] = int(p[2])
    return r


rows, notes = [], {}
for g in GESTURES:
    d = os.path.join(ROOT, g)
    if not os.path.exists(f"{d}/touches.txt"):
        continue
    off = float(open(f"{d}/clock_offset").read())
    touches = [l.split() for l in open(f"{d}/touches.txt")]
    ends = {l.split()[1]: float(l.split()[2]) for l in open(f"{d}/runs.txt") if l.startswith("endrun")}
    tr = trace_events(f"{d}/trace.txt.gz") if os.path.exists(f"{d}/trace.txt.gz") else None
    for i, (run, label, t) in enumerate(touches):
        t = float(t)
        nxt = float(touches[i + 1][2]) if i + 1 < len(touches) and touches[i + 1][0] == run else ends.get(run, t + 5)
        try:
            txt = open(f"{d}/present.{run}").read()
        except OSError:
            continue
        pres = sorted(int(x) / 1e9 + off for x in re.findall(r"^\s*(\d{10,})\s*$", txt, re.M))
        pres = [p for p in pres if t <= p < nxt]
        if not pres:
            rows.append(dict(gesture=g, run=int(run), anim=label, start=float("nan"), frames=0))
            continue
        burst = [pres[0]]
        for p in pres[1:]:
            if p - burst[-1] >= 0.1:
                break
            burst.append(p)
        iv = [1000 * (b - a) for a, b in zip(burst, burst[1:])]
        period = 8.333 if iv and pct(iv, .1) < 12 else 16.667
        jank = [x for x in iv if x > 1.5 * period]
        row = dict(gesture=g, run=int(run), anim=label, start=1000 * (burst[0] - t), frames=len(burst),
                   dur=1000 * (burst[-1] - burst[0]), fps=(len(burst) - 1) / (burst[-1] - burst[0]) if len(burst) > 1 else 0,
                   period=period, janks=len(jank), dropped=sum(round(x / period) - 1 for x in jank),
                   p95=pct(iv, .95) if iv else 0, max=max(iv) if iv else 0, late=len(pres) - len(burst))
        if tr:
            row["kick"] = tr[2][i] if i < len(tr[2]) else float("nan")
            fr = [1000 * (b - a) for a, b in tr[0] if burst[0] - 0.05 <= a <= burst[-1]]
            gp = sum(ms for tt, ms in tr[1] if burst[0] - 0.05 <= tt <= burst[-1])
            row.update(rf_p50=pct(fr, .5), rf_p90=pct(fr, .9), gpu_per_frame=gp / len(burst))
        rows.append(row)

    # Per gesture: thermal, GPU and CPU residency, power.
    n = []
    th = [l.split() for l in open(f"{d}/thermal.txt")] if os.path.exists(f"{d}/thermal.txt") else []
    if th:
        a, b = th[0], th[-1]
        n.append(f"thermal (shell/soc/gpu/battery C, brightness cap state, charge cap mA, last level change): "
                 f"start {'/'.join(str(int(x) // 1000) for x in a[1:5])} {a[5]} {a[6]} {a[7]}; "
                 f"end {'/'.join(str(int(x) // 1000) for x in b[1:5])} {b[5]} {b[6]} {b[7]}")
    if os.path.exists(f"{d}/trans_stat.after"):
        r = residency(f"{d}/trans_stat.before", f"{d}/trans_stat.after", kgsl)
        n.append("GPU MHz residency: " + ", ".join(f"{k} {v:.0f}%" for k, v in sorted(r.items(), reverse=True) if v >= 1))
    if os.path.exists(f"{d}/time_in_state.after"):
        for pol in ("policy0", "policy4", "policy7"):
            r = residency(f"{d}/time_in_state.before", f"{d}/time_in_state.after", lambda p: cpufreq(p, pol))
            n.append(f"{pol} MHz residency: " + ", ".join(f"{k} {v:.0f}%" for k, v in sorted(r.items(), reverse=True) if v >= 3))
    cl = [l.split() for l in open(f"{d}/clocks.txt") if len(l.split()) >= 10] if os.path.exists(f"{d}/clocks.txt") else []
    if cl:
        w = [int(c[6]) * int(c[7]) / 1e12 - int(c[8]) * int(c[9]) / 1e12 for c in cl]
        n.append(f"power (USB in - battery charge, 50 ms samples): {statistics.mean(w):.2f} W; GPU busy avg "
                 f"{statistics.mean(int(c[2]) for c in cl):.0f}%")
    notes[g] = n

cols = ["gesture", "run", "anim", "start", "kick", "frames", "dur", "fps", "period", "janks", "dropped", "p95", "max", "late",
        "rf_p50", "rf_p90", "gpu_per_frame"]
with open(os.path.join(ROOT, "results.tsv"), "w") as f:
    f.write("\t".join(cols) + "\n")
    for r in rows:
        f.write("\t".join(f"{r[c]:.2f}" if isinstance(r.get(c), float) else str(r.get(c, "")) for c in cols) + "\n")

out = [f"# Animation benchmark {os.path.basename(ROOT)}: {open(os.path.join(ROOT, 'label')).read().strip()}",
       f"git {open(os.path.join(ROOT, 'git')).read().split()[0] if os.path.exists(os.path.join(ROOT, 'git')) else '?'}",
       "", "Medians over runs. start: touch to first present; janks: intervals > 1.5 refresh periods per animation; "
       "dropped: refresh periods missed per animation.", "",
       "| animation | n | start ms | kick ms | frames | fps | janks | dropped | p95 ms | max ms | Hz | RenderFrame p50/p90 ms | GPU ms/frame |",
       "|---|---|---|---|---|---|---|---|---|---|---|---|---|"]
by = collections.defaultdict(list)
for r in rows:
    by[(r["gesture"], r["anim"])].append(r)
for (g, a), rs in by.items():
    ok = [r for r in rs if r["frames"] > 1]
    hz = collections.Counter(round(1000 / r["period"]) for r in ok)
    tr = ok and "rf_p50" in ok[0]
    out.append(f"| {a} | {len(ok)}/{len(rs)} | {med([r['start'] for r in ok]):.0f} | {med([r.get('kick', float('nan')) for r in ok]):.0f} | {med([r['frames'] for r in ok]):.0f} | "
               f"{med([r['fps'] for r in ok]):.0f} | {med([r['janks'] for r in ok]):.1f} | {med([r['dropped'] for r in ok]):.1f} | "
               f"{med([r['p95'] for r in ok]):.1f} | {med([r['max'] for r in ok]):.0f} | "
               f"{'/'.join(f'{k}x{v}' for k, v in hz.most_common())} | "
               + (f"{med([r['rf_p50'] for r in ok]):.1f}/{med([r['rf_p90'] for r in ok]):.1f} | {med([r['gpu_per_frame'] for r in ok]):.1f} |"
                  if tr else "- | - |"))
for g, n in notes.items():
    out += ["", f"**{g}**"] + [f"- {x}" for x in n]
open(os.path.join(ROOT, "results.md"), "w").write("\n".join(out) + "\n")
print("\n".join(out))
