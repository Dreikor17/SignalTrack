#!/usr/bin/env python3
# Added in the Dreikor17 fork of krakensdr_suite (not part of the KrakenRF
# original). MIT licence: see ../LICENSE.
"""Scores the powerline plugin's detections against a powerline_gen.py
recording's truth.

  POWERLINE_DUMP=OUT.dump decoder --file OUT.cu8 --channels 5 [--opt line=50]
        [--uca 0.3188 --rf 325e6 > OUT.out]
  powerline_score.py OUT.cu8 OUT.dump [OUT.out] [--json]

With the decoder's output of a --uca run (OUT.out) every numbered source's
bearing (its talker "srcN") is checked against its true source's.

What was held (the plugin's H lines: its start-up / retune guard,
calibration noise, crowded chunks) is left out of the spark / group counts.

  gap sources   sparks found (within 2 samples of the truth) by level; groups
                found (a group of the plugin's overlapping the true one), found
                with 2+ sparks, recurring (stage 4) and in step with the mains
                lock (stage 5, once locked)
  every scene   sparks / groups of 2+ / recurring groups / groups in step that
                belong to no gap source, per second scored, and which source
                they came from
  the lock      time to lock after the start-up guard, the share of the
                evaluations after that which were locked, the frequency's error
                against the truth's mains (its mean over the lock window), the
                phase jumps found against the drops (a drop that isn't a whole
                number of half-cycles must give one); in a scene without a gap
                source: how often it locked (must be never) and its smallest
                p-value (the margin)
  calibration   sparks inside a calibration window (must be none)
  checks        why the plugin rejected true sparks; the broadband flatness of
                strong true sparks
"""
import json
import math
import sys

import numpy as np

