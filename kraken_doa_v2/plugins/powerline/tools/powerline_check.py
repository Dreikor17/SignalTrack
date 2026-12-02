#!/usr/bin/env python3
# Added in the Dreikor17 fork of krakensdr_suite (not part of the KrakenRF
# original). MIT licence: see ../LICENSE.
"""Checks a powerline_gen.py recording against its own truth file - the
generator's test: what the truth says is in the recording is there.

  powerline_check.py OUT.cu8|OUT.cf32

Per source kind:
  every recording  the size, the noise floor of every antenna
  gap              the strong sparks' peaks at their indexes and levels, their
                   bearing (a beam scan of each peak's 5 antennas), groups per
                   second, each group's place in the mains cycle (from the
                   truth's mains frequency) against the scene's lead
  dimmer / rectifier  one event per half-cycle at the firing angle
  ignition         events per second; NOT in step with the mains
  fence            groups per second (about 1)
  bursts           the power inside the bursts
  carrier          clipping comes at the hum peaks (120 Hz)
  calibration      the floor rises by its level on every antenna, the same
                   noise on all of them
Exit 1 when a check fails.
"""
import json
import sys

import numpy as np

FS = 2.4e6
C = 299792458.0
fails = []


def check(ok, what):
    print('  %s %s' % ('ok  ' if ok else 'FAIL', what))
    if not ok:
        fails.append(what)


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        sys.exit(2)
    path = sys.argv[1]
    base, fmt = path.rsplit('.', 1)
    side = json.load(open(base + '.json'))
    tr = json.load(open(base + '.truth.json'))
    M = int(tr['channels'])
    S = int(tr['samples'])
    if fmt == 'cu8':
        raw = np.memmap(path, np.uint8, 'r')
        check(raw.size == S * M * 2, 'size: %d samples x %d antennas' % (S, M))
        raw = raw.reshape(S, M, 2)

        def get(a, b):
            v = raw[a:b].astype(np.float32) - 127.5
            return v[..., 0] + 1j * v[..., 1]

        full = 127.5
    else:
        raw = np.memmap(path, np.complex64, 'r')
        check(raw.size == S * M, 'size: %d samples x %d antennas' % (S, M))
        raw = raw.reshape(S, M)

        def get(a, b):
            return raw[a:b].astype(np.complex128) * 127.5

        full = 127.5
    sig_n = float(tr['noise_lsb'])
    noise_p = 2 * sig_n ** 2
    R = float(tr['radius_m'])
    lam = C / float(tr['rf_hz'])
    phi = -2 * np.pi * np.arange(M) / M
    grid = np.arange(0, 360, 0.5)
    A = np.exp(2j * np.pi * R / lam * np.cos(np.deg2rad(grid)[:, None] - phi[None, :]))   # (grid, M)

    # the floor: the quietest of 0.2 s at 7 places, median power (robust to the
    # sources; a calibration window raises it everywhere it lies)
    meds = []
    for f in np.linspace(0.05, 0.85, 7):
        a = int(f * S)
        meds.append(np.median(np.abs(get(a, min(S, a + int(0.2 * FS)))) ** 2, axis=0) / np.log(2))
    med = min(meds, key=lambda v: float(np.mean(v)))
    rms = np.sqrt(med / 2)
    print('noise rms per I / Q:', ' '.join('%.2f' % v for v in rms))
    check(np.all(np.abs(rms / sig_n - 1) < 0.15) or tr['sources'] and any(s['kind'] in ('carrier', 'bursts') for s in tr['sources']),
          'floor within 15 %% of %.1f LSB (skipped with a carrier / bursts)' % sig_n)

    # true time of an OUT index (the drops put back)
    drops = tr.get('drops', [])

    def true_t(k):
        k = np.asarray(k, np.int64)
        add = np.zeros_like(k)
        for a, n in drops:
            add += np.where(k >= a, n, 0)
        return (k + add) / FS

    # the mains phase from the truth's frequency every 0.1 s
    lt = np.arange(len(tr['line_hz'])) * 0.1
    lf = np.array(tr['line_hz'])
    fine = np.arange(0, lt[-1] + 0.1, 1e-3)
    ff = np.interp(fine, lt, lf)
    th = float(tr['line_phase0_rad']) + np.concatenate(([0.0], np.cumsum(2 * np.pi * ff[:-1] * 1e-3)))

    def mains(t):
        return np.interp(t, fine, th)

    print('mains: %.4f .. %.4f Hz (mean %.4f)' % (lf.min(), lf.max(), lf.mean()))

    for si, s in enumerate(tr['sources']):
        cfg = side['sources'][si]
        kind = s['kind']
        print('%s (%s)' % (s['name'], kind))
        dur = S / FS
        if kind == 'gap':
            sp = np.array([v[0] for v in s['sparks']], np.int64)
            lv = np.array([v[1] for v in s['sparks']])
            # isolated strong sparks: no other spark within 24 samples
            iso = np.ones(len(sp), bool)
            iso[1:] &= np.diff(sp) > 24
            iso[:-1] &= np.diff(sp) > 24
            pick = np.where(iso & (lv >= 15) & (sp > 2) & (sp < S - 3))[0]
            if len(pick) > 400:
                pick = pick[np.linspace(0, len(pick) - 1, 400).astype(int)]
            peaks, fits, bears, unclipped = [], [], [], 0
            for i in pick:
                w = get(int(sp[i]) - 2, int(sp[i]) + 3)
                if np.any(np.abs(w.real) >= full - 0.5) or np.any(np.abs(w.imag) >= full - 0.5):
                    continue
                unclipped += 1
                p = np.abs(w) ** 2
                j = int(np.argmax(p.mean(axis=1)))
                peaks.append(10 * np.log10(p[j].mean() / noise_p) - lv[i])
                v = w[j]
                bf = np.abs(A.conj() @ v) ** 2 / (M * np.vdot(v, v).real)
                fits.append(bf.max())
                bears.append(grid[int(np.argmax(bf))])
            peaks = np.array(peaks)
            check(unclipped >= 20, '%d strong unclipped isolated sparks to look at' % unclipped)
            if unclipped:
                print('    peak - truth level: median %+.1f dB, 5th pct %+.1f dB' % (np.median(peaks), np.percentile(peaks, 5)))
                check(np.median(peaks) > -3 and np.median(peaks) < 1.5, 'spark peaks at their truth level (median within -3 .. +1.5 dB)')
                bd = (np.array(bears) - s['bearing'] + 180) % 360 - 180
                print('    bearing: median error %+.1f deg, fit %.3f' % (np.median(bd), np.median(fits)))
                check(abs(np.median(bd)) <= 1.0 and np.median(fits) > 0.9, 'sparks arrive from %.0f deg' % s['bearing'])
            g = s['groups']
            pols = set(v[3] for v in g)
            exp = (120 if len(pols) == 2 else 60)
            rate = len(g) / dur
            print('    %d groups, %.1f / s, %.2f sparks / group' % (len(g), rate, len(sp) / max(1, len(g))))
            check(0.85 * exp < rate <= exp * 1.01, '%d groups / s expected (less the misses)' % exp)
            ph = np.deg2rad(float(cfg.get('phase_deg', 0)))
            for pol, target in (('pos', np.pi / 2), ('neg', 3 * np.pi / 2)):
                gg = [v for v in g if v[3] == pol]
                if not gg:
                    continue
                c = true_t([(v[0] + v[1]) // 2 for v in gg])
                # where in the cycle: seconds after the source's peak of this polarity
                d = (mains(c) + ph - target + np.pi) % (2 * np.pi) - np.pi
                f0 = float(np.mean(lf))
                off_ms = d / (2 * np.pi * f0) * 1e3
                lead = float((cfg.get(pol) or {}).get('lead_ms', -0.3))
                print('    %s groups: %+.3f ms from the peak (sd %.3f ms), scene lead %+.2f ms' % (
                    pol, np.median(off_ms), np.std(off_ms), lead))
                check(abs(np.median(off_ms) - lead) < 0.1, '%s groups sit at the scene\'s place in the mains cycle' % pol)
        elif kind in ('dimmer', 'rectifier'):
            ev = np.array([v[0] for v in s['events']], np.int64)
            rate = len(ev) / dur
            print('    %d events, %.1f / s' % (len(ev), rate))
            check(118 < rate < 121, 'one per half-cycle (120 / s)')
            ang = np.deg2rad(float(cfg.get('angle_deg', 90 if kind == 'dimmer' else 100)))
            ph = np.deg2rad(float(cfg.get('phase_deg', 0)))
            d = (mains(true_t(ev)) + ph - ang + np.pi / 2) % np.pi - np.pi / 2
            print('    firing angle: %+.2f deg from the scene\'s' % np.rad2deg(np.median(d)))
            check(abs(np.rad2deg(np.median(d))) < 1.0, 'at the scene\'s firing angle')
            pk = []
            for k in ev[:: max(1, len(ev) // 200)]:
                w = get(int(k) - 2, int(k) + 3)
                pk.append(10 * np.log10((np.abs(w) ** 2).mean(axis=1).max() / noise_p))
            print('    peak level: median %.1f dB (scene %s)' % (np.median(pk), cfg.get('level_db')))
            check(abs(np.median(pk) - float(cfg.get('level_db'))) < 3, 'events at their level')
        elif kind == 'ignition':
            ev = np.array([v[0] for v in s['events']], np.int64)
            on = cfg.get('on')
            span = sum(b - a for a, b in on) if on else dur
            rate = len(ev) / span
            print('    %d sparks, %.1f / s (scene %s)' % (len(ev), rate, cfg.get('rate_hz')))
            check(abs(rate / float(cfg.get('rate_hz', 120)) - 1) < 0.05, 'at the scene\'s rate')
            # not locked: the place in the mains half-cycle spreads over it
            d = (2 * mains(true_t(ev))) % (2 * np.pi)
            R1 = abs(np.mean(np.exp(1j * d)))
            print('    phase clustering at 120 Hz: %.3f' % R1)
            check(R1 < 0.5, 'not in step with the mains over the scene')
        elif kind == 'fence':
            g = s['groups']
            rate = len(g) / dur
            print('    %d groups, %.2f / s' % (len(g), rate))
            check(0.7 < rate < 1.2, 'about one a second')
        elif kind == 'bursts':
            w = s['windows'][: 50]
            pw = []
            for a, b in w:
                b = min(b, a + 2400)
                pw.append(10 * np.log10((np.abs(get(a, b)) ** 2).mean() / noise_p))
            print('    %d bursts, power inside %.1f dB over the floor' % (len(s['windows']), np.median(pw)))
            check(np.median(pw) > float(cfg['level_db']) - 6, 'bursts are there')
        elif kind == 'carrier':
            n = min(S, int(2 * FS))
            x = get(0, n)
            cl = ((np.abs(x.real) >= full - 0.5) | (np.abs(x.imag) >= full - 0.5)).any(axis=1)
            print('    %.2f %% of samples clipped' % (100 * cl.mean()))
            check(cl.mean() > 0.001, 'it clips')
            # clipping at the hum peaks: in step with twice the mains
            k = np.where(cl)[0]
            d = (2 * (mains(true_t(k)) + np.deg2rad(float(cfg.get('phase_deg', 0))))) % (2 * np.pi)
            R1 = abs(np.mean(np.exp(1j * d)))
            print('    clipping\'s phase clustering at 120 Hz: %.3f' % R1)
            check(R1 > 0.8, 'clipping comes every half-cycle, at the hum peaks')
        elif kind == 'calibration':
            for a, b in s['windows']:
                m0 = (a + b) // 2
                x = get(m0, min(b, m0 + 48000))
                p = (np.abs(x) ** 2).mean(axis=0)
                rise = 10 * np.log10(p / noise_p)
                cc = abs(np.vdot(x[:, 0], x[:, 1])) / np.sqrt(np.vdot(x[:, 0], x[:, 0]).real * np.vdot(x[:, 1], x[:, 1]).real)
                print('    window at %.2f s: floor +%.1f dB, antenna 0/1 coherence %.3f' % (true_t(a) if np.ndim(true_t(a)) == 0 else true_t(a), rise.mean(), cc))
                check(abs(rise.mean() - float(cfg['level_db'])) < 1.5 and cc > 0.98, 'the noise source on every antenna')
    if drops:
        print('drops (OUT index, samples cut):', drops)
    print('%d check(s) failed' % len(fails) if fails else 'all checks passed')
    sys.exit(1 if fails else 0)


if __name__ == '__main__':
    main()
