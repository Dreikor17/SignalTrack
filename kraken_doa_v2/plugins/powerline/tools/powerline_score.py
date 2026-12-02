#!/usr/bin/env python3
# Added in the Dreikor17 fork of krakensdr_suite (not part of the KrakenRF
# original). MIT licence: see ../LICENSE.
"""Scores the powerline plugin's detections against a powerline_gen.py
recording's truth.

  POWERLINE_DUMP=OUT.dump decoder --file OUT.cu8 --channels 5
  powerline_score.py OUT.cu8 OUT.dump [--json]

What was held (the plugin's H lines: its start-up / retune guard,
calibration noise, crowded chunks) is left out of every count.

  gap sources   sparks found (within 2 samples of the truth) by level, groups
                found (a group of the plugin's overlapping the true one) - and
                found with 2+ sparks, the ones later stages can confirm
  every scene   sparks / groups of 2+ that belong to no gap source, per second
                held (they are what stages 4-6 must refuse), and which source
                they came from
  calibration   sparks inside a calibration window (must be none)
  checks        why the plugin rejected true sparks; the broadband flatness of
                strong true sparks (to set flat_min)
"""
import json
import sys

import numpy as np

FS = 2.4e6


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        sys.exit(2)
    base = sys.argv[1].rsplit('.', 1)[0]
    tr = json.load(open(base + '.truth.json'))
    S = int(tr['samples'])
    sp, gr, holds = [], [], []
    for line in open(sys.argv[2]):
        if line.startswith('S,'):
            f = line.strip().split(',')
            sp.append((int(f[1]), float(f[4]), float(f[11]), f[12], int(f[8])))
        elif line.startswith('G,'):
            f = line.strip().split(',')
            gr.append((int(f[1]), int(f[2]), int(f[3])))
        elif line.startswith('H,'):
            f = line.strip().split(',')
            holds.append((int(f[1]), int(f[2]), f[3]))
    held = np.zeros(S, bool)
    for a, b, _ in holds:
        held[max(0, a):min(S, b)] = True
    live_s = (S - held.sum()) / FS
    pos = np.array([s[0] for s in sp], np.int64)
    ok = np.array([s[3] == '-' for s in sp], bool)
    why = np.array([s[3] for s in sp])
    flat = np.array([s[2] for s in sp])
    lv = np.array([s[1] for s in sp])
    out = {'live_s': round(live_s, 2), 'holds': [[a, b, k] for a, b, k in holds]}
    print('%.2f s scored (%.2f s held: %s)' % (live_s, held.sum() / FS,
                                              ', '.join('%s %.2f-%.2f s' % (k, a / FS, b / FS) for a, b, k in holds)))

    def near(t, cand, tol):
        """index in cand (sorted) of the nearest within tol of each t, -1 none"""
        if len(cand) == 0:
            return np.full(len(t), -1)
        j = np.clip(np.searchsorted(cand, t), 1, len(cand) - 1)
        lo, hi = cand[j - 1], cand[j]
        best = np.where(np.abs(t - lo) <= np.abs(hi - t), j - 1, j)
        return np.where(np.abs(cand[best] - t) <= tol, best, -1)

    gap_idx = []        # every true gap spark, for the "belongs to no gap source" count
    gap_groups = []
    for s in tr['sources']:
        if s['kind'] != 'gap':
            continue
        t = np.array([v[0] for v in s['sparks']], np.int64)
        tl = np.array([v[1] for v in s['sparks']])
        live = ~held[np.clip(t, 0, S - 1)]
        gap_idx.append(t)
        m = near(t, pos, 2)
        found = m >= 0
        passed = found & ok[np.maximum(m, 0)]
        print('%s (gap, %.0f deg): %d true sparks scored' % (s['name'], s.get('bearing', 0), live.sum()))
        res = {}
        for lo_db, hi_db in ((0, 13), (13, 16), (16, 20), (20, 99)):
            sel = live & (tl >= lo_db) & (tl < hi_db)
            if sel.sum():
                print('  sparks %2d-%2d dB: %5d, found %5.1f %%, passed %5.1f %%' % (
                    lo_db, min(hi_db, 99), sel.sum(), 100 * found[sel].mean(), 100 * passed[sel].mean()))
                res['%d-%d' % (lo_db, hi_db)] = round(float(passed[sel].mean()), 4)
        rej = why[m[live & found & ~passed]] if (live & found & ~passed).any() else np.array([])
        if len(rej):
            u, c = np.unique(rej, return_counts=True)
            print('  true sparks rejected by:', ', '.join('%s %d' % (a, b) for a, b in zip(u, c)))
        strong = live & passed & (tl >= 20)
        fl = flat[m[strong]]
        fl = fl[fl >= 0]
        if len(fl):
            print('  flatness of strong true sparks: 1st %.3f, 5th %.3f, median %.3f' % tuple(np.percentile(fl, [1, 5, 50])))
        g = s['groups']
        ga = np.array([v[0] for v in g], np.int64)
        gb = np.array([v[1] for v in g], np.int64)
        gn = np.array([v[2] for v in g])
        gl = ~held[np.clip(ga, 0, S - 1)] & ~held[np.clip(gb, 0, S - 1)]
        go = np.argsort(ga)   # the truth lists one polarity's groups, then the other's
        gap_groups.append((ga[go], gb[go]))
        da = np.array([v[0] for v in gr], np.int64)
        db_ = np.array([v[1] for v in gr], np.int64)
        dn = np.array([v[2] for v in gr])
        tol = int(0.1e-3 * FS)
        hit = np.zeros(len(g), bool)
        hit2 = np.zeros(len(g), bool)
        if len(da):
            order = np.argsort(da)
            da, db_, dn = da[order], db_[order], dn[order]
            for i in np.where(gl)[0]:
                j0 = np.searchsorted(da, ga[i] - int(3e-3 * FS))
                j1 = np.searchsorted(da, gb[i] + tol)
                for j in range(j0, j1):
                    if db_[j] >= ga[i] - tol and da[j] <= gb[i] + tol:
                        hit[i] = True
                        hit2[i] |= dn[j] >= 2
        for lab, sel in (('2+ sparks', gl & (gn >= 2)), ('1 spark', gl & (gn == 1))):
            if sel.sum():
                print('  groups with %s: %5d, found %5.1f %%, found with 2+ sparks %5.1f %%' % (
                    lab, sel.sum(), 100 * hit[sel].mean(), 100 * hit2[sel].mean()))
                res['groups ' + lab] = round(float(hit2[sel].mean()), 4)
        out[s['name']] = res

    # what belongs to no gap source
    allgap = np.sort(np.concatenate(gap_idx)) if gap_idx else np.zeros(0, np.int64)
    livep = ok & ~held[np.clip(pos, 0, S - 1)]
    foreign = livep & (near(pos, allgap, 2) < 0)
    print('sparks of no gap source: %d (%.2f / s)' % (foreign.sum(), foreign.sum() / max(live_s, 1e-9)))
    out['foreign_sparks_per_s'] = round(float(foreign.sum() / max(live_s, 1e-9)), 3)
    # which source they came from
    for s in tr['sources']:
        if s['kind'] == 'gap':
            continue
        if 'events' in s:
            t = np.sort(np.array([v[0] for v in s['events']], np.int64))
            k = foreign & (near(pos, t, 30) >= 0)
        elif 'groups' in s:
            t = np.sort(np.array([v[0] for v in s['groups']] + [v[1] for v in s['groups']], np.int64))
            k = foreign & (near(pos, t, int(0.4e-3 * FS)) >= 0)
        elif 'windows' in s:
            w = np.zeros(S, bool)
            for a, b in s['windows']:
                w[max(0, a):min(S, b)] = True
            k = foreign & w[np.clip(pos, 0, S - 1)]
            if s['kind'] == 'calibration':
                inside = ok & w[np.clip(pos, 0, S - 1)]
                print('  calibration windows: %d sparks passed inside them (must be 0)' % inside.sum())
                out['calibration_sparks'] = int(inside.sum())
        else:   # a carrier: everything foreign
            k = foreign
        print('  from %s (%s): %d (%.2f / s)' % (s['name'], s['kind'], k.sum(), k.sum() / max(live_s, 1e-9)))
        out['from ' + s['name']] = round(float(k.sum() / max(live_s, 1e-9)), 3)
    rej = why[~ok & ~held[np.clip(pos, 0, S - 1)]]
    if len(rej):
        u, c = np.unique(rej, return_counts=True)
        print('rejected events:', ', '.join('%s %d' % (a, b) for a, b in zip(u, c)))
    # groups of 2+ that overlap no true gap group
    fg = 0
    for a, b, n in gr:
        if n < 2 or held[min(a, S - 1)]:
            continue
        hitg = False
        for ga, gb in gap_groups:
            j = np.searchsorted(ga, a + int(0.1e-3 * FS), side='right')
            if j > 0 and gb[j - 1] >= a - int(0.1e-3 * FS):
                hitg = True
                break
        fg += not hitg
    print('groups of 2+ sparks of no gap source: %d (%.2f / s)' % (fg, fg / max(live_s, 1e-9)))
    out['foreign_groups2_per_s'] = round(fg / max(live_s, 1e-9), 3)
    if '--json' in sys.argv:
        print(json.dumps(out))


if __name__ == '__main__':
    main()
