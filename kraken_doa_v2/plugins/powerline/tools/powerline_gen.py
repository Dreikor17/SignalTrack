#!/usr/bin/env python3
# Added in the Dreikor17 fork of krakensdr_suite (not part of the KrakenRF
# original). MIT licence: see ../LICENSE.
"""Synthetic power-line noise scenes on kraken_doa's UCA at 2.4 MHz - test
recordings for the powerline plugin: gap-discharge sources (spark groups
locked to the mains) and the look-alikes it must refuse.

  powerline_gen.py SCENE.json OUT.cu8|OUT.cf32

Every antenna, sample by sample (antenna 0 first), written in 0.1 s pieces.
5 antennas at 2.4 MHz are 24 MB/s as cu8 and 96 MB/s as cf32: keep scenes
short, use cu8, delete them after the test.

  OUT.json        the sidecar the offline decoder reads (rate, channels,
                  rf_hz, radius_m) + each source's settings
  OUT.truth.json  every spark / group / event of every source as sample
                  indexes of OUT (after the dropped stretches), the drops,
                  the mains frequency every 0.1 s - for powerline_check.py
                  and for scoring the plugin

  cu8   8-bit IQ like the receiver's (127.5 + x, clipped to 0..255): a
        strong source clips like the real ADC
  cf32  the same scaled to full scale 1.0 (+-1 clip), no quantisation

Test:  plugins/powerline/build/decoder --file OUT.cu8 --channels 5 --uca 0.3188 --rf 325e6
       (0.3188 m = the 3D-printed template's 400 MHz slot: 0.41 wavelength at 325 MHz)

SCENE (JSON; levels are dB over the complex noise power of one antenna: an
impulse's peak against the noise floor - its strongest SAMPLE is 0 to 2.6 dB
lower, by where the peak falls between two samples):
{
  "rf_hz": 325e6, "seconds": 20, "channels": 5, "radius_m": 0.3188, "seed": 1,
  "noise_lsb": 4.0,           receiver noise rms per I / Q (8-bit LSB)
  "rx": {"bw_hz": 2.0e6,      the receiver's impulse response: a band-limited
         "ring_db": -15,      impulse (windowed sinc, bw two-sided) + a damped
         "ring_us": 1.0,      ring (rel. level, 1/e time, frequency in the
         "ring_hz": 4e5},     baseband; ring_db null = none)
  "line": {"hz": 60,          mains: nominal + offset + an Ornstein-Uhlenbeck
           "offset_mhz": 0,   wander (sigma, correlation time) - the Eastern
           "sigma_mhz": 16.5, Interconnection's 1 s sigma is 16.5 mHz, a time-
           "tau_s": 20,       error correction offsets it by +-20 mHz for hours
           "phase_deg": null},  the reference phase at t = 0 (null = random)
  "drops": [[t_s, ms], ...],  stretches cut out of the recording (samples the
                              plugin never got: its clock doesn't advance)
  "sources": [ ... ]          one object per source, "kind" below; every one
                              has "name", most "bearing" (degrees as the MUSIC
                              DoA plot shows it: CCW from ANT0) and "level_db"
}

Source kinds:
  gap          a bad-hardware gap: a group of sparks near each voltage peak
    "phase_deg": 0            its voltage's phase against the reference (0 /
                              120 / 240 = phases A / B / C, +30 across a delta-wye)
    "level_sd_db": 3          spark-to-spark level spread
    "jitter_us": 40           the group's position, cycle to cycle
    "min_gap_us": 8           sparks of a group at least this far apart
    "pos": {"sparks": [2, 4], "lead_ms": -0.3, "width_ms": 1.0, "rel_db": 0, "miss": 0.02}
    "neg": {...} | null       the positive / negative half-cycle's group: spark
                              count range, centre against the peak, span,
                              level, probability of a missing group; null =
                              that polarity never fires (60 groups/s)
    "on": [[t0, t1], ...]     optional: only then (default: always)
    "bearing_dps": 0          its bearing turns this fast (driving past it)
  dimmer       a triac turning on: ONE impulse per half-cycle
    "phase_deg", "angle_deg": 90 (firing angle from the zero crossing),
    "jitter_us": 5, "ring": {"us": 2, "hz": 3e5, "rel_db": -6} (optional)
  rectifier    diode recovery: one ringing transient per half-cycle, the same
               instant every cycle
    "phase_deg", "angle_deg": 100, "ring": {"us": 3, "hz": 2e5, "rel_db": 0}
  ignition     a petrol engine: single sparks at an RPM-driven rate, not
               locked to the mains
    "rate_hz": 120, "wander_pct": 1.0, "wander_tau_s": 2, "restrike": 0.3,
    "bearing_dps": 0 (a passing car turns), "level_sd_db": 2
  fence        an electric fence arcing at a bad joint: a few sparks once a
               second or so
    "period_s": 1.1, "jitter_ms": 20, "sparks": [3, 8], "width_ms": 0.3
  bursts       digital bursts (ADS-B-like, TDMA)
    "period_ms": 60 (periodic) | "rate_hz": 50 (random times), "width_us": 120,
    "offset_hz": 3e5, "chip_us": 0.5 (on-off keyed chips; 0 = plain carrier)
  carrier      a CW carrier with 120 Hz hum (rectifier ripple, locked to the
               mains: its peaks come every half-cycle) - strong enough, it
               clips at every hum peak
    "offset_hz": 2e5, "hum_depth": 0.5, "phase_deg": 0
  calibration  the receiver's noise source: the SAME noise on every antenna
    "times": [[t0, dur_s], ...]

Antennas: kraken_doa's UCA - ANT0 on +x, the others CLOCKWISE (as
plugins/sdk/tools/uca_scene.py and plugins/radar/tools/radar_gen.py).
"""
import json
import os
import sys

