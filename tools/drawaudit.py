#!/usr/bin/env python3
"""Drawing that a picture may not need, from traces of the host renderer (FZGX_HOST_FILL and FZGX_HOST_TRACE, game_run.c).

  python tools/drawaudit.py <trace.txt>...

A line for each picture, then a list, the most work first (screens of pixels times instructions): draws that change no pixel,
see-through layers of one material, pictures drawn off the screen and whether a later draw reads them, and dear programs."""
import collections
import os
import sys

SCREEN = 640*448

def name(path):
    return os.path.basename(os.path.dirname(os.path.abspath(path)))

def load(run):
    pics = collections.defaultdict(list)
    for l in open(run):
        w = l.split()
        if len(w) < 26 or 'target' not in w: continue
        i = w.index('target'); b = w.index('blend'); d = w.index('depth')
        size = w[i+2].split('x')
        pics[int(w[0])].append(dict(n=int(w[1]), v=int(w[2]), px=int(w[3]), same=int(w[6]), blend=w[b+1]!='0', fac=(w[b+2], w[b+3]),
            zwrite=w[d+3]!='0', ins=int(w[i-2][1:]), target=w[i+1], tw=int(size[0]), th=int(size[1]),
            tex=[(w[k+1], w[k+2]) for k in range(i, len(w)-2) if w[k].startswith('tex')], fp=w[w.index('fp')+1]))
    return pics
out = []
for run in sys.argv[1:]:
    pics = load(run)
    if not pics: print(run, 'no trace'); continue
    full = [p for p in pics if len(pics[p]) > 50]
    if not full: continue
    for p in sorted(full):
        ds = pics[p]; big = [d for d in ds if d['tw'] >= 640]
        tot = sum(d['px'] for d in ds)/SCREEN
        work = sum(d['px']*d['ins'] for d in ds)/SCREEN
        print(f"== {name(run)} picture {p}: {len(ds)} draws, {tot:.1f} screens, {work:.0f} instructions a pixel")
        for d in ds:
            # A draw into the picture that changes nothing at all.
            if d['px'] > .05*SCREEN and d['same'] >= .98*d['px']:
                out.append((d['px']*max(d['ins'],4)/SCREEN, name(run), p, f"no change: draw {d['n']} {d['v']} vertices {d['px']/SCREEN:.2f} screens i{d['ins']} z{int(d['zwrite'])} blend {int(d['blend'])} tex {d['tex'][:1]}"))
        # Layers: the same program, first texture and blend, no depth written, in a row or not.
        g = collections.defaultdict(list)
        for d in ds:
            if d['blend'] and not d['zwrite'] and d['tw'] >= 640: g[(d['tex'][0][0] if d['tex'] else '', d['tex'][1] if len(d['tex'])>1 else '', d['fac'])].append(d)
        for k, v in g.items():
            s = sum(d['px'] for d in v)/SCREEN
            if s > .5 and len(v) > 2:
                out.append((s*v[0]['ins'], name(run), p, f"layers: {len(v)} draws {s:.2f} screens i{v[0]['ins']} {k[2]} tex {k[1] or k[0]}"))
        # Other targets: pixels written, and whether any later draw of the picture reads them.
        order = collections.OrderedDict()
        for n, d in enumerate(ds):
            if d['tw'] < 640 or d['v'] == 4 and not d['blend'] and d['px'] > .02*SCREEN:
                order.setdefault((d['target'], d['tw'], d['th']), []).append(n)
        for (t, tw, th), ns in order.items():
            px = sum(ds[n]['px'] for n in ns)/SCREEN
            read = any(t == x[0] for n in range(ns[-1]+1, len(ds)) for x in ds[n]['tex'])
            if px > .02:
                out.append((px*4, name(run), p, f"off screen: {len(ns)} draws {px:.2f} screens into {tw}x{th} {'read' if read else 'NOT READ in this picture'}"))
        # The dearest programs.
        for d in sorted(ds, key=lambda d: -d['px']*d['ins'])[:3]:
            c = d['px']*d['ins']/SCREEN
            if c > 6: out.append((c, name(run), p, f"dear: draw {d['n']} {d['px']/SCREEN:.2f} screens i{d['ins']} blend {int(d['blend'])} tex {[x[1] for x in d['tex'][:3]]}"))
print(); 
for r in sorted(out, reverse=True)[:70]: print('%6.1f %-6s %5d %s' % r)
