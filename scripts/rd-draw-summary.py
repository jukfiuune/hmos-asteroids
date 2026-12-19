#!/usr/bin/env python3
"""Per-draw table from a decoded Turnip command-stream dump (docs/baseline/2026-12-16-graphics.md, "App open: the passes
named"): rd-draw-summary.py <cffdump -s --once output>

Capture: a launcher with FD_RD_DUMP=trigger and FD_RD_DUMP_PATH=/data/local/tmp/rd bound over render_service_launcher
(scripts/gfx-rs-restart.sh), then `echo N > /data/local/tmp/rd/tu_OHOS.Rosen_*_trigger` dumps the next N submits.
Decode on the laptop with Mesa's cffdump (host build: -Dtools=freedreno, everything else off):
cffdump --no-pager --no-color -s --once <file.rd> > out.txt.

One line per draw: render mode (BIN_VISIBILITY / BIN_RENDER_START = GMEM, DIRECT_RENDER = sysmem), colour target
(address tail, L = linear), screen scissor and its area, vertex count, fragment shader address, instruction count and
texture-instruction count (shaderdb), textures bound (L = linear) and the blend state. The texture list is only the
descriptors printed with that draw (summary mode prints state when it changes).
"""
import re, sys
L=open(sys.argv[1],errors='replace').read().split('\n')
draws=[];mode='';i=0;shaders={};cur=None;sets=[]
reg=lambda s:re.search(r'\t([A-Z_0-9\[\]x\.]+): (.*)$',s)
while i<len(L):
    l=L[i]
    m=re.search(r'mode: (RM6_[A-Z_]+)',l)
    if m: mode=m.group(1)
    if 'opcode: CP_DRAW_INDX_OFFSET' in l:
        ni=re.search(r'NUM_INDICES = (\d+)',L[i+3]); inst=re.search(r'NUM_INSTANCES = (\d+)',L[i+2])
        cur=dict(mode=mode,n=int(ni.group(1)) if ni else 0,inst=int(inst.group(1)) if inst else 1,tex=[],r={})
        draws.append(cur)
    if cur is not None and re.search(r'WIDTH = (\d+) \| HEIGHT = (\d+)',l) and 'TILE_MODE' in L[i+2]:
        w,h=re.search(r'WIDTH = (\d+) \| HEIGHT = (\d+)',l).groups()
        tm=re.search(r'TILE_MODE = (\w+)',L[i+2]).group(1); fl=re.search(r'FLAG_LO = (\w+)',L[i+2])
        cur['tex'].append(f"{w}x{h}{'L' if tm=='TILE6_LINEAR' else ''}")
    if cur is not None:
        m=reg(l)
        if m: cur['r'][m.group(1)]=m.group(2)
        if 'SP_PS_BASE:' in l:
            addr=l.split('SP_PS_BASE:')[1].split()[0]; cur['ps']=addr
            j=i
            while j<len(L) and 'shaderdb:' not in L[j] and j<i+3000: j+=1
            if j<i+3000 and j-i<2500:
                s=' '.join(L[j:j+3]); ins=re.search(r'(\d+) instr',s); c5=re.search(r'(\d+) cat5',s)
                shaders[addr]=(int(ins.group(1)),int(c5.group(1)))
    i+=1
last={}
for k,d in enumerate(draws):
    for key,v in d['r'].items(): last[key]=v
    tl=last.get('GRAS_SC_SCREEN_SCISSOR[0].TL',''); br=last.get('GRAS_SC_SCREEN_SCISSOR[0].BR','')
    def xy(s):
        m=re.search(r'X = (\d+) \| Y = (\d+)',s); return (int(m.group(1)),int(m.group(2))) if m else (0,0)
    a,b=xy(tl),xy(br); area=(b[0]-a[0]+1)*(b[1]-a[1]+1)
    ps=d.get('ps') or last.get('SP_PS_BASE','?').split()[0]
    sh=shaders.get(ps,('?','?'))
    tgt=last.get('RB_MRT[0].BASE','?').split()[0]; ti=last.get('RB_MRT[0].BUF_INFO','')
    tm='L' if 'LINEAR' in ti else ('T' if 'TILE' in ti else '?')
    bl=last.get('RB_MRT[0].BLEND_CONTROL','')
    bl=re.sub(r'FACTOR_|BLEND_','',bl)[:60]
    print(f"{k:3} {d['mode'][4:18]:14} tgt={tgt[-7:]}{tm} pitch={last.get('RB_MRT[0].PITCH','?'):5} sc={a}-{b} area={area/1e6:.2f}M n={d['n']} ps={ps[-6:]} ins={sh[0]} tex#={sh[1]} texs={','.join(d['tex'][:4])} blend={bl} en={'Y' if 'BLEND_EN' in last.get('RB_MRT[0].CONTROL','') else 'n'}")
