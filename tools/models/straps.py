#!/usr/bin/env python3
"""Straps, buckles and chains that the games only paint on a body, as things of their own: each is traced once on the part's
surface rolled out flat (round its axis, or along a foot; a hanging cloth: as it is) and built there with a thickness."""
import numpy as np


def norm(v): return v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-9)


class Roll:
    """A part's surface by angle round an axis (degrees, 0 ahead, 90 on its left) and height: how far out it lies, and where in the texture.
    axis 'y': round an upright line through mid; 'x': round a line from heel to toe (the height is then x, 0 degrees on top); 'flat': z and y, seen from ahead (or 'back'); 'left' and 'right': x and y, seen from there."""
    A, H = 1440, 4                                                        # steps round, steps to a unit of height
    def __init__(s, p, t, u, page, axis='y', mid=(0, 0)):
        s.axis, s.mid = axis, np.array(mid, float); a, h, r = s.flat(p); s.h0 = h.min() - 1; s.n = int(np.ptp(h) * s.H) + 2 * s.H + 1; s.R = np.full((s.n, s.A), -1e9); s.T = np.full((s.n, s.A), -1); s.B = np.zeros((s.n, s.A, 2)); s.u, s.page = u, page
        a = a * s.A / 360; h = (h - s.h0) * s.H; way = np.sign
        for k, q in enumerate(t):
            x, y, z = a[q].copy(), h[q], r[q]
            if axis in ('x', 'y'): x[x - x[0] > s.A / 2] -= s.A; x[x - x[0] < -s.A / 2] += s.A
            x0, x1, y0, y1 = int(np.floor(x.min())), int(np.ceil(x.max())), max(int(np.floor(y.min())), 0), min(int(np.ceil(y.max())), s.n - 1); d = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0])
            if abs(d) < 1e-9 or x1 - x0 > s.A / 3: continue
            X, Y = np.meshgrid(np.arange(x0, x1 + 1), np.arange(y0, y1 + 1)); b = ((X - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (Y - y[0])) / d; c = ((x[1] - x[0]) * (Y - y[0]) - (X - x[0]) * (y[1] - y[0])) / d; ok = (b > -1e-3) & (c > -1e-3) & (b + c < 1.001)
            if not ok.any(): continue
            X, Y, b, c = X[ok] % s.A, Y[ok], b[ok], c[ok]; v = z[0] + b * (z[1] - z[0]) + c * (z[2] - z[0]); m = v > s.R[Y, X]; s.R[Y[m], X[m]] = v[m]; s.T[Y[m], X[m]] = k; s.B[Y[m], X[m]] = np.c_[b[m], c[m]]
        hole = s.T < 0; R = s.R.copy(); R[hole] = np.nan
        for _ in range(400):                                              # (what no ray meets: as its neighbours)
            bad = np.isnan(R)
            if not bad.any(): break
            z = np.stack([np.roll(R, 1, 1), np.roll(R, -1, 1), np.vstack([R[1:], R[-1:] * np.nan]), np.vstack([R[:1] * np.nan, R[:-1]])])
            with np.errstate(all='ignore'): import warnings; warnings.simplefilter('ignore'); R = np.where(bad, np.nanmean(z, 0), R)
        s.S = np.nan_to_num(R, nan=0.)
    def flat(s, p):
        if s.axis == 'y': d = p[:, [0, 2]] - s.mid; return np.degrees(np.arctan2(d[:, 1], d[:, 0])) % 360, p[:, 1], np.hypot(*d.T)
        if s.axis == 'x': d = p[:, [1, 2]] - s.mid; return np.degrees(np.arctan2(d[:, 1], d[:, 0])) % 360, p[:, 0], np.hypot(*d.T)
        if s.axis in ('left', 'right'): return (p[:, 0] + 90) % 360, p[:, 1], p[:, 2] * (-1 if s.axis == 'right' else 1)
        return (p[:, 2] + 90) % 360, p[:, 1], p[:, 0] * (-1 if s.axis == 'back' else 1)
    def at(s, a, h, what=None):
        """How far out the surface lies there (smoothed between its steps)"""
        M = s.S if what is None else what; x = np.asarray(a, float) * s.A / 360; y = np.clip((np.asarray(h, float) - s.h0) * s.H, 0, s.n - 1.001); i, j = np.floor(x).astype(int), y.astype(int); f, g = x - i, y - j
        return (M[j, i % s.A] * (1 - f) + M[j, (i + 1) % s.A] * f) * (1 - g) + (M[j + 1, i % s.A] * (1 - f) + M[j + 1, (i + 1) % s.A] * f) * g
    def solid(s, a, h, r):
        """Rolled up again -> points"""
        a = np.asarray(a, float); q = np.radians(a)
        if s.axis == 'y': return np.stack([s.mid[0] + r * np.cos(q), h * np.ones_like(r), s.mid[1] + r * np.sin(q)], -1)
        if s.axis == 'x': return np.stack([h * np.ones_like(r), s.mid[0] + r * np.cos(q), s.mid[1] + r * np.sin(q)], -1)
        if s.axis in ('left', 'right'): return np.stack([a - 90, h * np.ones_like(r), r * (-1 if s.axis == 'right' else 1)], -1)
        return np.stack([r * (-1 if s.axis == 'back' else 1), h * np.ones_like(r), a - 90], -1)
    def place(s, a, h):
        """-> which triangle there, and where in the texture"""
        x = np.round(np.asarray(a, float) * s.A / 360).astype(int) % s.A; y = np.clip(np.round((np.asarray(h, float) - s.h0) * s.H).astype(int), 0, s.n - 1); k = s.T[y, x]; b = s.B[y, x]; q = s.u[k]; return k, q[:, 0] + b[:, :1] * (q[:, 1] - q[:, 0]) + b[:, 1:] * (q[:, 2] - q[:, 0])


AWAY = {'flat': np.array([1., 0, 0]), 'back': np.array([-1., 0, 0]), 'left': np.array([0, 0, 1.]), 'right': np.array([0, 0, -1.])}


def curve(q, closed, step=.9, flat=False):
    """A smooth line through points, at even steps"""
    q = np.array(q, float); n = len(q)
    if flat or n < 3: c = np.concatenate([q[i] + (q[i + 1] - q[i]) * np.linspace(0, 1, 40, endpoint=False)[:, None] for i in range(n - 1)] + [q[-1:]])
    else:
        k = (lambda i: q[i % n]) if closed else (lambda i: q[i] if 0 <= i < n else 2 * q[max(min(i, n - 1), 0)] - q[1 if i < 0 else n - 2]); c = []; x = np.linspace(0, 1, 24, endpoint=False)[:, None]
        for i in range(n if closed else n - 1): a, b, d, e = k(i - 1), k(i), k(i + 1), k(i + 2); c.append(.5 * (2 * b + (d - a) * x + (2 * a - 5 * b + 4 * d - e) * x ** 2 + (3 * b - a - 3 * d + e) * x ** 3))
        c = np.concatenate(c + ([q[:1]] if closed else [q[-1:]]))
    return c


class Page:
    """What they wear: a picture of palette numbers, strips of the games' own painting laid straight, and patches of one material from dark to light"""
    K = 1.5                                                               # dots to a unit
    def __init__(s, ramps, light={}): s.light = {**ramps, **{k: tuple(v) for k, v in light.items()}}; s.P = np.zeros((1024, 1024), 'u1'); s.x = s.y = 2; s.row = 0; s.ramps = ramps; s.patches = {}
    def add(s, a):
        h, w = a.shape
        if s.x + w + 4 > 1024: s.x, s.y, s.row = 2, s.y + s.row + 5, 0
        x, y = s.x, s.y; s.P[y:y + h, x:x + w] = a; s.x += w + 5; s.row = max(s.row, h); return x, y
    def patch(s, name):
        if name not in s.patches: lo, hi = s.light[name]; x, y = s.add(np.repeat(np.round(np.linspace(hi, lo, 26)).astype('u1')[:, None], 8, 1)); s.patches[name] = (x + 4, y + 1.5, 23.)
        return s.patches[name]


class Shop:
    def __init__(s, roll, page, sheet, pg): s.r, s.page, s.pg, s.out = roll, page, pg, []; s.sheet = {int(g): sheet(int(g)) for g in np.unique(pg)}
    def put(s, p, n, t, uv):
        t = np.array(t); f = np.cross(p[t[:, 1]] - p[t[:, 0]], p[t[:, 2]] - p[t[:, 0]]); bad = (f * n[t].sum(1)).sum(1) > 0;      # (wound as the rest is)
        t[bad] = t[bad][:, ::-1]; s.out.append((p, n, t, uv[t]))
    def frame(s, a, h):
        """The surface there: point, the ways of more angle and more height, and out"""
        R = lambda a, h: s.r.solid(a, h, s.r.at(a, h, s.soft)); e = 1.; pa = (R(a + e, h) - R(a - e, h)) / (2 * e); ph = (R(a, h + e) - R(a, h - e)) / (2 * e); n = norm(np.cross(ph, pa)); o = R(a, h); c = o - (s.r.solid(a, h, np.zeros_like(o[..., 0])) if s.r.axis in ('x', 'y') else o - AWAY[s.r.axis]); n = n * np.sign((n * c).sum(-1, keepdims=True) + 1e-9); return o, pa, ph, n
    @property
    def soft(s):
        if not hasattr(s.r, 'soft'):                                      # (straps lie taut: over the small hollows, not into them)
            S = s.r.S; q = S.copy()
            for _ in range(2):
                for ax, k in ((1, 9), (0, 5)): z = np.pad(q, [(k, k) if i == ax else (0, 0) for i in (0, 1)], mode='wrap' if ax else 'edge'); c = np.cumsum(np.insert(z, 0, 0, ax), ax); w = 2 * k + 1; q = (np.take(c, np.arange(w, c.shape[ax]), ax) - np.take(c, np.arange(0, c.shape[ax] - w), ax)) / w
            s.r.soft = np.maximum(q, S * .5 + q * .5)
        return s.r.soft
    def over(s, pa, ph, v):
        """How much angle and height a step v in space is (on the surface)"""
        A, B, C = (pa * pa).sum(-1), (pa * ph).sum(-1), (ph * ph).sum(-1); x, y = (v * pa).sum(-1), (v * ph).sum(-1); d = np.maximum(A * C - B * B, 1e-9); return (x * C - y * B) / d, (y * A - x * B) / d
    def strap(s, at, wide, thick=1.1, closed=False, of='leather', lift=0., paint=True, straight=False, **_):
        if isinstance(wide, list): w_ = wide; wide = lambda q: np.interp(q, np.linspace(0, 1, len(w_)), w_)      # (wider and narrower along it)
        c = curve(at, closed, flat=straight); o, pa, ph, n = s.frame(c[:, 0], c[:, 1]); far = np.r_[0, np.cumsum(np.linalg.norm(np.diff(o, axis=0), axis=1))]; m = max(int(far[-1] / .9), 4); x = np.linspace(0, far[-1], m + 1); c = np.stack([np.interp(x, far, c[:, k]) for k in (0, 1)], 1); o, pa, ph, n = s.frame(c[:, 0], c[:, 1]); L = far[-1]
        d = np.gradient(o, axis=0) if not closed else np.concatenate([(o[1:2] - o[-2:-1]), o[2:] - o[:-2], (o[1:2] - o[-2:-1])]); T = norm(d - (d * n).sum(1, keepdims=True) * n); B = norm(np.cross(n, T))
        prof = np.array([(-.5, -.9, -1), (-.5, .45, -1), (-.475, .8, -.6), (-.43, .97, -.15), (-.22, 1.03, 0), (0, 1.06, 0), (.22, 1.03, 0), (.43, .97, .15), (.475, .8, .6), (.5, .45, 1), (.5, -.9, 1)]); w = wide(x / L) if callable(wide) else wide; P, N, U = [], [], []
        da, dh = s.over(pa, ph, B); base = np.stack([s.frame(c[:, 0] + da * w * q, c[:, 1] + dh * w * q)[0] for q in prof[:, 0]], 1); mid = s.frame(c[:, 0], c[:, 1])[0]
        high = ((base - mid[:, None]) * n[:, None]).sum(-1)               # (flat across, as leather is: it rests on the highest of what is under it)
        flat = np.maximum(high * .5, high); rise = np.maximum.accumulate(flat, 1) * 0 + flat
        for j, (q, up, side) in enumerate(prof): P.append(mid + B * np.reshape(w, (-1, 1)) * q + n * (rise[:, j] + lift + thick * up)[:, None]); N.append(norm(n * (1 - .8 * abs(side)) + B * side)); U.append(np.stack([x, np.full(len(x), q + .5)], 1))
        P, N, U = (np.stack(z, 1) for z in (P, N, U))
        if not closed:                                                    # the ends go down to what is under them
            a_, b_ = P[:1] - (n[:1] * (thick * 1.9 + lift))[:, None] * (prof[:, 1] > 0)[None, :, None], P[-1:] - (n[-1:] * (thick * 1.9 + lift))[:, None] * (prof[:, 1] > 0)[None, :, None]; P = np.concatenate([a_, P[:1], P, P[-1:], b_]); N = np.concatenate([np.repeat(-T[:1, None], len(prof), 1)] * 2 + [N] + [np.repeat(T[-1:, None], len(prof), 1)] * 2); U = np.concatenate([U[:1], U[:1], U, U[-1:], U[-1:]])
        if paint:                                                         # the games' own painting of it, laid straight; what isn't of it (a buckle) is painted over with what is beside it
            W, H = max(int(L * s.page.K), 6), max(int(np.max(w) * s.page.K), 3); X, Y = np.meshgrid((np.arange(W) + .5) / W * L, (np.arange(H) + .5) / H - .5); ci = [np.interp(X, x, z) for z in (c[:, 0], c[:, 1], da, dh)]; ww = np.interp(X, x, np.broadcast_to(w, x.shape)); k, uv = s.r.place((ci[0] + ci[2] * Y * ww * .96).ravel(), (ci[1] + ci[3] * Y * ww * .96).ravel()); ink = np.zeros(len(k), 'u1')
            for g, S in s.sheet.items(): m_ = s.pg[k] == g; ink[m_] = S[np.clip(uv[m_, 1].astype(int), 0, S.shape[0] - 1), np.clip(uv[m_, 0].astype(int), 0, S.shape[1] - 1)]
            ink = ink.reshape(H, W)
            sorts = [s.page.ramps[z] for z in ([of] if isinstance(of, str) else of)]; lo, hi = sorts[0]; ok = np.any([(ink >= a) & (ink <= b) for a, b in sorts], 0)      # (several: a patterned band)
            if ok.mean() < .02: ink[:] = (lo + hi) // 2; ok[:] = True
            while not ok.all():
                new = ok.copy(); z = ink.copy()
                for ax, d_ in ((1, 1), (1, -1)) if ok.any(1).all() else ((1, 1), (1, -1), (0, 1), (0, -1)): m_ = np.roll(ok, d_, ax) & ~new; z[m_] = np.roll(ink, d_, ax)[m_]; new |= m_
                ink, ok = z, new
            X0, Y0 = s.page.add(ink); uv = np.stack([X0 + .6 + U[..., 0] / L * (W - 1.2), Y0 + .4 + U[..., 1] * (H - .8)], -1)
        else: X0, Y0, H = s.page.patch(of); uv = np.stack([np.full(U.shape[:2], X0) + 0., Y0 + H * (1 - .25 - .5 * np.sin(np.pi * U[..., 1]) ** .5)], -1) * 1.; uv[..., 1] = Y0 + H * (.35 + .6 * np.sin(np.pi * np.clip(U[..., 1], 0, 1)) ** .5)
        s.grid(P, N, uv)
    def grid(s, P, N, uv, round_=False):
        a, b = P.shape[:2]; i = np.arange(a * b).reshape(a, b); q = [i[:-1, :-1], i[1:, :-1], i[1:, 1:], i[:-1, 1:]]; s.put(P.reshape(-1, 3), N.reshape(-1, 3), np.concatenate([np.stack([q[0], q[1], q[2]], -1).reshape(-1, 3), np.stack([q[0], q[2], q[3]], -1).reshape(-1, 3)]), uv.reshape(-1, 2))
    def tube(s, o, n, r, closed, of='trim', flat=1., sides=12):
        """A bar of metal along points in space (n: which way is out)"""
        o = np.array(o, float); r = np.broadcast_to(r, len(o)).astype(float); d = np.gradient(o, axis=0)
        if closed: o = np.concatenate([o, o[:1]]); n = np.concatenate([n, n[:1]]); r = np.r_[r, r[0]]; d = np.concatenate([o[1:2] - o[-2:-1], o[2:] - o[:-2], o[1:2] - o[-2:-1]])
        T = norm(d); N = norm(n - (n * T).sum(1, keepdims=True) * T); B = np.cross(T, N); k = np.linspace(0, 2 * np.pi, sides + 1); c, z = np.cos(k), np.sin(k); sq = (np.abs(c) ** 3 + np.abs(z) ** 3) ** (-1 / 3); c2, z2 = c * sq, z * sq      # (a bar with its corners rounded)
        P = o[:, None] + r[:, None, None] * (N[:, None] * (c2[None, :, None] * flat) + B[:, None] * z2[None, :, None]); M = norm(N[:, None] * (c[None, :, None] ** 3) + B[:, None] * (z[None, :, None] ** 3))
        if not closed: P = np.concatenate([np.repeat(o[:1, None], sides + 1, 1), P[:1], P, P[-1:], np.repeat(o[-1:, None], sides + 1, 1)]); M = np.concatenate([np.repeat(-T[:1, None], sides + 1, 1)] * 2 + [M] + [np.repeat(T[-1:, None], sides + 1, 1)] * 2); c = np.broadcast_to(c, (len(P), sides + 1))
        X0, Y0, H = s.page.patch(of); s.grid(P, M, np.stack([np.full(P.shape[:2], X0), Y0 + H * (.62 + .36 * np.broadcast_to(c, P.shape[:2]))], -1))
    def lay(s, a, h, x, y, up, turn=0.):
        """Places about a point of the surface (x along, y across, in units), up so far -> points, out"""
        a, h = np.array([float(a)]), np.array([float(h)]); o, pa, ph, n = s.frame(a, h); T = norm(pa - (pa * n).sum(1, keepdims=True) * n); B = norm(np.cross(n, T)); B = B * np.sign((B * ph).sum()); q = np.radians(turn); x2, y2 = x * np.cos(q) - y * np.sin(q), x * np.sin(q) + y * np.cos(q); v = T * x2[:, None] + B * y2[:, None]; da, dh = s.over(pa, ph, v); o, _, _, n = s.frame(a + da, h + dh); return o + n * np.reshape(up, (-1, 1)), n
    def ring(s, l, w, round_, m=48):
        """A rectangle with round corners (an oval when they are as round as can be)"""
        l, w = l / 2, w / 2; e = min(round_, l, w); k = np.linspace(0, np.pi / 2, 7); q = [(sx * (l - e) + e * np.cos(k + t), sy * (w - e) + e * np.sin(k + t)) for sx, sy, t in ((1, 1, 0), (-1, 1, np.pi / 2), (-1, -1, np.pi), (1, -1, 1.5 * np.pi))]; x, y = np.concatenate([a for a, _ in q]), np.concatenate([b for _, b in q]); x, y = np.r_[x, x[0]], np.r_[y, y[0]]; f = np.r_[0, np.cumsum(np.hypot(np.diff(x), np.diff(y)))]; z = np.linspace(0, f[-1], m, endpoint=False); return np.interp(z, f, x), np.interp(z, f, y)
    def buckle(s, at, size, bar=1.0, up=1.2, turn=0., tongue=True, round=1.2, of='trim', **_):
        x, y = s.ring(size[0] - bar, size[1] - bar, round); o, n = s.lay(*at, x, y, np.full(len(x), up + bar * .35), turn); s.tube(o, n, bar / 2 * 1.1, True, of)
        if tongue: z = np.linspace(-size[0] / 2 + bar * .5, size[0] / 2 - bar * .3, 9); o, n = s.lay(*at, z, z * 0, up + bar * (.55 + .5 * (np.linspace(0, 1, 9) > .8)), turn); s.tube(o, n, np.linspace(.42, .34, 9) * max(bar, .9), False, of)
    def plate(s, at, size, thick=1., up=1.1, turn=0., round=.8, of='trim', **_):
        """A solid plate, its rim rounded over"""
        P, N, C = [], [], []
        for f, z, side in ((1, 0, 1), (1, .7, .9), (.96, .95, .5), (.88, 1, 0), (.62, 1.1, 0), (.3, 1.15, 0), (0, 1.15, 0)):
            x, y = s.ring(size[0] * (f if f < .9 else 1) - (1 - f) * 3 * (f >= .9), size[1] * (f if f < .9 else 1) - (1 - f) * 3 * (f >= .9), round); x, y = np.r_[x, x[0]], np.r_[y, y[0]]; o, n = s.lay(*at, x, y, np.full(len(x), up + thick * z - (.9 + up) * (z == 0)), turn); c = s.lay(*at, x * 0, y * 0, np.full(len(x), up), turn)[0]; P.append(o); N.append(norm(n * (1 - side) + norm(o - c) * side)); C.append(np.full(len(x), .55 + .4 * (1 - side) * (.8 + .2 * f)))
        X0, Y0, H = s.page.patch(of); P, N, C = np.stack(P), np.stack(N), np.stack(C); s.grid(P, N, np.stack([np.full(C.shape, X0), Y0 + H * C], -1))
    def link(s, at, size, wire=1.0, up=.6, turn=90., edge=False, of='trim', **_):
        if not edge: x, y = s.ring(size[0] - 2 * wire, size[1] - 2 * wire, size[1] * .28); o, n = s.lay(*at, x, y, np.full(len(x), up + wire), turn); s.tube(o, n, wire, True, of)
        else: x, y = s.ring(size[0] - 2 * wire, size[1] * .62, size[1] * .3); o, n = s.lay(*at, x, x * 0, up + wire + y + size[1] * .2, turn); c, b = s.lay(*at, np.zeros(1), np.ones(1), np.zeros(1), turn); e, _ = s.lay(*at, np.zeros(1), np.zeros(1), np.zeros(1), turn); s.tube(o, np.repeat(norm(c - e), len(x), 0) * .2 + n, wire, True, of)
    def seam(s, line, where, wide=1.7, thick=.7, of='leather', **_):
        """The hem of what clothed() put on: along it ahead and behind"""
        line = np.array(line, float); y = np.arange(max(line[:, 0].min(), s.r.h0 + 1.5, where.get('low', -999)), min(line[:, 0].max(), where.get('high', 999)), 2.); z = np.interp(y, line[:, 0], line[:, 1]) - where.get('z', 0)
        for way in (1, -1):
            a = np.linspace(0, 90, 181) if way > 0 else np.linspace(180, 90, 181); q = []
            for y_, z_ in zip(y, z):
                h = s.r.at(a, np.full(181, y_ - where.get('y', 0)), s.soft) * np.sin(np.radians(a)) + s.r.mid[1]; k = np.flatnonzero(h > z_)
                if len(k) and k[0] > 0: q.append([a[k[0]], y_ - where.get('y', 0)])
            if len(q) > 3: s.strap(q[::3] + ([q[-1]] if (len(q) - 1) % 3 else []), wide, thick, of=of, paint=False)
    def stitch(s, at, wide=7., every=11., r=.75, up=1., of='thread', closed=False, knot=True, **_):
        """Thread drawn across a seam: loops that go in on one side and come out on the other, none quite like the next"""
        c = curve(at, closed); o = s.frame(c[:, 0], c[:, 1])[0]; far = np.r_[0, np.cumsum(np.linalg.norm(np.diff(o, axis=0), axis=1))]; m = max(int(far[-1] / every), 1)
        for i in range(m):
            x = (i + .5 + .12 * np.sin(i * 2.4)) / m * far[-1]; a, h = (np.interp(x, far, c[:, k]) for k in (0, 1)); e = np.minimum(np.array([x - 1.5, x + 1.5]), far[-1]); q, _, _, n = s.frame(np.interp(e, far, c[:, 0]), np.interp(e, far, c[:, 1])); T = norm(q[1:] - q[:1]); lean = .28 * np.sin(i * 1.7 + 1)
            o, pa, ph, n = s.frame(np.array([a]), np.array([h])); B = norm(np.cross(n, T)); z = np.array([-1, -.97, -.7, -.35, 0, .35, .7, .97, 1]); w = wide / 2 * (1 + .18 * np.sin(i * 3.1)); v = (B + T * lean) * (z * w)[:, None]; da, dh = s.over(pa, ph, v); g = np.hypot(da * np.linalg.norm(pa), dh * np.linalg.norm(ph))
            if g.max() > wide * 3: continue                               # (where the surface turns away from the way it was traced)
            p, _, _, n2 = s.frame(a + da, h + dh); p = p * .35 + (p[:1] + (p[-1:] - p[:1]) * ((z + 1) / 2)[:, None]) * .65; p = p + n * np.maximum(((s.frame(a + da, h + dh)[0] - p) * n).sum(1), 0)[:, None]      # (taut across the seam)
            s.tube(p + n * (up * (1 - z ** 4) * 1. + .25 - 1.6 * (np.abs(z) > .95))[:, None], np.repeat(n, 9, 0), r * (1 - .25 * np.abs(z)), False, of, sides=6)
            if knot:
                for k in (1, -1): s.tube(p[[k, k * 2] if k > 0 else [-2, -3]] + n * .25, np.repeat(n, 2, 0), r * 1.35, False, of, sides=6)
    def rod(s, at, r=.8, up=.3, of='trim', straight=False, flat=1., **_):
        r = np.atleast_1d(r).astype(float); c = curve(at, False, flat=straight)[::4]; o, _, _, n = s.frame(c[:, 0], c[:, 1]); q = np.interp(np.linspace(0, 1, len(c)), np.linspace(0, 1, len(r)), r); s.tube(o + n * (up + q * flat)[:, None], n, q, False, of, flat)
    def rivet(s, at, r=1.2, high=.8, up=0., of='trim', **_):
        k = np.linspace(0, 2 * np.pi, 17); e = np.radians([0, 25, 50, 75, 90]); P, M = [], []; n0 = s.lay(*at, np.zeros(1), np.zeros(1), np.zeros(1))[1]
        for q in e: o, n = s.lay(*at, r * np.cos(q) * np.cos(k), r * np.cos(q) * np.sin(k), np.full(17, up - .3 * (q == 0) + high * np.sin(q))); c = s.lay(*at, np.zeros(17), np.zeros(17), np.full(17, up))[0]; P.append(o); M.append(norm(norm(o - c) * np.cos(q) + n * np.sin(q)))
        X0, Y0, H = s.page.patch(of); P, M = np.stack(P), np.stack(M); s.grid(P, M, np.stack([np.full(P.shape[:2], X0), Y0 + H * np.repeat(np.linspace(.45, .97, 5)[:, None], 17, 1)], -1))
    def chain(s, line, size, wire=.9, out=(0, 0, 0), of='trim', gap=.62, **_):
        """Links hanging free along points in space; out: the middle of what they hang round"""
        c = curve(line, False); f = np.r_[0, np.cumsum(np.linalg.norm(np.diff(c, axis=0), axis=1))]; m = max(int(round(f[-1] / (size[0] * gap))), 1); z = (np.arange(m) + .5) / m * f[-1]; at = lambda q: np.stack([np.interp(q, f, c[:, k]) for k in range(3)], -1)
        for i, q in enumerate(z): o = at(q); T = norm(at(q + .5) - at(q - .5)); n = norm(o - np.array(out, float)); n = norm(n - (n @ T) * T); B = np.cross(n, T); x, y = s.ring(size[0] - 2 * wire, size[1] - 2 * wire if i % 2 == 0 else (size[1] - 2 * wire) * .8, size[1] * .3); v = B if i % 2 == 0 else n; w = n if i % 2 == 0 else B; s.tube(o + T * x[:, None] + v * y[:, None], np.repeat(w[None], len(x), 0), wire, True, of)


def build(spec, p, n, t, u, pages, page, sheet, name=''):
    """-> points, normals, triangles and places on the straps' page of everything traced for a part"""
    out = []
    for g in spec:
        shop = Shop(Roll(p, t, u, pages, g.get('axis', 'y'), g.get('mid', (0, 0))), page, sheet, pages); f = (lambda a: [-a[0] % 360 if g.get('axis', 'y') in 'xy' else 180 - a[0], a[1]]) if g.get('mirror') else (lambda a: list(a))
        for x in g['things']:
            both = [x] + ([{**x, 'twin': 1}] if x.get('twin') == 0 else [])
            for q in both:
                h = (lambda a: f([-a[0], a[1]])) if q.get('twin') == 1 else f; q = dict(q); kind = q.pop('kind'); flip = bool(g.get('mirror')) != bool(q.get('twin') == 1)
                if 'at' in q: z = q['at']; q['at'] = h(z) if np.ndim(z) == 1 else wrap([h(a) for a in z])
                if flip: q['turn'] = (180 if kind == 'buckle' else 0) - q.get('turn', 90. if kind == 'link' else 0.)
                if 'line' in q and flip: q['line'] = [[a, b, -c] for a, b, c in q['line']]
                getattr(shop, kind)(**q)
        out += shop.out
    if not out: return None
    k = 0; P, N, T, U = [], [], [], []
    for p_, n_, t_, u_ in out: P.append(p_); N.append(n_); T.append(t_ + k); U.append(u_); k += len(p_)
    print(f"  {name}: {len(out)} straps, buckles and links, {sum(map(len, T))} triangles"); return np.concatenate(P), norm(np.concatenate(N)), np.concatenate(T), np.concatenate(U)


def finer(p, n, t, u, of, want):
    """Every side of a triangle that `want` picks halved (and its neighbour's with it)"""
    e = np.sort(np.concatenate([t[:, [0, 1]], t[:, [1, 2]], t[:, [2, 0]]]), 1); e, back = np.unique(e, axis=0, return_inverse=True); back = back.ravel(); cut = np.zeros(len(e), bool); m = len(t); cut[np.unique(back.reshape(3, m)[:, want])] = True; new = np.full(len(e), -1); new[cut] = len(p) + np.arange(cut.sum()); k = e[cut]
    p = np.concatenate([p, p[k].mean(1)]); n = np.concatenate([n, norm(n[k].sum(1))]); b = new[back].reshape(3, m).T; T, U, O = [], [], []
    def put(rows, *tri):
        for q in tri: T.append(np.stack([x for x, _ in q], 1)[rows]); U.append(np.stack([y for _, y in q], 1)[rows]); O.append(of[rows])
    c = [(t[:, i], u[:, i]) for i in range(3)]; h = [(b[:, i], (u[:, i] + u[:, (i + 1) % 3]) / 2) for i in range(3)]; has = b >= 0; s = has.sum(1); put(s == 0, c); put(s == 3, [c[0], h[0], h[2]], [h[0], c[1], h[1]], [h[2], h[1], c[2]], h)
    for i in range(3):
        j, k = (i + 1) % 3, (i + 2) % 3; put((s == 1) & has[:, i], [c[i], h[i], c[k]], [h[i], c[j], c[k]]); put((s == 2) & ~has[:, i], [c[i], c[j], h[j]], [c[i], h[j], h[k]], [h[k], h[j], c[k]])
    return p, n, np.concatenate(T), np.concatenate(U), np.concatenate(O)


def sculpt(spec, p, n, t, u, pages, of, ramp, name=''):
    """What the games only paint, pressed into the surface itself: seams (`line`, traced as the straps are: the skin sinks into them and stands up beside them) and the fingers of a fist (`between`: where one meets the next, as (z, x) seen from below).
    ramp(k): the name of each triangle's ink -> points, normals, triangles, places, which of the original's triangles"""
    for g in spec:
        roll = Roll(p, t, u, pages[of], g.get('axis', 'y'), g.get('mid', (0, 0))) if g.get('seams') else None; f = (lambda a: [-a[0] % 360 if g.get('axis', 'y') in 'xy' else 180 - a[0], a[1]]) if g.get('mirror') else (lambda a: list(a)); side = -1 if g.get('mirror') else 1; way = np.zeros(len(p)); was = len(t)
        for x in g.get('seams', []):
            z = x['at']; c = curve(wrap([f(a) for a in z]) if g.get('axis', 'y') in 'xy' else [f(a) for a in z], False)[::2]; o = roll.solid(c[:, 0], c[:, 1], roll.at(c[:, 0], c[:, 1])); w, deep = x.get('wide', 3.), x.get('deep', 1.9)
            far = lambda q: np.min([np.linalg.norm(q[:, None] - o[i:i + 40], axis=2).min(1) for i in range(0, len(o), 40)], 0) if len(q) else np.zeros(0)
            near = np.flatnonzero((np.abs(p - (o.max(0) + o.min(0)) / 2) < np.ptp(o, 0) / 2 + 12).all(1)); d = np.full(len(p), 99.); d[near] = far(p[near]); old = len(p); p, n, t, u, of = finer(p, n, t, u, of, (d[t] < w * 2 + 3).any(1)); way = np.r_[way, np.zeros(len(p) - old)]; near = np.flatnonzero((np.abs(p - (o.max(0) + o.min(0)) / 2) < np.ptp(o, 0) / 2 + 12).all(1)); d = np.full(len(p), 99.); d[near] = far(p[near])
            e = np.linalg.norm(p[:, None] - o[[0, -1]], axis=2).min(1); way = np.minimum(way, -deep * np.exp(-(d / w * 1.5) ** 2) * np.clip(e / 6 + .3, 0, 1)) + .3 * deep * np.exp(-((d - w * 1.5) / w * 1.6) ** 2) * (way > -.2) * (d < w * 3)
        if 'between' in g:
            low, full = g['below']; lines = [np.array(q, float) for q in g['between']]; sure = np.zeros(len(p))
            for _ in range(g.get('finer', 1)): p, n, t, u, of = finer(p, n, t, u, of, (p[t][:, :, 1] < low + 2).any(1)); 
            way = np.r_[way, np.zeros(len(p) - len(way))]; z = p[:, 2] * side; X = np.stack([np.interp(z, q[:, 0], q[:, 1]) for q in lines]); gap = g['width']; X = np.concatenate([X[:1] + gap, X, X[-1:] - gap]); k = np.clip((X > p[:, 0]).sum(0), 1, len(X) - 1); a, b = np.take_along_axis(X, k[None], 0)[0], np.take_along_axis(X, k[None] - 1, 0)[0]; q = np.clip((p[:, 0] - a) / np.maximum(b - a, 1), 0, 1) * 2 - 1
            outer = np.where(((k == 1) & (q > 0)) | ((k == len(X) - 1) & (q < 0)), .0, 1.); w = np.clip((low - p[:, 1]) / (low - full), 0, 1); w = w * w * (3 - 2 * w); way = way - g['deep'] * w * np.abs(q) ** 3.2 * outer
        p = p + n * way[:, None]; f_ = np.cross(p[t[:, 1]] - p[t[:, 0]], p[t[:, 2]] - p[t[:, 0]]); _, same = np.unique(np.round(p * 40).astype(int), axis=0, return_inverse=True); same = same.ravel(); m = np.zeros((same.max() + 1, 3))
        for k in range(3): np.add.at(m, same[t[:, k]], f_)
        m = norm(m[same]); m = m * np.sign((m * n).sum(1, keepdims=True) + 1e-9); on = np.zeros(len(p)); np.maximum.at(on, t.ravel(), np.repeat((np.abs(way)[t] > .03).any(1), 3).astype(float)); n = np.where((on > 0)[:, None], m, n); print(f'  {name}: sculpted, {was} -> {len(t)} triangles')
    return p, n, t, u, of


def forged(c, uv, weld, steps=3, round_=.45):
    """Forged iron: as flat and as sharp as the games made it, only its edges taken off"""
    p, t = weld(c, .6); ok = (t[:, 0] != t[:, 1]) & (t[:, 1] != t[:, 2]) & (t[:, 0] != t[:, 2]); t, u = t[ok], uv[ok]; of = np.flatnonzero(ok); n = np.zeros_like(p); first = p
    for _ in range(steps): e = np.linalg.norm(p[t] - p[t][:, [1, 2, 0]], axis=2).max(1); p, n, t, u, of = finer(p, n, t, u, of, e > 3.5)
    flat = p.copy(); f = lambda p: np.cross(p[t[:, 1]] - p[t[:, 0]], p[t[:, 2]] - p[t[:, 0]]); g = norm(f(p)); turn = np.ones((len(p), 3)) * 0; np.add.at(turn, t.ravel(), np.repeat(g, 3, 0)); num = np.bincount(t.ravel(), minlength=len(p)); bend = 1 - np.linalg.norm(turn, axis=1) / np.maximum(num, 1); e = np.sort(np.concatenate([t[:, [0, 1]], t[:, [1, 2]], t[:, [2, 0]]]), 1); e, seen = np.unique(e, axis=0, return_counts=True); rim = np.zeros(len(p), bool); rim[e[seen == 1]] = True
    for _ in range(2): q = np.zeros_like(p); m = np.zeros(len(p)); [(np.add.at(q, e[:, a], p[e[:, b]]), np.add.at(m, e[:, a], 1)) for a, b in ((0, 1), (1, 0))]; p = np.where(((bend > .004) & ~rim)[:, None], p + round_ * (q / np.maximum(m, 1)[:, None] - p), p)
    n = np.zeros_like(p); [np.add.at(n, t[:, k], f(p)) for k in range(3)]; return p, -norm(n), t, u, of, p - flat          # (the games wind their triangles the other way)


def wrap(q):
    """Angles that run on over 360"""
    a = np.degrees(np.unwrap(np.radians([x[0] for x in q]))); return [[float(x), y[1]] for x, y in zip(a, q)]


def erased(page, what):
    """A page with what is painted in some inks painted over with what is beside it (the things themselves lie there now)"""
    page = page.copy()
    for on, inks in what:
        bad = np.zeros(page.shape, bool)
        for a, b in inks: bad |= (page >= a) & (page <= b)
        bad &= on; ok = on & ~bad & (page > 0)
        for _ in range(60):
            if not bad.any() or not ok.any(): break
            n, c = np.zeros(page.shape), np.zeros(page.shape)
            for ax, d in ((0, 1), (0, -1), (1, 1), (1, -1)): m = np.roll(ok, d, ax); n += m * np.roll(page, d, ax).astype(float); c += m
            m = bad & (c > 0); z = np.zeros(page.shape, 'u1')
            for ax, d in ((0, 1), (1, 1), (0, -1), (1, -1)): q = np.roll(ok, d, ax) & (z == 0); z[q] = np.roll(page, d, ax)[q]
            near = np.abs(n / np.maximum(c, 1) - z) < 12; page[m] = np.where(near, np.round(n / np.maximum(c, 1)), z)[m]; ok |= m; bad &= ~m
    return page


def clothed(x, p, n, t, u, page, skin, source, joint):
    """The leather of his other side carried on over skin that the games left bare, up to a line (`line`: heights and how far out, in the body's own measures), and a flat front between the legs.
    -> points, normals, places in the texture and the page for each triangle"""
    p, u, page = p.copy(), u.copy(), page.copy(); c, uv, pg = source; line = np.array(x['line'], float)
    if 'front' in x:                                                      # (from the belt straight down and back under, without a pouch)
        top, low, slope = x['front']; ahead = lambda y: p[(np.abs(p[:, 1] - y) < 2) & (np.abs(p[:, 2]) < 6), 0].max(); x0 = ahead(top); d = top - p[:, 1]; far = np.abs(p[:, 2]); step = lambda v, a, b: np.clip((v - a) / (b - a), 0, 1) ** 2 * (3 - 2 * np.clip((v - a) / (b - a), 0, 1))
        most = x0 - slope * np.maximum(d, 0) - .004 * np.maximum(d, 0) ** 2; w = (1 - step(far, 9, 24)) * step(d, 0, 5) * (p[:, 0] > 0); new = p[:, 0] - w * np.maximum(p[:, 0] - most, 0); print(f'  front: flatter by up to {(p[:, 0] - new).max():.1f}'); p[:, 0] = new
        f = np.cross(p[t[:, 1]] - p[t[:, 0]], p[t[:, 2]] - p[t[:, 0]]); m = np.zeros_like(p)
        for k in range(3): np.add.at(m, t[:, k], f)
        _, same = np.unique(np.round(p * 50).astype(int), axis=0, return_inverse=True); same = same.ravel(); g = np.zeros((same.max() + 1, 3)); np.add.at(g, same, m); m = norm(g[same]); m = m * np.sign((m * n).sum(1, keepdims=True) + 1e-9); n = np.where((w > .02)[:, None], m, n)
    mid = p[t].mean(1); z = mid[:, 2] + joint[2]; y = mid[:, 1] + joint[1]; inside = z < np.interp(y, line[:, 0], line[:, 1]); on = skin & inside; ang = np.degrees(np.arctan2(mid[:, 2], mid[:, 0])); flat = np.zeros(len(t), bool)
    if 'plain' in x: top, wide = x['plain']; flat = (mid[:, 1] < top) & (np.abs(ang) < wide); on |= flat      # (and the plain leather of his hip instead of what is painted there)
    for k in np.flatnonzero(on):
        q = p[t[k]].copy(); q[:, 2] *= -1 if mid[k, 2] > 0 or not flat[k] else 1
        if flat[k]:
            a = np.degrees(np.arctan2(q[:, 2], q[:, 0])); a = -(np.abs(a) * (1 - x['from side'] / wide) + x['from side']); r = np.hypot(q[:, 0], q[:, 2]); q[:, 0], q[:, 2] = r * np.cos(np.radians(a)), r * np.sin(np.radians(a))
        m = q.mean(0); e1, e2 = c[:, 1] - c[:, 0], c[:, 2] - c[:, 0]; w = m - c[:, 0]; a11, a12, a22, b1, b2 = (e1 * e1).sum(1), (e1 * e2).sum(1), (e2 * e2).sum(1), (w * e1).sum(1), (w * e2).sum(1); det = np.maximum(a11 * a22 - a12 * a12, 1e-9)
        s_, t_ = (b1 * a22 - b2 * a12) / det, (b2 * a11 - b1 * a12) / det; s2, t2 = np.clip(s_, 0, 1), np.clip(t_, 0, 1); o = np.maximum(s2 + t2, 1); s2, t2 = s2 / o, t2 / o; j = np.linalg.norm(c[:, 0] + e1 * s2[:, None] + e2 * t2[:, None] - m, axis=1).argmin()
        w = q - c[j, 0]; b1, b2 = w @ e1[j], w @ e2[j]; s_, t_ = (b1 * a22[j] - b2 * a12[j]) / det[j], (b2 * a11[j] - b1 * a12[j]) / det[j]; f = np.clip(np.stack([1 - s_ - t_, s_, t_], 1), 0, 1); f /= f.sum(1, keepdims=True); u[k] = f @ uv[j]; page[k] = pg[j]
    print(f'  clothed: {on.sum()} of {len(t)} triangles'); return p, n, u, page
