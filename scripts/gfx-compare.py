#!/usr/bin/env python3
"""Side-by-side table of scripts/gfx-ab.sh runs: scripts/gfx-compare.py recordings/gfx/<stamp>...

Runs scripts/gfx-summary.py on each directory (label from its `config` file) and prints, per gesture: fps while
animating, share of frames held for 2+ refreshes, worst 250 ms window, the render thread's silver share in slow
frames and overall, policy0/4/7 median MHz, GPU p50 per submission, system power (USB in minus battery in)."""
import os
import re
import subprocess
import sys

here = os.path.dirname(os.path.abspath(__file__))
rows = {}
for d in sys.argv[1:]:
    label = open(f"{d}/config").read().strip() if os.path.exists(f"{d}/config") else os.path.basename(d)
    out = subprocess.run([sys.executable, f"{here}/gfx-summary.py", d], capture_output=True, text=True).stdout
    for block in out.split("\n### ")[1:]:
        g = block.split("\n", 1)[0].strip()
        r = {}
        m = re.search(r"= (\d+) fps", block); r["fps"] = m and m.group(1)
        m = re.search(r"1x \d+ \((\d+)%\)", block); r["late%"] = m and str(100 - int(m.group(1)))
        m = re.search(r"worst (\d+), p10 (\d+)", block); r["worst/p10"] = m and f"{m.group(1)}/{m.group(2)}"
        m = re.search(r"RenderFrame over 8.33 ms: n=(\d+), mean ([\d.]+) ms.*?;(.*)", block)
        if m:
            sil = re.search(r"silver (\d+)%", m.group(3))
            r["slow n/ms/silver"] = f"{m.group(1)}/{m.group(2)}/{sil.group(1) if sil else 0}%"
        cpu = re.findall(r"CPU (policy\d) MHz: p50 (\d+)", block)
        r["CPU p50 MHz"] = "/".join(v for _, v in cpu)
        m = re.search(r"GPU ctx \d+: submissions n=\d+ p50 ([\d.]+)", block); r["GPU p50 ms"] = m and m.group(1)
        m = re.search(r"system ~([\d.]+) W", block); r["sys W"] = m and m.group(1)
        m = re.search(r"RSUniRenderThre (\d+) \((\d+)%\)", block); r["RT core%"] = m and m.group(2)
        rows.setdefault(g, []).append((label, r))
cols = ["fps", "late%", "worst/p10", "slow n/ms/silver", "RT core%", "CPU p50 MHz", "GPU p50 ms", "sys W"]
for g, rs in rows.items():
    print(f"\n{g}\n| config | " + " | ".join(cols) + " |\n|---|" + "---|" * len(cols))
    for label, r in rs:
        print(f"| {label} | " + " | ".join(str(r.get(c) or "-") for c in cols) + " |")