import numpy as np

FS = 2.4e6
C = 299792458.0
GRID_DT = 1e-3          # the mains phase is integrated on this grid
SINC_L = 10             # impulse support: +- this many samples (+ the ring)


class Line:
    """the mains: frequency and phase against time"""

    def __init__(self, cfg, T, rng):
        hz = float(cfg.get('hz', 60))
        off = float(cfg.get('offset_mhz', 0)) * 1e-3
        sig = float(cfg.get('sigma_mhz', 16.5)) * 1e-3
        tau = max(float(cfg.get('tau_s', 20)), GRID_DT)
        n = int(np.ceil(T / GRID_DT)) + 2
        self.t = np.arange(n) * GRID_DT
        a = np.exp(-GRID_DT / tau)
        w = np.empty(n)
        w[0] = rng.normal(0, sig) if sig > 0 else 0
        e = rng.standard_normal(n) * sig * np.sqrt(1 - a * a)
        for k in range(1, n):
            w[k] = w[k - 1] * a + e[k]
        self.f = hz + off + w
        ph0 = cfg.get('phase_deg')
        th0 = np.deg2rad(float(ph0)) if ph0 is not None else rng.uniform(0, 2 * np.pi)
        self.theta = th0 + np.concatenate(([0.0], np.cumsum(2 * np.pi * self.f[:-1] * GRID_DT)))

    def phase(self, t):
        return np.interp(t, self.t, self.theta)

    def times_at(self, target0):
        """every time the reference phase equals target0 (mod 2 pi)"""
        lo, hi = self.theta[0], self.theta[-1]
        n0 = int(np.ceil((lo - target0) / (2 * np.pi)))
        n1 = int(np.floor((hi - target0) / (2 * np.pi)))
        targets = target0 + 2 * np.pi * np.arange(n0, n1 + 1)
        return np.interp(targets, self.theta, self.t)


class Shape:
    """an impulse as the receiver sees it: band-limited, the receiver's ring,
    optionally the source's own ring"""

    def __init__(self, rx, ring=None):
        self.b = float(rx.get('bw_hz', 2.0e6)) / FS
        self.rings = []
        if rx.get('ring_db') is not None:
            self.rings.append((10 ** (float(rx['ring_db']) / 20), float(rx.get('ring_us', 1.0)) * 1e-6 * FS,
                               float(rx.get('ring_hz', 4e5)) / FS))
        if ring:
            self.rings.append((10 ** (float(ring.get('rel_db', 0)) / 20), float(ring.get('us', 2.0)) * 1e-6 * FS,
                               float(ring.get('hz', 3e5)) / FS))
        self.tail = int(np.ceil(max([5 * r[1] for r in self.rings] + [0])))
        # level_db = the peak sample's level: a ring adding to the impulse doesn't raise it
        self.norm = 1.0
        self.norm = 1.0 / np.abs(self(np.arange(-2.0, 2.0 + self.tail, 0.01))).max()

    def __call__(self, tau):
        win = np.where(np.abs(tau) < SINC_L + 1, 0.5 + 0.5 * np.cos(np.pi * tau / (SINC_L + 1)), 0)
        h = (np.sinc(self.b * tau) * win).astype(complex)
        for amp, us, f in self.rings:
            on = tau >= 0
            h = h + np.where(on, amp * np.exp(-np.maximum(tau, 0) / us) * np.exp(2j * np.pi * f * tau), 0)
        return h * self.norm


