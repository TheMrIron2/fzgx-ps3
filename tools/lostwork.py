#!/usr/bin/env python3
"""How much drawing something could throw away before the RSX sees it, from traces of the host renderer (see drawaudit.py).

  python tools/lostwork.py [--from <picture>] <trace.txt>...

One line a picture, in screens of pixels:
  all      pixels shaded, of them blended
  nothing  draws that shade pixels but leave every one as it was
  covered  solid draws (without a blend, or with an alpha of 1) of which every pixel is covered by a later solid draw
  partly   covered pixels of the other solid draws: only drawing near things first saves them
  unseen   draws, of how many, that shade no pixel: hidden or outside, they cost vertices alone
  outside  those of them without a hidden pixel either: outside the picture, facing away or smaller than a pixel"""
import collections
import os
import sys

SCREEN = 640*448
total = collections.Counter()
args, first = sys.argv[1:], 0
if args[:1] == ['--from']:
    first, args = int(args[1]), args[2:]
for path in args:
    draws, lost = collections.defaultdict(dict), collections.defaultdict(dict)
    for line in open(path):
        w = line.split()
        if w and w[0] == 'lost' and len(w) == 4:
            lost[int(w[1])][int(w[2])] = int(w[3])
        elif len(w) > 25 and 'target' in w and w[0].isdigit():
            i = w.index('target')
            draws[int(w[0])][int(w[1])] = dict(v=int(w[2]), px=int(w[3]), hidden=int(w[4]), same=int(w[6]), blend=w[w.index('blend')+1] != '0')
    # The last picture before each dump: the ones before it are drawn to warm up. The dumped number is one more.
    for p in sorted(draws):
        # The last one of the trace may be cut off.
        if p+1 in draws or len(draws[p]) < 50 or p < first or p == max(draws) and p not in lost:
            continue
        c = collections.Counter(pictures=1)
        for n, d in draws[p].items():
            l = lost[p].get(n, 0)
            c['draws'] += 1; c['v'] += d['v']; c['all'] += d['px']
            c['blended'] += d['px']*d['blend']
            if d['px'] == 0:
                c['unseen'] += 1; c['uv'] += d['v']
                if d['hidden'] == 0:
                    c['outside'] += 1; c['ov'] += d['v']
            elif d['same'] == d['px']:
                c['nothing'] += d['px']
            elif l >= d['px']:
                c['covered'] += d['px']; c['cdraws'] += 1
            else:
                c['partly'] += l
        total += c
        s = lambda k: c[k]/SCREEN
        print(f"{os.path.basename(os.path.dirname(os.path.abspath(path))):8} {p:5} all {s('all'):5.2f} ({s('blended'):5.2f} blended)  nothing {s('nothing'):5.3f}  "
              f"covered {s('covered'):5.3f} in {c['cdraws']:3}  partly {s('partly'):5.3f}  unseen {c['unseen']:4} of {c['draws']:4}, {100*c['uv']/c['v']:3.0f}% of the vertices, outside {c['outside']:4}, {100*c['ov']/c['v']:3.0f}%")
if total['all']:
    print('together: ' + ', '.join(f"{k} {100*total[k]/total['all']:.1f}%" for k in ('blended', 'nothing', 'covered', 'partly')) + " of the pixels; "
          f"unseen {100*total['unseen']/total['draws']:.0f}% of the draws, {100*total['uv']/total['v']:.0f}% of the vertices; "
          f"outside {100*total['outside']/total['draws']:.0f}% and {100*total['ov']/total['v']:.0f}%")