FS = 2.4e6
LOCK_WINDOW_S = 3.0


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        sys.exit(2)
    base = sys.argv[1].rsplit('.', 1)[0]
    tr = json.load(open(base + '.truth.json'))
    # optional: the decoder's own output of a --uca run - every talker's bearing
    bearings = {}
    outs = [a for a in sys.argv[3:] if not a.startswith('--')]
    if outs:
        on = False
        for line in open(outs[0], encoding='utf-8', errors='replace'):
            if line.startswith('talker bearings'):
                on = True
                continue
            if on:
                f = line.split()
                if not f or not line.startswith('  '):
                    on = False
                    continue
                if 'bearing' in f:
                    bearings[f[0]] = float(f[f.index('bearing') + 1])
        if bearings:
            print('talkers: ' + ', '.join('%s %.1f deg' % kv for kv in sorted(bearings.items())))
    S = int(tr['samples'])
    sp, gr, holds, L, T = [], [], [], [], []
    for line in open(sys.argv[2]):
        f = line.strip().split(',')
        if f[0] == 'S':
            sp.append((int(f[1]), float(f[4]), float(f[11]), f[12], int(f[8])))
        elif f[0] == 'G':
            gr.append((int(f[1]), int(f[2]), int(f[3]),
                       int(f[7]) if len(f) > 9 else 0, int(f[8]) if len(f) > 9 else 0, int(f[9]) if len(f) > 9 else 0,
                       int(f[10]) if len(f) > 10 else 0))
        elif f[0] == 'T':
            T.append(dict(k=int(f[1]), key=int(f[2]), num=int(f[3]), state=int(f[4]), rate=float(f[5]),
                          n=float(f[6]), sd=float(f[9]), halves=float(f[16]), mixed=float(f[17]),
                          mflag=int(f[18]), cyc=int(f[19]), why=','.join(f[20:])))
        elif f[0] == 'H':
            holds.append((int(f[1]), int(f[2]), f[3]))
        elif f[0] == 'L':
            L.append(dict(k=int(f[1]), f=float(f[2]), z=float(f[3]), p=float(f[4]), pa=float(f[5]), pb=float(f[6]),
                          n=int(f[7]), ok=int(f[8]), locked=int(f[9]), jump=float(f[10])))
    held = np.zeros(S, bool)
    for a, b, _ in holds:
        held[max(0, a):min(S, b)] = True
    live_s = (S - held.sum()) / FS
    guard_end = max([b for a, b, k in holds if k == 'g'] + [0])
    pos = np.array([s[0] for s in sp], np.int64)
    ok = np.array([s[3] == '-' for s in sp], bool)
    why = np.array([s[3] for s in sp])
    flat = np.array([s[2] for s in sp])
    da = np.array([g[0] for g in gr], np.int64)
    db_ = np.array([g[1] for g in gr], np.int64)
    dn = np.array([g[2] for g in gr])
    dc = np.array([g[4] for g in gr], bool)
    di = np.array([g[5] for g in gr], bool)
    dk = np.array([g[6] for g in gr], np.int64)
    order = np.argsort(da)
    da, db_, dn, dc, di, dk = da[order], db_[order], dn[order], dc[order], di[order], dk[order]
    # which true gap source a detected group belongs to: its first (else last)
    # spark against every source's sparks - two sources firing at the same
    # instant from two places overlap in time, not in their sparks
    det_src = np.full(len(da), -1)
    tp, ts = [], []
    for si, s in enumerate(tr['sources']):
        if s['kind'] == 'gap':
            tp += [v[0] for v in s['sparks']]
            ts += [si] * len(s['sparks'])
    if tp:
        o = np.argsort(tp)
        tp = np.array(tp, np.int64)[o]
        ts = np.array(ts)[o]
        for col in (da, db_):
            j = np.clip(np.searchsorted(tp, col), 1, len(tp) - 1)
            best = np.where(np.abs(col - tp[j - 1]) <= np.abs(tp[j] - col), j - 1, j)
            hit = np.abs(tp[best] - col) <= 2
            det_src = np.where((det_src < 0) & hit, ts[best], det_src)
    first_lock = next((l['k'] for l in L if l['locked'] and l['k'] >= guard_end), None)
    out = {'live_s': round(live_s, 2)}
    print('%.2f s scored (%.2f s held: %s)' % (live_s, held.sum() / FS,
                                              ', '.join('%s %.2f-%.2f s' % (k, a / FS, b / FS) for a, b, k in holds[:12])
                                              + (' ...' if len(holds) > 12 else '')))

    def near(t, cand, tol):
        """index in cand (sorted) of the nearest within tol of each t, -1 none"""
        if len(cand) == 0:
            return np.full(len(t), -1)
        j = np.clip(np.searchsorted(cand, t), 1, len(cand) - 1)
        lo, hi = cand[j - 1], cand[j]
        best = np.where(np.abs(t - lo) <= np.abs(hi - t), j - 1, j)
        return np.where(np.abs(cand[best] - t) <= tol, best, -1)

    tol = int(0.1e-3 * FS)
    gap_idx, gap_groups, gap_names = [], [], []
    det_true = np.zeros(len(da), bool)      # detected groups that overlap a true gap group
    for si, s in enumerate(tr['sources']):
        if s['kind'] != 'gap':
            continue
        gap_names.append((si, s['name']))
        t = np.array([v[0] for v in s['sparks']], np.int64)
        tl = np.array([v[1] for v in s['sparks']])
        live = ~held[np.clip(t, 0, S - 1)]
        gap_idx.append(t)
        m = near(t, pos, 2)
        found = m >= 0
        passed = found & ok[np.maximum(m, 0)]
        print('%s (gap, %.0f deg): %d true sparks scored' % (s['name'], s.get('bearing', 0), live.sum()))
        res = {}
        for lo_db, hi_db in ((13, 16), (16, 20), (20, 99)):
            sel = live & (tl >= lo_db) & (tl < hi_db)
            if sel.sum():
                print('  sparks %2d-%2d dB: %5d, passed %5.1f %%' % (lo_db, min(hi_db, 99), sel.sum(), 100 * passed[sel].mean()))
                res['%d-%d' % (lo_db, hi_db)] = round(float(passed[sel].mean()), 4)
        rej = why[m[live & found & ~passed]] if (live & found & ~passed).any() else np.array([])
        if len(rej):
            u, c = np.unique(rej, return_counts=True)
            print('  true sparks rejected by:', ', '.join('%s %d' % (a, b) for a, b in zip(u, c)))
        g = s['groups']
        ga = np.array([v[0] for v in g], np.int64)
        gb = np.array([v[1] for v in g], np.int64)
        gn = np.array([v[2] for v in g])
        gl = ~held[np.clip(ga, 0, S - 1)] & ~held[np.clip(gb, 0, S - 1)]
        go = np.argsort(ga)   # the truth lists one polarity's groups, then the other's
        gap_groups.append((ga[go], gb[go]))
        hit = np.zeros(len(g), bool)
        hit2 = np.zeros(len(g), bool)
        rec = np.zeros(len(g), bool)
        stp = np.zeros(len(g), bool)
        for i in np.where(gl)[0]:
            j0 = np.searchsorted(da, ga[i] - int(3e-3 * FS))
            j1 = np.searchsorted(da, gb[i] + tol)
            for j in range(j0, j1):
                if db_[j] >= ga[i] - tol and da[j] <= gb[i] + tol:
                    det_true[j] = True
                    hit[i] = True
                    hit2[i] |= dn[j] >= 2
                    rec[i] |= dc[j]
                    stp[i] |= di[j]
        sel = gl & (gn >= 2)
        if sel.sum():
            print('  groups of 2+: %5d, found %5.1f %%, with 2+ sparks %5.1f %%, recurring %5.1f %%' % (
                sel.sum(), 100 * hit[sel].mean(), 100 * hit2[sel].mean(), 100 * rec[sel].mean()))
            res['groups 2+ sparks'] = round(float(hit2[sel].mean()), 4)
            res['recurring'] = round(float(rec[sel].mean()), 4)
            if first_lock is not None:
                after = sel & (ga > first_lock)
                if after.sum():
                    print('  after the lock: %5.1f %% recurring and in step' % (100 * (rec & stp)[after].mean()))
                    res['in step after lock'] = round(float((rec & stp)[after].mean()), 4)
        out[s['name']] = res

    # what belongs to no gap source
    allgap = np.sort(np.concatenate(gap_idx)) if gap_idx else np.zeros(0, np.int64)
    livep = ok & ~held[np.clip(pos, 0, S - 1)]
    foreign = livep & (near(pos, allgap, 2) < 0)
    gl_live = ~held[np.clip(da, 0, S - 1)] if len(da) else np.zeros(0, bool)
    fg = gl_live & ~det_true
    print('of no gap source, per s: sparks %.2f, groups of 2+ %.2f, recurring %.2f, in step %.2f' % (
        foreign.sum() / max(live_s, 1e-9), (fg & (dn >= 2)).sum() / max(live_s, 1e-9),
        (fg & dc).sum() / max(live_s, 1e-9), (fg & di).sum() / max(live_s, 1e-9)))
    out['foreign_sparks_per_s'] = round(float(foreign.sum() / max(live_s, 1e-9)), 3)
    out['foreign_groups2_per_s'] = round(float((fg & (dn >= 2)).sum() / max(live_s, 1e-9)), 3)
    out['foreign_recurring_per_s'] = round(float((fg & dc).sum() / max(live_s, 1e-9)), 3)
    out['foreign_instep_per_s'] = round(float((fg & di).sum() / max(live_s, 1e-9)), 3)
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
        print('  sparks from %s (%s): %.2f / s' % (s['name'], s['kind'], k.sum() / max(live_s, 1e-9)))

    # --- the mains lock ---------------------------------------------------------
    drops = tr.get('drops', [])

    def true_t(k):
        add = sum(n for a, n in drops if k >= a)
        return (k + add) / FS

    lt = np.arange(len(tr['line_hz'])) * 0.1
    lf = np.array(tr['line_hz'])

    def f_true(k):
        t = true_t(k)
        sel = (lt >= t - LOCK_WINDOW_S) & (lt <= t)
        return float(lf[sel].mean()) if sel.any() else float(np.interp(t, lt, lf))

    Lg = [l for l in L if l['k'] >= guard_end]
    has_gap = any(s['kind'] == 'gap' for s in tr['sources'])
    if has_gap:
        if first_lock is None:
            print('lock: NEVER locked (%d evaluations)' % len(Lg))
            out['lock_s'] = None
        else:
            after = [l for l in Lg if l['k'] >= first_lock]
            fl = np.mean([l['locked'] for l in after])
            err = np.array([(l['f'] - f_true(l['k'])) * 1e3 for l in after if l['locked'] and math.isfinite(l['f'])])
            print('lock: after %.1f s; locked in %.0f %% of the %d evaluations since; frequency error median %.2f mHz, '
                  'max %.2f mHz' % ((first_lock - guard_end) / FS, 100 * fl, len(after), np.median(np.abs(err)),
                                    np.max(np.abs(err))))
            out['lock_s'] = round((first_lock - guard_end) / FS, 2)
            out['locked_share'] = round(float(fl), 4)
            out['f_err_mhz_max'] = round(float(np.max(np.abs(err))), 2)
    else:
        nl = sum(l['locked'] for l in Lg)
        ps = [l['p'] for l in Lg if math.isfinite(l['f'])]
        print('lock: locked in %d of %d evaluations (must be 0); smallest p x trials %.2g' % (
            nl, len(Lg), min(ps) if ps else 1.0))
        out['locked_evals'] = int(nl)
        out['min_p'] = float(min(ps)) if ps else 1.0
    jumps = [(l['k'], l['jump']) for l in L if l['jump'] != 0]
    if drops or jumps:
        for a, n in drops:
            half = n / FS * 2 * float(np.mean(lf))
            print('  drop at %.2f s: %.2f ms = %.2f half-cycles' % (true_t(a) - n / FS, n / FS * 1e3, half))
        for k, ms in jumps:
            print('  jump found at %.2f s: %+.2f ms' % (true_t(k), ms))
        out['jumps'] = len(jumps)

    # --- the sources (stages 6-7) ------------------------------------------------
    if T:
        nums = {}        # key -> (its number, when first numbered)
        for t in T:
            if t['num'] > 0 and t['key'] not in nums:
                nums[t['key']] = (t['num'], t['k'])
        names = dict(gap_names)
        print('sources numbered: %d' % len(nums))
        out['sources'] = len(nums)
        out['source_detail'] = []
        for key, (num, k0) in sorted(nums.items(), key=lambda x: x[1][0]):
            mine = dk == key
            srcs = det_src[mine]
            n = int(mine.sum())
            if n:
                vals, cnt = np.unique(srcs, return_counts=True)
                top = vals[np.argmax(cnt)]
                purity = cnt.max() / n
            else:
                top, purity = -1, 0.0
            lab = names.get(int(top), 'no gap source') if top >= 0 else 'no gap source'
            brg = ''
            truth_b = next((s.get('bearing') for s in tr['sources'] if s['name'] == lab), None)
            d = {'num': num, 'truth': lab, 'purity': round(float(purity), 4), 'groups': n, 'at_s': round(true_t(k0), 1)}
            if ('src%d' % num) in bearings:
                b = bearings['src%d' % num]
                d['bearing'] = b
                if truth_b is not None:
                    err = (b - truth_b + 180) % 360 - 180
                    d['bearing_err'] = round(err, 1)
                    brg = ', bearing %.1f deg (true %.0f: %+.1f)' % (b, truth_b, err)
                else:
                    brg = ', bearing %.1f deg' % b
            # stage 9: halves at the end, the most mixed it looked, flags ever raised
            tk = [t for t in T if t['key'] == key and t['num'] > 0]
            s9 = ''
            if tk:
                d['halves'] = tk[-1].get('halves', 0)
                d['mixed_max'] = max(t.get('mixed', 0) for t in tk)
                d['mixed_flag'] = any(t.get('mflag', 0) for t in tk)
                d['cycling'] = any(t.get('cyc', 0) for t in tk)
                s9 = '; halves %.2f (%s), mixed max %.3f%s%s' % (
                    d['halves'], 'one' if d['halves'] > 0.8 else 'both', d['mixed_max'],
                    ', MIXED' if d['mixed_flag'] else '', ', CYCLING' if d['cycling'] else '')
            print('  #%d (key %d): numbered at %.1f s, %d groups, %.1f %% from %s%s%s' % (
                num, key, true_t(k0), n, 100 * purity, lab, brg, s9))
            out['source_detail'].append(d)
        # every true source: its recurring groups after it was numbered - how many under its number
        for si, name in gap_names:
            mine = (det_src == si) & dc
            keys = dk[mine & (dk > 0)]
            cand = [k for k in set(keys.tolist()) if k in nums]
            if not cand:
                print('  %s: NEVER numbered' % name)
                continue
            main = max(cand, key=lambda k: int((keys == k).sum()))
            after = mine & (da >= nums[main][1])
            share = float((dk[after] == main).mean()) if after.sum() else 0.0
            print('  %s -> #%d: %.1f %% of its recurring groups after that under #%d' % (name, nums[main][0], 100 * share,
                                                                                    nums[main][0]))
            out['complete ' + name] = round(share, 4)
        last = {}
        for t in T:
            last[t['key']] = t
        tent = [t for t in last.values() if t['num'] == 0]
        if tent:
            print('  tentative at the end: %s' % '; '.join('key %d %.0f/s %s' % (t['key'], t['rate'], t['why']) for t in tent[:4]))
    rej = why[~ok & ~held[np.clip(pos, 0, S - 1)]]
    if len(rej):
        u, c = np.unique(rej, return_counts=True)
        print('rejected events:', ', '.join('%s %d' % (a, b) for a, b in zip(u, c)))
    if '--json' in sys.argv:
        print(json.dumps(out))


if __name__ == '__main__':
    main()