def on_at(src, t):
    on = src.get('on')
    if not on:
        return True
    return any(a <= t < b for a, b in on)


def ou(n, dt, sig, tau, rng):
    a = np.exp(-dt / max(tau, dt))
    w = np.empty(n)
    w[0] = rng.normal(0, sig)
    e = rng.standard_normal(n) * sig * np.sqrt(1 - a * a)
    for k in range(1, n):
        w[k] = w[k - 1] * a + e[k]
    return w


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        sys.exit(2)
    scene = json.load(open(sys.argv[1]))
    out = sys.argv[2]
    fmt = out.rsplit('.', 1)[-1]
    if fmt not in ('cu8', 'cf32'):
        sys.exit('output: .cu8 or .cf32')
    base = out.rsplit('.', 1)[0]
    for side in (base + '.json', base + '.truth.json'):
        if os.path.abspath(side) == os.path.abspath(sys.argv[1]):
            sys.exit('%s would overwrite the scene: give the output another name' % side)
    M = int(scene.get('channels', 5))
    R = float(scene.get('radius_m', 0.3188))
    rf = float(scene['rf_hz'])
    lam = C / rf
    T = float(scene['seconds'])
    N = int(T * FS)
    rng = np.random.default_rng(int(scene.get('seed', 1)))
    sig_n = float(scene.get('noise_lsb', 4.0))
    noise_p = 2 * sig_n ** 2
    rx = scene.get('rx', {})
    line = Line(scene.get('line', {}), T, rng)
    phi = -2 * np.pi * np.arange(M) / M

    def steer(bearing_deg):
        return np.exp(2j * np.pi * R / lam * np.cos(np.deg2rad(bearing_deg) - phi))

    def amp(level_db):
        return np.sqrt(noise_p * 10 ** (np.asarray(level_db, float) / 10))

    # --- dropped stretches (true sample ranges) ---------------------------------
    drops = sorted((int(t * FS), int(t * FS + ms * 1e-3 * FS)) for t, ms in scene.get('drops', []))
    d_lo = np.array([a for a, b in drops], np.int64)
    d_hi = np.array([b for a, b in drops], np.int64)
    d_cum = np.concatenate(([0], np.cumsum(d_hi - d_lo)))

    def out_idx(k):
        """true sample index -> OUT's, -1 inside a drop (drops don't overlap)"""
        k = np.atleast_1d(np.asarray(k, np.int64))
        if not drops:
            return k
        j = np.searchsorted(d_lo, k, side='right')          # drops that start at or before k
        inside = (j > 0) & (k < d_hi[np.maximum(j - 1, 0)])
        return np.where(inside, -1, k - d_cum[j])

    # --- every impulse: (time s, complex amplitude, bearing deg, shape index) ---
    imp_t, imp_a, imp_b, imp_s = [], [], [], []
    shapes = [Shape(rx)]
    windows = []          # long signals: (kind, source, params) generated per piece
    truth_src = []

    def add_imp(t, a, b, s):
        imp_t.append(t)
        imp_a.append(a)
        imp_b.append(b)
        imp_s.append(s)

    for si, src in enumerate(scene['sources']):
        kind = src['kind']
        name = src.get('name', 'S%d' % si)
        tr = {'name': name, 'kind': kind}
        b0 = float(src.get('bearing', 0))
        if 'bearing' in src:
            tr['bearing'] = b0
        ph = np.deg2rad(float(src.get('phase_deg', 0)))
        lvl = float(src.get('level_db', 20))
        if kind == 'gap':
            sparks, groups = [], []
            sd = float(src.get('level_sd_db', 3))
            dps = float(src.get('bearing_dps', 0))   # a bearing that turns (driving past)
            jit = float(src.get('jitter_us', 40)) * 1e-6
            mg = float(src.get('min_gap_us', 8)) * 1e-6
            for pol, target in (('pos', np.pi / 2), ('neg', 3 * np.pi / 2)):
                g = src.get(pol, {} if pol == 'pos' else None)
                if g is None:
                    continue
                lo_n, hi_n = (int(v) for v in g.get('sparks', [2, 4]))
                lead = float(g.get('lead_ms', -0.3)) * 1e-3
                w = float(g.get('width_ms', 1.0)) * 1e-3
                rel = float(g.get('rel_db', 0))
                miss = float(g.get('miss', 0.02))
                for tp in line.times_at(target - ph):
                    if not on_at(src, tp) or rng.random() < miss:
                        continue
                    n = int(rng.integers(lo_n, hi_n + 1))
                    c = tp + lead + rng.normal(0, jit)
                    off = np.sort(rng.uniform(-w / 2, w / 2, n)) if n > 1 else np.zeros(1)
                    for i in range(1, n):
                        off[i] = max(off[i], off[i - 1] + mg)
                    ts = c + off
                    if ts[0] < 0 or ts[-1] >= T:
                        continue
                    lv = lvl + rel + rng.normal(0, sd, n)
                    for t, l in zip(ts, lv):
                        add_imp(t, amp(l) * np.exp(1j * rng.uniform(0, 2 * np.pi)), b0 + dps * t, 0)
                        sparks.append((t, float(l), pol))
                    groups.append((ts[0], ts[-1], n, pol))
            tr['_sparks'] = sparks
            tr['_groups'] = groups
        elif kind in ('dimmer', 'rectifier'):
            shapes.append(Shape(rx, src.get('ring', {'us': 3, 'hz': 2e5, 'rel_db': 0} if kind == 'rectifier' else None)))
            sh = len(shapes) - 1
            ang = np.deg2rad(float(src.get('angle_deg', 90 if kind == 'dimmer' else 100)))
            jit = float(src.get('jitter_us', 5 if kind == 'dimmer' else 1)) * 1e-6
            ev = []
            for half in (0.0, np.pi):
                for t in line.times_at(ang + half - ph):
                    t = t + rng.normal(0, jit)
                    if 0 <= t < T and on_at(src, t):
                        l = lvl + rng.normal(0, 0.5)
                        # a rectifier's ring starts the same way every cycle: a fixed phase
                        p0 = rng.uniform(0, 2 * np.pi) if kind == 'dimmer' else (0.0 if half == 0 else np.pi)
                        add_imp(t, amp(l) * np.exp(1j * p0), b0, sh)
                        ev.append((t, float(l)))
            tr['_events'] = ev
        elif kind == 'ignition':
            rate = float(src.get('rate_hz', 120))
            wp = float(src.get('wander_pct', 1.0)) / 100
            wt = float(src.get('wander_tau_s', 2))
            rs = float(src.get('restrike', 0.3))
            sd = float(src.get('level_sd_db', 2))
            dps = float(src.get('bearing_dps', 0))
            wn = ou(int(T / 0.01) + 2, 0.01, wp, wt, rng)
            ev = []
            t = rng.uniform(0, 1 / rate)
            while t < T:
                l = lvl + rng.normal(0, sd)
                b = b0 + dps * t
                if on_at(src, t):
                    add_imp(t, amp(l) * np.exp(1j * rng.uniform(0, 2 * np.pi)), b, 0)
                    if rng.random() < rs:
                        add_imp(t + rng.uniform(2e-6, 5e-6), amp(l - 3) * np.exp(1j * rng.uniform(0, 2 * np.pi)), b, 0)
                    ev.append((t, float(l)))
                t += 1 / (rate * (1 + wn[min(int(t / 0.01), len(wn) - 1)]))
            tr['_events'] = ev
        elif kind == 'fence':
            per = float(src.get('period_s', 1.1))
            jit = float(src.get('jitter_ms', 20)) * 1e-3
            lo_n, hi_n = (int(v) for v in src.get('sparks', [3, 8]))
            w = float(src.get('width_ms', 0.3)) * 1e-3
            groups = []
            t = rng.uniform(0, per)
            while t < T - w:
                if on_at(src, t):
                    n = int(rng.integers(lo_n, hi_n + 1))
                    ts = t + np.sort(rng.uniform(0, w, n))
                    for tt in ts:
                        add_imp(tt, amp(lvl + rng.normal(0, 2)) * np.exp(1j * rng.uniform(0, 2 * np.pi)), b0, 0)
                    groups.append((ts[0], ts[-1], n, 'pos'))
                t += per + rng.normal(0, jit)
            tr['_groups'] = groups
        elif kind == 'bursts':
            width = float(src.get('width_us', 120)) * 1e-6
            bl = []
            if 'period_ms' in src:
                per = float(src['period_ms']) * 1e-3
                t = rng.uniform(0, per)
                while t < T - width:
                    bl.append(t)
                    t += per
            else:
                r = float(src.get('rate_hz', 50))
                t = rng.exponential(1 / r)
                while t < T - width:
                    bl.append(t)
                    t += rng.exponential(1 / r)
            bl = [t for t in bl if on_at(src, t)]
            windows.append(('bursts', si, {'starts': np.array(bl), 'width': width, 'a': float(amp(lvl)),
                                           'f': float(src.get('offset_hz', 3e5)) / FS,
                                           'chip': float(src.get('chip_us', 0.5)) * 1e-6, 'steer': steer(b0),
                                           'seed': int(rng.integers(1 << 30))}))
            tr['_windows'] = [(t, t + width) for t in bl]
        elif kind == 'carrier':
            windows.append(('carrier', si, {'a': float(amp(lvl)), 'f': float(src.get('offset_hz', 2e5)) / FS,
                                            'd': float(src.get('hum_depth', 0.5)), 'ph': ph,
                                            'p0': rng.uniform(0, 2 * np.pi), 'steer': steer(b0)}))
        elif kind == 'calibration':
            tl = [(float(a), float(a) + float(d)) for a, d in src.get('times', [])]
            windows.append(('calibration', si, {'times': tl, 'a': float(amp(lvl))}))
            tr['_windows'] = tl
        else:
            sys.exit('unknown source kind: %s' % kind)
        truth_src.append(tr)

    order = np.argsort(np.array(imp_t)) if imp_t else np.zeros(0, int)
    imp_t = np.array(imp_t)[order] if imp_t else np.zeros(0)
    imp_a = np.array(imp_a, complex)[order] if len(order) else np.zeros(0, complex)
    imp_b = np.array(imp_b)[order] if len(order) else np.zeros(0)
    imp_s = np.array(imp_s, int)[order] if len(order) else np.zeros(0, int)
    margin = SINC_L + 2 + max(s.tail for s in shapes)

    # --- write ---------------------------------------------------------------
    PIECE = int(0.1 * FS)
    clipped = 0
    written = 0
    with open(out, 'wb') as fo:
        for c0 in range(0, N, PIECE):
            c1 = min(N, c0 + PIECE)
            n = c1 - c0
            x = (rng.standard_normal((n, M)) + 1j * rng.standard_normal((n, M))) * sig_n
            k = np.arange(c0, c1)
            tk = k / FS
            lo = np.searchsorted(imp_t, (c0 - margin) / FS)
            hi = np.searchsorted(imp_t, (c1 + SINC_L + 1) / FS)
            for i in range(lo, hi):
                t = imp_t[i]
                sh = shapes[imp_s[i]]
                kc = t * FS
                k0 = max(c0, int(np.floor(kc)) - SINC_L - 1)
                k1 = min(c1, int(np.ceil(kc)) + SINC_L + 2 + sh.tail)
                if k1 <= k0:
                    continue
                kk = np.arange(k0, k1)
                s = imp_a[i] * sh(kk - kc)
                x[kk - c0, :] += s[:, None] * steer(imp_b[i])[None, :]
            for kind, si, p in windows:
                if kind == 'carrier':
                    th = line.phase(tk)
                    env = p['a'] * (1 + p['d'] * np.cos(2 * (th + p['ph'])))
                    s = env * np.exp(1j * (2 * np.pi * p['f'] * k + p['p0']))
                    x += s[:, None] * p['steer'][None, :]
                elif kind == 'calibration':
                    for a, b in p['times']:
                        ka, kb = max(c0, int(a * FS)), min(c1, int(b * FS))
                        if kb > ka:
                            z = (rng.standard_normal(kb - ka) + 1j * rng.standard_normal(kb - ka)) * p['a'] / np.sqrt(2)
                            x[ka - c0:kb - c0, :] += z[:, None]
                else:   # bursts
                    st = p['starts']
                    j0 = np.searchsorted(st, (c0 / FS) - p['width'])
                    j1 = np.searchsorted(st, c1 / FS)
                    for j in range(j0, j1):
                        a = st[j]
                        ka, kb = max(c0, int(np.ceil(a * FS))), min(c1, int(np.ceil((a + p['width']) * FS)))
                        if kb <= ka:
                            continue
                        kk = np.arange(ka, kb)
                        if p['chip'] > 0:
                            nch = int(np.ceil(p['width'] / p['chip'])) + 1
                            chips = np.random.default_rng(p['seed'] + j).integers(0, 2, nch)
                            on = chips[np.minimum(((kk / FS - a) / p['chip']).astype(int), nch - 1)]
                        else:
                            on = np.ones(len(kk))
                        s = p['a'] * on * np.exp(1j * (2 * np.pi * p['f'] * kk + (p['seed'] + j) % 628 / 100))
                        x[kk - c0, :] += s[:, None] * p['steer'][None, :]
            # the dropped stretches never reach the file
            keep = np.ones(n, bool)
            for a, b in drops:
                if b > c0 and a < c1:
                    keep[max(a, c0) - c0:min(b, c1) - c0] = False
            x = x[keep]
            if fmt == 'cu8':
                re = np.rint(127.5 + x.real)
                im = np.rint(127.5 + x.imag)
                clipped += int(np.count_nonzero((re < 0) | (re > 255) | (im < 0) | (im > 255)))
                u = np.empty((len(x), M, 2), np.uint8)
                u[:, :, 0] = np.clip(re, 0, 255)
                u[:, :, 1] = np.clip(im, 0, 255)
                u.tofile(fo)
            else:
                y = x / 127.5
                clipped += int(np.count_nonzero((np.abs(y.real) > 1) | (np.abs(y.imag) > 1)))
                y = np.clip(y.real, -1, 1) + 1j * np.clip(y.imag, -1, 1)
                y.astype(np.complex64).tofile(fo)
            written += len(x)

    # --- the truth, in OUT's sample indexes ----------------------------------------
    def idx(t):
        return out_idx(np.rint(np.asarray(t, float) * FS).astype(np.int64))

    summary = []
    for src, tr in zip(scene['sources'], truth_src):
        s = {k: v for k, v in src.items() if k not in ('name', 'kind')}
        summary.append(dict({'name': tr['name'], 'kind': tr['kind']}, **s))
        if '_sparks' in tr:
            sp = tr.pop('_sparks')
            o = idx([v[0] for v in sp])
            tr['sparks'] = [[int(a), round(v[1], 2), v[2]] for a, v in zip(o, sp) if a >= 0]
        if '_groups' in tr:
            gr = tr.pop('_groups')
            oa, ob = idx([g[0] for g in gr]), idx([g[1] for g in gr])
            tr['groups'] = [[int(a), int(b), g[2], g[3]] for a, b, g in zip(oa, ob, gr) if a >= 0 and b >= 0]
        if '_events' in tr:
            ev = tr.pop('_events')
            o = idx([v[0] for v in ev])
            tr['events'] = [[int(a), round(v[1], 2)] for a, v in zip(o, ev) if a >= 0]
        if '_windows' in tr:
            wl = tr.pop('_windows')
            tr['windows'] = [[int(a), int(b)] for a, b in zip(idx([w[0] for w in wl]), idx([w[1] for w in wl]))
                             if a >= 0 and b >= 0]
    tl = np.arange(0, T, 0.1)
    truth = {'rate': FS, 'channels': M, 'rf_hz': rf, 'radius_m': R, 'noise_lsb': sig_n,
             'samples': written, 'clipped_values': clipped,
             'drops': [[int(a - d_cum[i]), int(b - a)] for i, (a, b) in enumerate(drops)],   # OUT index, samples cut
             'line_hz': [round(float(v), 5) for v in np.interp(tl, line.t, line.f)],
             'line_phase0_rad': float(line.theta[0]),
             'sources': truth_src}
    side = {'rate': FS, 'channels': M, 'rf_hz': rf, 'radius_m': R, 'noise_lsb': sig_n,
            'generator': 'powerline_gen.py', 'truth': os.path.basename(base + '.truth.json'), 'sources': summary}
    json.dump(side, open(base + '.json', 'w'), indent=1)
    json.dump(truth, open(base + '.truth.json', 'w'))
    for tr in truth_src:
        bits = []
        if 'groups' in tr:
            bits.append('%d groups' % len(tr['groups']))
        if 'sparks' in tr:
            bits.append('%d sparks' % len(tr['sparks']))
        if 'events' in tr:
            bits.append('%d events' % len(tr['events']))
        if 'windows' in tr:
            bits.append('%d windows' % len(tr['windows']))
        print('%-12s %-11s %s%s' % (tr['name'], tr['kind'],
                                    'bearing %6.1f  ' % tr['bearing'] if 'bearing' in tr else '', ', '.join(bits)))
    print('%s: %d antennas, %.2f s at 2.4 MHz (%s), %d values clipped, %d drops' % (
        out, M, written / FS, fmt, clipped, len(drops)))


if __name__ == '__main__':
    main()
