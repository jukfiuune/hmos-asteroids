#!/usr/bin/env python3
"""Display commits (sde_kms_commit) in the first 200 ms after each gfx:touch marker: gfx-start-commits.py <trace.gz> <label>"""
import gzip,re,sys,statistics
f=sys.argv[1]; touch=[]; cm=[]
for l in gzip.open(f,'rt',errors='replace'):
    if 'gfx:touch' in l: touch.append(float(re.search(r'\s([\d.]+): tracing',l).group(1)))
    elif 'B|' in l and 'sde_kms_commit|' in l: cm.append(float(re.search(r'\s([\d.]+): tracing',l).group(1)))
res=[]
for t0 in touch:
    w=[c for c in cm if t0<c<=t0+0.2]
    g=[b-a for a,b in zip(w,w[1:])]
    first_gap=[ (b-a) for a,b in zip(w,w[1:]) ]
    res.append((len(w), 1000*(w[0]-t0) if w else 0, 1000*max(g) if g else 0, sum(1 for x in g if x>0.02)))
print(sys.argv[2], "commits in first 200 ms per run:", [r[0] for r in res], "| max gap ms:", [round(r[2]) for r in res], "| gaps >20 ms:", [r[3] for r in res], f"| mean commits {statistics.mean(r[0] for r in res):.1f}")
