#!/usr/bin/env python3
"""Per run of gfx-start-phone.sh: SceneBoard main thread CPU time by cluster in the first W ms after each touch, and render_service frame cadence.
   gfx-start-cadence.py <trace.gz> <sceneboard-pid> <ms>  (commit cadence: see the doc; RenderFrame counts can miss runs whose markers are unbalanced at trace start)"""
import gzip,re,sys,collections
L=re.compile(r"\[(\d+)\]\s+\S+\s+([\d.]+): (sched_switch|tracing_mark_write): (.*)$")
f,sbn=sys.argv[1],sys.argv[2]; W=float(sys.argv[3])/1000
touch=[];runs=[];on=None
for l in gzip.open(f,'rt',errors='replace'):
    m=L.search(l)
    if not m: continue
    cpu,t,ev,a=int(m.group(1)),float(m.group(2)),m.group(3),m.group(4)
    if ev=='tracing_mark_write':
        if a.startswith('gfx:touch'): touch.append(t)
        continue
    if f'next_pid={sbn} ' in a+' ': on=(t,cpu)
    elif f'prev_pid={sbn} ' in a and on: runs.append((on[0],t,on[1])); on=None
for i,t0 in enumerate(touch):
    c=collections.Counter()
    for s,e,cpu in runs:
        x=min(e,t0+W)-max(s,t0)
        if x>0: c['silver' if cpu<4 else 'gold' if cpu<7 else 'prime']+=x
    tot=sum(c.values())
    print(f"run {i+1}: SB main on CPU {1000*tot:.0f} of first {1000*W:.0f} ms: "+", ".join(f"{k} {1000*v:.0f}" for k,v in c.most_common()))
# frame cadence: RS RenderFrame (>2 ms) starts in the first W after the touch
import gzip as _g
L2=re.compile(r"^\s*(.+?)-(\d+)\s+(?:\(\s*[\d-]+\)\s+)?\[(\d+)\]\s+\S+\s+([\d.]+): tracing_mark_write: ([BE])\|\d+\|?(.*)$")
st=[];fr=[]
for l in _g.open(f,'rt',errors='replace'):
    m=L2.match(l)
    if not m or not m.group(1).startswith('RSUniRender'): continue
    t=float(m.group(4))
    if m.group(5)=='B': st.append((t,m.group(6)))
    elif st:
        s,n=st.pop()
        if not st and 'RenderFrame' in n and t-s>0.002: fr.append(s)
for i,t0 in enumerate(touch):
    w=[x for x in fr if t0<x<=t0+0.2]
    gaps=[b-a for a,b in zip([t0]+w,w)]
    print(f"run {i+1}: RS frames >2 ms in first 200 ms: {len(w)}, first at {1000*(w[0]-t0):.0f} ms, max gap {1000*max(gaps):.0f} ms" if w else f"run {i+1}: no frames")
