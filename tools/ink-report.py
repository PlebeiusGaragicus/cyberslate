#!/usr/bin/env python3
"""ink-report.py — the touch recorder's refresh timings (kapps/rossini logs/touch.txt: "upd" and "ink" lines).

    python3 -I tools/ink-report.py touch.txt [--swipes]

Pull the log without the editor's lines (they hold typed text):  tools/kssh IP 'grep -v " ed " /mnt/us/rossini/logs/touch.txt'
Prints each waveform's duration on the panel, what each trail A2 lands on while it is sent (another update still
inking), and each key's press → un-press. The waiter thread waits on the markers in turn, so a completion is only
"exact" when it came > 3 ms after the previous one was logged; the others are upper bounds.
--swipes: one line per swipe (the start key's press DU, its un-press, the A2s sent into it).
Written for the black keys on the Kindle Basic 2024 (NOTES 2026-11-04).
"""
import re, sys, statistics as st

upd, ink, ev = {}, {}, []   # marker -> (t, wf, rect); marker -> done time; (t, kind, text)
order = []
for line in open(sys.argv[1], encoding='utf-8', errors='replace'):
    p = line.split(' ', 2)
    if len(p) < 3: continue
    t, kind, rest = float(p[0]), p[1], p[2].rstrip('\n')
    if kind == 'upd':
        m = re.match(r'#(\d+) (\w+)( flash)? (\d+),(\d+) (\d+)x(\d+) ([\d.]+) ms', rest)
        if not m: continue
        mk = int(m[1]); r = tuple(int(m[i]) for i in (4, 5, 6, 7))
        upd[mk] = dict(t=t - float(m[8]), wf=m[2], r=r, mk=mk)
        order.append(mk)
    elif kind == 'ink':
        m = re.match(r'#(\d+) (\w+) .* done (\d+) ms', rest)
        if m and int(m[1]) in upd: ink[int(m[1])] = upd[int(m[1])]['t'] + int(m[3])
    elif kind == 'kb':
        ev.append((t, rest))

# exact completions: the waiter was waiting on it (it finished > 3 ms after the previous one was logged and after it was sent)
prev = None
for mk in order:
    u = upd[mk]
    u['done'] = ink.get(mk)
    u['exact'] = False
    if u['done'] is not None:
        start = max(u['t'], prev if prev is not None else -1e18)
        u['exact'] = u['done'] - start > 3
        prev = u['done']

def overlap(a, b):
    return a[0] < b[0] + b[2] and b[0] < a[0] + a[2] and a[1] < b[1] + b[3] and b[1] < a[1] + a[3]

KB = lambda u: u['wf'] == 'GC16' and u['r'][2] == 1072 and u['r'][3] >= 600   # the keyboard after a swipe
KEY = lambda u: u['wf'] == 'DU' and 80 <= u['r'][2] <= 400 and 100 <= u['r'][3] <= 160 and u['r'][1] > 800

print(f"{len(order)} updates, {len(ink)} timed, {sum(u['exact'] for u in upd.values())} exact")
for wf in ('DU', 'A2', 'GC16', 'GL16'):
    d = [u['done'] - u['t'] for u in upd.values() if u['wf'] == wf and u['exact']]
    if d: print(f"  {wf:5} exact durations: n {len(d):4}  median {st.median(d):4.0f}  p10 {sorted(d)[len(d)//10]:4.0f}  p90 {sorted(d)[len(d)*9//10]:4.0f} ms")

# a GC16 of the keyboard: alone vs with updates sent into it
alone, hit = [], []
for i, mk in enumerate(order):
    u = upd[mk]
    if not (KB(u) and u['exact']): continue
    into = [upd[o] for o in order[i + 1:i + 80] if upd[o]['t'] < u['done'] and overlap(upd[o]['r'], u['r'])]
    (hit if into else alone).append(u['done'] - u['t'])
print(f"keyboard GC16: alone n {len(alone)} median {st.median(alone) if alone else 0:.0f} ms; with updates sent into it n {len(hit)} median {st.median(hit) if hit else 0:.0f} ms")

# each key press DU and the un-press DU of the same rect after it
press = []
for i, mk in enumerate(order):
    u = upd[mk]
    if not KEY(u): continue
    nxt = next((upd[o] for o in order[i + 1:i + 60] if KEY(upd[o]) and upd[o]['r'] == u['r']), None)
    press.append((u, nxt))
# pair them: press then un-press (alternating on the same rect); a swipe's un-press follows a "kb swipe start"
swipe_t = [t for t, s in ev if s.startswith('swipe start')]
pairs, seen = [], set()
for u, nxt in press:
    if u['mk'] in seen or not nxt: continue
    seen.add(nxt['mk'])
    gap = nxt['t'] - u['t']
    if gap > 3000: continue
    sw = any(u['t'] <= s <= nxt['t'] + 5 for s in swipe_t)
    still = u['done'] is not None and u['done'] > nxt['t']   # the press still inking (upper bound unless exact)
    pairs.append(dict(gap=gap, swipe=sw, still=still, exact=u['exact'], u=u, n=nxt))
for name, sel in (('taps', lambda p: not p['swipe']), ('swipes', lambda p: p['swipe'])):
    ps = [p for p in pairs if sel(p)]
    if not ps: continue
    g = sorted(p['gap'] for p in ps)
    ex = [p for p in ps if p['exact']]
    print(f"{name}: {len(ps)} press→un-press, gap median {st.median(g):.0f} ms (p10 {g[len(g)//10]:.0f}, p90 {g[len(g)*9//10]:.0f}); "
          f"un-press sent while the press inked: {sum(p['still'] for p in ex)}/{len(ex)} of the exactly timed")

