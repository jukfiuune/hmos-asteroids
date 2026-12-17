#!/usr/bin/env python3
"""Gesture-start timeline from scripts/gfx-start-phone.sh output: gfx-start-summary.py <gesture.trace.gz> <gesture.modes> [ms]

For each "gfx:touch" marker (t=0): SceneBoard main thread's top-level slices and the gaps where it was off CPU
(sleeping S/D, or runnable R waiting for a CPU), render_service's RenderFrame slices, SDE commits (sde_kms_commit),
the DSI mode sets from dmesg, and the first-frame milestones. Times in ms after the touch."""
import gzip
import re
import sys

trace, modes = sys.argv[1], sys.argv[2]
WIN = float(sys.argv[3]) / 1000 if len(sys.argv) > 3 else 0.4
L = re.compile(r"^\s*(.+?)-(\d+)\s+(?:\(\s*[\d-]+\)\s+)?\[(\d+)\]\s+\S+\s+([\d.]+): (\w+): (.*)$")
touch, mark, sw, commits = [], [], [], []
stacks = {}
for line in gzip.open(trace, "rt", errors="replace"):
    m = L.match(line)
    if not m:
        continue
    comm, tid, cpu, t, ev, a = m.group(1), int(m.group(2)), int(m.group(3)), float(m.group(4)), m.group(5), m.group(6)
    if ev == "tracing_mark_write":
        if a.startswith("gfx:touch"):
            touch.append((t, a.split()[-1]))
        elif a.startswith("B|1") and "sde_kms_commit|" in a:
            commits.append(t)
        elif a.startswith("B|"):
            stacks.setdefault(tid, []).append((t, a.split("|", 2)[2], comm))
        elif a.startswith("E|") and stacks.get(tid):
            s, n, c = stacks[tid].pop()
            mark.append((c, tid, s, t, len(stacks[tid]), n))
    elif ev == "sched_switch":
        f = re.search(r"prev_comm=(.+?) prev_pid=(\d+) .*prev_state=(\S+) ==> next_comm=(.+?) next_pid=(\d+)", a)
        if f:
            sw.append((t, cpu, int(f.group(2)), f.group(3), int(f.group(5))))
mode = [(float(re.match(r"\[\s*([\d.]+)", l).group(1)), l) for l in open(modes) if "dsi_display_set_mode" in l]
sb = next((s[1] for s in mark if s[0] == "ohos.sceneboard"), None)
for t0, n in touch:
    lo, hi = t0, t0 + WIN
    ms = lambda x: f"{1000 * (x - t0):6.1f}"
    print(f"\n=== run {n} (touch at {t0:.3f})")
    for t, l in mode:
        if lo - 0.05 <= t <= hi:
            print(f"  {ms(t)} mode set {'120' if 'fps=120' in l else '60' if 'fps=60' in l else '?'} Hz")
    ev = []
    for c, tid, s, e, d, name in mark:
        if not lo <= s <= hi:
            continue
        if tid == sb and (name.startswith("H:DispatchTouchEvent") or name.startswith("H:ReceiveVsync")):
            y = re.search(r"pointY=([\d.]+) type=(\d)", name)
            ev.append((s, f"SB touch y={float(y.group(1)):.0f} type={y.group(2)}" if y else "SB vsync"))
        elif c.startswith("RSUniRender") and "RenderFrame" in name and d == 0:
            ev.append((s, f"RS RenderFrame {1000 * (e - s):.1f} ms"))
    on = None
    for t, cpu, p, st, nx in sw:
        if nx == sb:
            if on is not None and lo <= t <= hi and t - on[0] > 0.002:
                ev.append((on[0], f"SB off CPU {1000 * (t - on[0]):.1f} ms ({on[1]}), back on cpu{cpu}"))
            on = None
        elif p == sb:
            on = (t, st)
    for t in commits:
        if lo <= t <= hi:
            ev.append((t, "commit"))
    for t, txt in sorted(ev):
        print(f"  {ms(t)} {txt}")
