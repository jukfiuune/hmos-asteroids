#!/usr/bin/env python3
"""Per-frame GPU breakdown from Turnip's u_trace print output (MESA_GPU_TRACES=print, MESA_GPU_TRACEFILE; see
docs/baseline/2026-12-16-graphics.md, "GPU driver"): gpu-pass-summary.py <trace.txt[.gz]>

Groups the trace into command buffers. For each one: render passes (size, attachments, sysmem or GMEM and why, draws,
GPU time from start_render_pass to end_render_pass), copies/blits between them (start_/end_copy_image, blit, clear),
and the command buffer's elapsed GPU time. Prints totals per kind over the command buffers render_service submits
per frame, then the busiest command buffer in detail.
"""
import collections
import gzip
import re
import statistics
import sys

f = sys.argv[1]
op = gzip.open if f.endswith(".gz") else open
LINE = re.compile(r"^(\d{10,})\s+[-+]\d+: (\w+)\s*(.*)$")
cbs, cur, open_ = [], None, {}
for line in op(f, "rt", errors="replace"):
    m = LINE.match(line.strip())
    if not m:
        continue
    t, ev, args = int(m.group(1)), m.group(2), m.group(3)
    a = dict(re.findall(r"(\w+)=([^,]*)", args))
    if ev == "start_cmd_buffer":
        cur = dict(t0=t, items=[], end=None); cbs.append(cur); open_ = {}
        continue
    if cur is None:
        continue
    if ev == "end_cmd_buffer":
        cur["end"] = t; cur["rps"] = int(a.get("renderpasses", 0) or 0)
        continue
    if ev.startswith("start_"):
        open_[ev[6:]] = (t, a)
    elif ev.startswith("end_") and ev[4:] in open_:
        k = ev[4:]; t0, a0 = open_.pop(k)
        a0.update(a)
        cur["items"].append((k, t0, t, a0))

def kind(k, a):
    if k == "render_pass":
        mode = "gmem" if a.get("tiledRender") == "true" else "sysmem"
        return f"pass {a.get('width')}x{a.get('height')} {mode}"
    return k

frames = [c for c in cbs if any(i[0] == "render_pass" for i in c["items"])]
tot = collections.defaultdict(list)
per_cb = []
for c in frames:
    s = collections.Counter(); n = collections.Counter()
    for k, t0, t1, a in c["items"]:
        if k in ("render_pass", "copy_image", "blit", "generic_clear", "sysmem_clear", "gmem_clear", "compute"):
            s[kind(k, a)] += (t1 - t0) / 1e6; n[kind(k, a)] += 1
    span = (max(i[2] for i in c["items"]) - min(i[1] for i in c["items"])) / 1e6
    per_cb.append((span, c, s, n))
spans = [p[0] for p in per_cb]
print(f"{f}: {len(cbs)} command buffers, {len(frames)} with render passes; GPU span per command buffer "
      f"p50 {statistics.median(spans):.2f} ms p90 {sorted(spans)[int(.9 * len(spans))]:.2f} ms max {max(spans):.2f}")
agg = collections.defaultdict(float); cnt = collections.Counter()
for span, c, s, n in per_cb:
    for k in s:
        agg[k] += s[k]; cnt[k] += n[k]
print("GPU time by kind over all command buffers (ms total, count, mean ms):")
for k, v in sorted(agg.items(), key=lambda kv: -kv[1])[:14]:
    print(f"  {k:32} {v:8.1f} {cnt[k]:6} {v / cnt[k]:6.3f}")
reasons = collections.Counter(a.get("forceRenderModeReason", "") for c in frames for k, t0, t1, a in c["items"] if k == "render_pass")
print("render mode reasons:", dict(reasons.most_common(6)))
big = [p for p in per_cb if p[0] >= statistics.median(spans)]
print(f"\nheavy command buffers (span >= median, n={len(big)}): mean per command buffer")
agg2 = collections.defaultdict(float); cnt2 = collections.Counter()
for span, c, s, n in big:
    for k in s:
        agg2[k] += s[k] / len(big); cnt2[k] += n[k] / len(big)
for k, v in sorted(agg2.items(), key=lambda kv: -kv[1])[:12]:
    print(f"  {k:32} {v:7.2f} ms  x{cnt2[k]:.1f}")
span, c, s, n = sorted(per_cb, key=lambda p: -p[0])[len(per_cb) // 10]
print(f"\na p90 command buffer, span {span:.2f} ms:")
base = min(i[1] for i in c["items"])
for k, t0, t1, a in sorted(c["items"], key=lambda i: i[1]):
    if k in ("draw_ib_sysmem", "draw_ib_gmem", "gmem_load", "gmem_store"):
        continue
    extra = f"draws={a.get('drawCount')} att={a.get('attachment_count')} bins={a.get('numberOfBins')} {a.get('forceRenderModeReason', '')}" if k == "render_pass" else a.get("src_format", "")
    print(f"  +{(t0 - base) / 1e6:6.2f} {(t1 - t0) / 1e6:6.3f} ms {kind(k, a):28} {extra}")