# each swipe: was the last keyboard GC16 still inking when the touch's first update went out / when the trail began?
gcs = [upd[mk] for mk in order if KB(upd[mk])]
n_sw = n_press_in = n_trail_in = 0
lags = []
for i, mk in enumerate(order):
    u = upd[mk]
    if u['wf'] != 'A2': continue
    p = upd.get(order[i - 1]) if i else None
    if p and p['wf'] == 'A2': continue   # (the first A2 of each trail only)
    n_sw += 1
    gc = max((g for g in gcs if g['t'] < u['t']), key=lambda g: g['t'], default=None)
    if not gc or gc['done'] is None: continue
    if gc['done'] > u['t']: n_trail_in += 1; lags.append(u['t'] - gc['t'])
    pr = next((upd[o] for o in reversed(order[:i]) if KEY(upd[o])), None)
    if pr and pr['t'] > gc['t'] and gc['done'] > pr['t']: n_press_in += 1
print(f"trails: {n_sw}; the previous swipe's keyboard GC16 still inking when the press went out: {n_press_in}, when the trail began: {n_trail_in}")
if lags: print(f"  those trails began {st.median(lags):.0f} ms (median; min {min(lags):.0f}) after that GC16 was sent")

# do A2s sent into an inking GC16 finish only after it (serialized), or on their own?
ser = par = 0
for i, mk in enumerate(order):
    u = upd[mk]
    if not (KB(u) and u['exact']): continue
    for o in order[i + 1:i + 80]:
        a = upd[o]
        if a['wf'] != 'A2' or a['t'] >= u['done'] or not overlap(a['r'], u['r']) or not a['exact']: continue
        if a['done'] >= u['done'] + 30: ser += 1
        else: par += 1
print(f"A2s sent into an inking keyboard GC16 (exactly timed): finished >= 30 ms after it {ser}, before/with it {par}")

if "--swipes" in sys.argv:
  print("\nper swipe: the start key's press DU, un-press DU, and the A2s over that key (times from the press, ms)")
  rows = []
  for p in pairs:
      if not p['swipe']: continue
      u, n = p['u'], p['n']
      i = order.index(n['mk'])
      a2 = [upd[o] for o in order[i + 1:i + 40] if upd[o]['wf'] == 'A2' and overlap(upd[o]['r'], n['r']) and upd[o]['t'] < (n['done'] or 1e18)]
      f = lambda x: '   ?' if x is None else f"{x - u['t']:4.0f}"
      e = lambda x: '*' if x['exact'] else ' '
      a2s = ' '.join(f"A2@{f(a['t'])}→{f(a['done'])}{e(a)}" for a in a2[:3])
      rows.append((u, n, a2))
      print(f"  press →{f(u['done'])}{e(u)} | un-press @{f(n['t'])} →{f(n['done'])}{e(n)} | {len(a2)} A2 into it: {a2s}")
  both = [(n, a) for u, n, a2 in rows for a in a2 if a['exact'] and n['done'] is not None]
  print(f"A2 over the key sent while its un-press inked, exactly timed: {len(both)}; finished before the un-press did: {sum(a['done'] < n['done'] for n, a in both)}")

# ---- the trail's A2s ----
a2 = [upd[m] for m in order if upd[m]['wf'] == 'A2']
h = sorted(u['r'][3] for u in a2); w = sorted(u['r'][2] for u in a2); area = sorted(u['r'][2] * u['r'][3] for u in a2)
q = lambda s: f"median {st.median(s)}, p90 {s[len(s)*9//10]}, max {s[-1]}"
print(f"A2 trail updates: {len(a2)}; height px {q(h)}; width px {q(w)}")
print(f"  key size ~106x129 px; A2 rects taller than 129 px: {sum(x > 129 for x in h)}; with an area over one key: {sum(x > 106*129 for x in area)}")
# what's inking under each A2 when it's sent (another A2, a DU, a GC16)
from collections import Counter
c = Counter(); inflight = []
for m in order:
    u = upd[m]
    inflight = [o for o in inflight if o['done'] is not None and o['done'] > u['t']]
    if u['wf'] == 'A2':
        kinds = sorted({o['wf'] for o in inflight if overlap(o['r'], u['r'])})
        c['+'.join(kinds) or 'nothing'] += 1
    inflight.append(u)
print("an A2, when sent, lands on inking:", dict(c.most_common()))
# exact A2 durations: over nothing vs over another inking A2
d = {'alone': [], 'over A2': []}
inflight = []
for m in order:
    u = upd[m]
    inflight = [o for o in inflight if o['done'] is not None and o['done'] > u['t']]
    if u['wf'] == 'A2' and u['exact']:
        ov = [o for o in inflight if overlap(o['r'], u['r'])]
        if not ov: d['alone'].append(u['done'] - u['t'])
        elif all(o['wf'] == 'A2' for o in ov): d['over A2'].append(u['done'] - u['t'])
    inflight.append(u)
for k, v in d.items():
    if v: print(f"  exact A2 {k}: n {len(v)} median {st.median(v):.0f} ms, p10 {sorted(v)[len(v)//10]:.0f}, p90 {sorted(v)[len(v)*9//10]:.0f}")
