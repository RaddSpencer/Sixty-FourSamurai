#!/usr/bin/env python3
"""A fighter's own model, remastered: the original's meshes with their corners rounded off (nothing grows or shrinks), wearing the
original's textures redrawn at a high resolution. The textures are enlarged as what they are, ramps of the palette: the borders
between two materials become clean curves, and the painted light and shade inside each becomes clean steps of tone, so that
everything SNK's artists painted stays where it was, and looks drawn rather than made of squares.
Reads the player's own dump of the meshes and textures (SAMS_OBJDUMP's ripped parts); see characters.json for what each part is."""
import argparse, glob, json, os, struct, sys
import numpy as np
from PIL import Image

UNIT = 32768.
# the palette's ramps: first and last colour, the area (import_model.AREAS) each follows (colour 0: a hole)
RAMPS = [(0x01, 0x1F, 'light'), (0x20, 0x3F, 'dark'), (0x40, 0x5F, 'wraps'), (0x60, 0x6F, 'gold'), (0x70, 0x7F, 'hilt'), (0x80, 0x8F, 'eyes'), (0x90, 0x9F, 'gourd'), (0xA0, 0xA1, ''), (0xA2, 0xA5, 'cord'), (0xA6, 0xAE, 'saya'), (0xAF, 0xAF, 'hair'), (0xB0, 0xFF, 'skin')]


def norm(v): return v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-9)


# ---- shapes ----
def read_part(file):
    """-> corners (n, 3, 3) in game units, their places in the texture (n, 3, 2) in texels, the texture page of each triangle"""
    V, U, F, T, page = [], [], [], [], None
    for l in open(file):
        q = l.split()
        if not q: continue
        if q[0] == 'usemtl': page = int(q[1].split('_')[1], 16) if q[1].startswith('tex') else None
        elif q[0] == 'v': V.append([float(x) for x in q[1:4]])
        elif q[0] == 'vt': U.append([float(q[1]) * 1024, (1 - float(q[2])) * 1024])
        elif q[0] == 'f' and page is not None: F.append([[int(y) - 1 for y in x.split('/')[:2]] for x in q[1:4]]); T.append(page)
    F = np.array(F, int).reshape(-1, 3, 2); uv = np.array(U, float).reshape(-1, 2)[F[..., 1]]; uv -= np.round((uv - np.median(uv, axis=1, keepdims=True)) / 1024) * 1024      # (the page repeats)
    ok = (uv > -1).all((1, 2)); return np.array(V, float).reshape(-1, 3)[F[..., 0]][ok] * UNIT, uv[ok], np.array(T, int)[ok]


def weld(c, grid=.6):
    """Corners at one place are one point"""
    k = np.round(c.reshape(-1, 3) / grid).astype(int); _, i, w = np.unique(k, axis=0, return_index=True, return_inverse=True); return c.reshape(-1, 3)[i], w.reshape(-1, 3)


class Net:
    """How one step of Loop's subdivision makes finer points from coarser ones"""
    def __init__(s, t, n, sharp=(), fixed=None):
        e = np.sort(np.concatenate([t[:, [0, 1]], t[:, [1, 2]], t[:, [2, 0]]]), 1); s.e, s.of = np.unique(e, axis=0, return_inverse=True); s.of = s.of.ravel(); s.n = n; m = len(t)
        s.far = np.concatenate([t[:, 2], t[:, 0], t[:, 1]]); s.flat = np.bincount(s.of, minlength=len(s.e)) == 2; a, b, c = (n + s.of[k * m:(k + 1) * m] for k in range(3))
        s.t = np.concatenate([np.stack(x, 1) for x in ((t[:, 0], a, c), (t[:, 1], b, a), (t[:, 2], c, b), (a, b, c))])
        if len(sharp): s.flat &= ~np.isin(s.e[:, 0] * n + s.e[:, 1], sharp[:, 0] * n + sharp[:, 1])
        k = np.flatnonzero(~s.flat); s.sharp = np.sort(np.concatenate([np.c_[s.e[k, 0], n + k], np.c_[s.e[k, 1], n + k]]), 1); s.fixed = np.zeros(n, bool) if fixed is None else np.r_[fixed, np.zeros(n - len(fixed), bool)]
        s.deg = np.bincount(s.e.ravel(), minlength=n); s.rim = np.zeros(n, int); np.add.at(s.rim, s.e[~s.flat].ravel(), 1)
    def __call__(s, p):
        a, b = s.e.T; mid = (p[a] + p[b]) / 2; far = np.zeros_like(mid); np.add.at(far, s.of, p[s.far]); mid[s.flat] = .75 * mid[s.flat] + .125 * far[s.flat]
        q = np.zeros_like(p); np.add.at(q, a, p[b]); np.add.at(q, b, p[a]); d = np.maximum(s.deg, 1)[:, None]; be = (5 / 8 - (3 / 8 + np.cos(2 * np.pi / d) / 4) ** 2); inner = (1 - be) * p + be * q / d
        r = np.zeros_like(p); x = ~s.flat; np.add.at(r, a[x], p[b[x]]); np.add.at(r, b[x], p[a[x]]); edge = .75 * p + .125 * r
        out = np.where((s.rim < 2)[:, None] & ~s.fixed[:, None], inner, np.where((s.rim == 2)[:, None] & ~s.fixed[:, None], edge, p)); return np.concatenate([out, mid])


SPIKES = [0]                                                             # how far down a spike of hair its own length is given back ("spikes")
TAME = [0]                                                               # no point moves further than this part of its shortest edge ("tame"; 0: as it comes)
HEM = [.55]                                                              # how flat a trouser hem may turn under and still be an edge (a fighter's own: "hem")
def edges_of(p, t, kind):
    """The edges that stay edges. kind: '' none; 'cloth' the rims of what hangs, where it folds back into its lining or has a flat lid; 'thing' every clear one; 'face' the strongest, at first only (nose, jaw)"""
    c = norm(np.cross(p[t[:, 1]] - p[t[:, 0]], p[t[:, 2]] - p[t[:, 0]])); m = len(t); e = np.sort(np.concatenate([t[:, [0, 1]], t[:, [1, 2]], t[:, [2, 0]]]), 1); u, of = np.unique(e, axis=0, return_inverse=True); of = of.ravel(); two = np.bincount(of, minlength=len(u)) == 2
    o = np.argsort(of, kind='stable'); start = np.searchsorted(of[o], np.arange(len(u))); a, b = o[start] % m, o[np.minimum(start + 1, len(o) - 1)] % m; dot = (c[a] * c[b]).sum(1); lid = lambda f: np.abs(c[f][:, 1]) > .72
    if kind == 'thing': k = two & (dot < .72)
    elif kind == 'face': k = two & (dot < .62)
    elif kind == 'cloth': low = p[u].mean(1)[:, 1] < p[:, 1].min() + .45 * np.ptp(p[:, 1]); k = two & ((dot < -.2) | (dot < HEM[0]) & (lid(a) != lid(b)) & low)
    else: k = np.zeros(len(u), bool)
    rim = np.concatenate([u[k], u[~two]]); fixed = np.zeros(len(p), bool)
    for v in np.unique(rim):                                              # a rim that turns sharply keeps its corner
        q = rim[(rim == v).any(1)]; q = q[q != v]
        if len(q) == 2: x, y = norm(p[q] - p[v]); fixed[v] = x @ y > (-.1 if kind == 'thing' else .3)
    if kind == '':                                                       # a strap of a few triangles keeps its outline
        g = connected(t)
        for z in np.unique(g):
            m = g == z
            if m.sum() < 20 and np.isin(np.unique(t[m]), u[~two]).any(): fixed[np.unique(t[m])] = True
    return u[k], fixed


def points_of(p, t, less=200):
    """Where a shape runs out into a point (a lock of hair, the corner of a bow, the tip of a blade): the corners its triangles close up tightly round"""
    a = np.zeros(len(p))
    for k in range(3): x, y = norm(p[t[:, (k + 1) % 3]] - p[t[:, k]]), norm(p[t[:, (k + 2) % 3]] - p[t[:, k]]); np.add.at(a, t[:, k], np.degrees(np.arccos(np.clip((x * y).sum(1), -1, 1))))
    e, n = np.unique(np.sort(np.concatenate([t[:, [0, 1]], t[:, [1, 2]], t[:, [2, 0]]]), 1), axis=0, return_counts=True); rim = np.zeros(len(p), bool); rim[e[n == 1].ravel()] = True
    return (a > 0) & (a < np.where(rim, less * .45, less))


def turned(c, uv, steps=3, big=.97):
    """A shaft of a few flat sides along the X axis, as round as if turned on a lathe: every ring of it stays where it is, and what is painted on it. -> as rounded()"""
    p, t = weld(c, .1); of = np.arange(len(t)); at = np.unique(p[:, 0].round(1)); ring = [p[np.abs(p[:, 0] - x) < .12][:, 1:] for x in at]; mid = np.array([(q.max(0) + q.min(0)) / 2 for q in ring]); high = np.array([np.linalg.norm(q - m, axis=1).max() for q, m in zip(ring, mid)])
    for _ in range(steps):
        m = len(t); e, k = np.unique(np.sort(np.concatenate([t[:, [0, 1]], t[:, [1, 2]], t[:, [2, 0]]]), 1), axis=0, return_inverse=True); k = k.ravel() + len(p); a, b, d = k[:m], k[m:2 * m], k[2 * m:]; p = np.concatenate([p, p[e].mean(1)]); x, y, z = t.T; U = uv; ua, ub, ud = (U[:, 0] + U[:, 1]) / 2, (U[:, 1] + U[:, 2]) / 2, (U[:, 2] + U[:, 0]) / 2
        t = np.concatenate([np.stack(q, 1) for q in ((x, a, d), (a, y, b), (d, b, z), (a, b, d))]); uv = np.concatenate([np.stack(q, 1) for q in ((U[:, 0], ua, ud), (ua, U[:, 1], ub), (ud, ub, U[:, 2]), (ua, ub, ud))]); of = np.tile(of, 4)
    flat = p.copy(); mid = np.stack([np.interp(p[:, 0], at, mid[:, q]) for q in (0, 1)], 1); way = p[:, 1:] - mid; d = np.linalg.norm(way, axis=1, keepdims=True); want = np.interp(p[:, 0], at, high)[:, None] * big; inside = d[:, 0] < .25 * want[:, 0]; p[:, 1:] = mid + np.where(inside[:, None], way, way / np.maximum(d, 1e-6) * want)
    n = normals(p, t); n = n * (1 if (n[:, 1:] * (p[:, 1:] - mid)).sum(1).mean() > 0 else -1); return p, n, t, uv, of, p - flat


def rounded(c, uv, steps=3, keep=.8, grid=.6, kind='', relief=None, square=None, points=0, straight=0):
    """The corners rounded off, and still as big as it was (keep: 1 = through every corner of the original, 0 = well inside them).
    -> points, normals, triangles, places in the texture (n, 3, 2), which of the original's triangles each comes from, and how far it was moved"""
    p, t = weld(c, grid); ok = (t[:, 0] != t[:, 1]) & (t[:, 1] != t[:, 2]) & (t[:, 0] != t[:, 2]); t = t[ok]; uv = uv[ok]; of = np.flatnonzero(ok); nets, n = [], len(p); tt = t; sharp, fixed = edges_of(p, t, kind); hard = sharp; tips = points_of(p, t, points) & ((kind != 'face') | (np.abs(p[:, 2]) > 3) | (p[:, 1] > 12)); fixed = fixed | tips
    if points and kind == 'thing':                                        # (a blade is long and thin: drawn through its corners it would run on past its tip, so its corners stay)
        g = connected(t)
        for z in np.unique(g):
            v = np.unique(t[g == z])
            if np.ptp(p[v][:, 0]) > 60: fixed[v] = True
    for _ in range(steps):
        N = Net(tt, n, sharp, fixed); nets.append(N)
        if len(hard):                                                     # (the made edges only: an open rim needs no telling)
            k = np.flatnonzero(np.isin(N.e[:, 0] * n + N.e[:, 1], hard[:, 0] * n + hard[:, 1])); hard = np.sort(np.concatenate([np.c_[N.e[k, 0], n + k], np.c_[N.e[k, 1], n + k]]), 1)
        sharp = N.sharp; n += len(N.e); tt = N.t
        if kind == 'face' and len(nets) == 1: sharp = hard = hard[:0]; fixed = tips if points else None
    def fine(q):
        for f in nets: q = f(q)
        return q
    first_ = p
    for f in nets: first_ = np.concatenate([first_, first_[f.e].mean(1)])      # (every point where the original has it)
    q = p.copy()
    for _ in range(12): q += .7 * (p - fine(q)[:len(p)])
    q = p + keep * (q - p); r = fine(q)
    if kind == 'thing' and LONG[0]:                                       # (a pole or a blade that is part of a hand: round across, but nothing on it slides along it)
        g = connected(tt)
        for z in np.unique(g):
            v = np.unique(tt[g == z]); a_ = np.linalg.svd(first_[v] - first_[v].mean(0), full_matrices=False)[2][0]
            if np.ptp(first_[v] @ a_) > 40: r[v] -= ((r[v] - first_[v]) @ a_)[:, None] * a_
    if kind in ('face', 'skin'):                                          # only outwards and inwards: what is painted on it stays where it was painted
        flat = p
        for f in nets: flat = np.concatenate([flat, flat[f.e].mean(1)])
        out = broad(normals(r, tt), tt, 6 if kind == 'face' else 2); r = flat + ((r - flat) * out).sum(1, keepdims=True) * out
        if TAME[0]:                                                       # (no point further than a part of its shortest edge: a tiny blunt end on long faces would balloon)
            e_ = np.concatenate([t[:, [0, 1]], t[:, [1, 2]], t[:, [2, 0]]]); far = np.full(len(p), np.inf); w__ = np.linalg.norm(p[e_[:, 0]] - p[e_[:, 1]], axis=1)
            for k_ in (0, 1): np.minimum.at(far, e_[:, k_], w__)
            far = np.where(np.isfinite(far), far, 0)[:, None]
            for f in nets: far = np.concatenate([far, far[f.e].min(1)])
            d = r - flat; r = flat + d * np.minimum(1, TAME[0] * far / np.maximum(np.linalg.norm(d, axis=1, keepdims=True), 1e-9))
        if kind == 'face':                                                # (what little is left of the folds)
            e = nets[-1].e; e = np.concatenate([np.c_[nets[-1].e[:, 0], len(flat) - len(e) + np.arange(len(e))], np.c_[nets[-1].e[:, 1], len(flat) - len(e) + np.arange(len(e))]]); k = np.maximum(np.bincount(e.ravel(), minlength=len(r)), 1)[:, None]
            for _ in range(2): z = np.zeros_like(r); np.add.at(z, e[:, 0], r[e[:, 1]]); np.add.at(z, e[:, 1], r[e[:, 0]]); d = z / k - r; r = r + .5 * (d * out).sum(1, keepdims=True) * out
            if points:                                                    # (the chin and the jaw as far out as they were: rounded, not lost)
                low = (1 - step(flat[:, 1], 1.5, 5.5))[:, None]
                for _ in range(8):
                    d = flat - r
                    for _ in range(9): d = np.stack([fine_mean(d[:, q], tt) for q in range(3)], 1)
                    r = r + low * d
            if SPIKES[0]:                                                 # (spikes of hair as long as they were)
                for v in np.flatnonzero(points_of(p, t, 135) & (np.linalg.norm(p - [0, 8, 0], axis=1) > 24)): r = r + (flat[v] - r[v]) * np.exp(-(np.linalg.norm(flat - flat[v], axis=1) / SPIKES[0]) ** 2)[:, None]
            if CALM[0]:                                                   # (a jaw folded to and fro around the mouth: the folds out, the outline kept)
                w_ = (1 - step(flat[:, 1], 5, 9)) * step(flat[:, 0], 0, 5)
                q = np.flatnonzero((np.abs(flat[:, 2]) < 2.5) & (flat[:, 1] > 1) & (flat[:, 1] < 10)); w_ = w_ * step(np.linalg.norm(flat - flat[q[flat[q, 0].argmax()]], axis=1), 3, 7) if len(q) else w_          # (not the nose)
                if CALM[1] is not None and len(CALM[1]) == len(ok): bare = np.ones(len(w_)); bare[np.unique(tt[~np.tile(CALM[1][ok], 4 ** steps)])] = 0; w_ = w_ * bare          # (skin only)
                w_ = w_[:, None]
                for _ in range(CALM[0]):
                    for f_ in (.6, -.54): r = r + f_ * w_ * (np.stack([fine_mean(r[:, q], tt) for q in range(3)], 1) - r)
    if kind == 'cloth':                                                   # a layer close under another stays under it
        flat = p
        for f in nets: flat = np.concatenate([flat, flat[f.e].mean(1)])
        face = norm(np.cross(p[t[:, 1]] - p[t[:, 0]], p[t[:, 2]] - p[t[:, 0]])); face = face if (normals(r, tt) * (r - r.mean(0))).sum(1).mean() > 0 else -face
        way = np.zeros_like(r); np.add.at(way, tt.ravel(), np.repeat(np.tile(face, (4 ** steps, 1)), 3, axis=0)); way = norm(way); under = np.zeros(len(r)); A, E1, E2 = p[t[:, 0]], p[t[:, 1]] - p[t[:, 0]], p[t[:, 2]] - p[t[:, 0]]
        for i in range(len(t)):
            h = np.cross(way, E2[i]); d = h @ E1[i]; d = np.where(np.abs(d) < 1e-6, 1e-6, d); z = flat - A[i]; u = (z * h).sum(1) / d; q = np.cross(z, E1[i]); v = (way * q).sum(1) / d; far = q @ E2[i] / d; hit = (u > -.05) & (v > -.05) & (u + v < 1.05) & (far > .25) & (far < 7) & (way @ face[i] > .3); under[hit] = 1
        for _ in range(3): under = np.maximum(under, fine_mean(under, tt) * 1.15).clip(0, 1)
        r = r - way * (2.6 * under)[:, None]
        if straight: r = r + straight * (flat - r)                           # (stiff cloth cut straight: its sides nearly flat, its corners only eased)
        if square is not None: k = step(flat[:, 1], *square[:2])[:, None]; r = r * (1 - k) + flat * k      # (its top as it was: under another part, which may be torn)
    elif straight: r = r + straight * (first_ - r)
    for _ in range(steps):
        a, b, d = (uv[:, 0] + uv[:, 1]) / 2, (uv[:, 1] + uv[:, 2]) / 2, (uv[:, 2] + uv[:, 0]) / 2; uv = np.concatenate([np.stack(x, 1) for x in ((uv[:, 0], a, d), (uv[:, 1], b, a), (uv[:, 2], d, b), (a, b, d))]); of = np.tile(of, 4)
    if relief is not None:                                                # what is painted on it, in relief: fingers
        way = broad(normals(r, tt), tt, 3); way = way if ((way * (r - r.mean(0))).sum(1) > 0).mean() > .5 else -way; v = tt.ravel(); h = np.bincount(v, relief(uv.reshape(-1, 2), of), len(r)) / np.maximum(np.bincount(v, minlength=len(r)), 1)
        A, E1, E2 = p[t[:, 0]], p[t[:, 1]] - p[t[:, 0]], p[t[:, 2]] - p[t[:, 0]]; gap, thick = np.full(len(r), 9.), np.full(len(r), 99.); face = norm(np.cross(E1, E2)) * (1 if (normals(r, tt) * way).sum(1).mean() > 0 else -1)
        for i in range(len(t)):                                           # (none where there is a gap already, less where there is little to sink into)
            x = np.cross(way, E2[i]); d = x @ E1[i]; d = np.where(np.abs(d) < 1e-6, 1e-6, d); z = r - A[i]; a = (z * x).sum(1) / d; q = np.cross(z, E1[i]); b = (way * q).sum(1) / d; far = q @ E2[i] / d; hit = (a > -.02) & (b > -.02) & (a + b < 1.02) & (way @ face[i] < -.2)
            m = hit & (far > .4); gap[m] = np.minimum(gap[m], far[m]); m = hit & (far < -1.2); thick[m] = np.minimum(thick[m], -far[m])
        even = r                                                          # (nor in a fold the shape has already)
        for _ in range(14): even = np.stack([fine_mean(even[:, q], tt) for q in range(3)], 1)
        fold = ((even - r) * way).sum(1)
        for _ in range(4): fold = np.maximum(fold, fine_mean(fold, tt))
        h = np.maximum(h * step(gap, 3.5, 8) * (1 - step(fold, .1, .5)), -.3 * thick)
        for _ in range(2): h = (h + fine_mean(h, tt)) / 2
        was = normals(r, tt); r = r + way * h[:, None]; now = normals(r, tt); sign = 1 if (was * way).sum(1).mean() > 0 else -1; return r, norm(broad(was, tt, 12) * sign + 1.0 * (now - was) * sign), tt, uv, of, first_ - r
    nn = normals(r, tt); solid = ((nn * (r - r.mean(0))).sum(1) > 0).mean() > .5; nn = nn if solid else -nn
    if len(hard):                                                         # each side of an edge has its own normals
        m = len(tt); e = np.sort(np.concatenate([tt[:, [0, 1]], tt[:, [1, 2]], tt[:, [2, 0]]]), 1); key = e[:, 0] * n + e[:, 1]; soft = ~np.isin(key, hard[:, 0] * n + hard[:, 1]); f = np.tile(np.arange(m), 3)[soft]; k = key[soft]; o = np.argsort(k, kind='stable'); k, f = k[o], f[o]; s = k[1:] == k[:-1]; a, b = f[:-1][s], f[1:][s]; g = np.arange(m)
        while True:
            low = np.minimum(g[a], g[b]); new = g.copy(); np.minimum.at(new, a, low); np.minimum.at(new, b, low); new = new[new]
            if (new == g).all(): break
            g = new
        _, first, back = np.unique(tt.ravel() * m + np.repeat(g, 3), return_index=True, return_inverse=True); r = r[tt.ravel()[first]]; first_ = first_[tt.ravel()[first]]; tt = back.reshape(-1, 3); nn = normals(r, tt) * (1 if solid else -1)
    return r, nn, tt, uv, of, first_ - r


def normals(p, t):
    c = np.cross(p[t[:, 1]] - p[t[:, 0]], p[t[:, 2]] - p[t[:, 0]]); n = np.zeros_like(p); [np.add.at(n, t[:, k], c) for k in range(3)]; return norm(n)


def fine_mean(x, t):
    s = np.zeros(len(x)); k = np.zeros(len(x))
    for a, b in ((0, 1), (1, 2), (2, 0)): np.add.at(s, t[:, a], x[t[:, b]]); np.add.at(s, t[:, b], x[t[:, a]]); np.add.at(k, t[:, a], 1); np.add.at(k, t[:, b], 1)
    return s / np.maximum(k, 1)


def broad(n, t, times):
    """Lit by its large forms: normals evened out over the surface, so that the edge of the shadow is one clean line"""
    e = np.unique(np.sort(np.concatenate([t[:, [0, 1]], t[:, [1, 2]], t[:, [2, 0]]]), 1), axis=0); k = np.maximum(np.bincount(e.ravel(), minlength=len(n)), 1)[:, None]
    for _ in range(times): q = np.zeros_like(n); np.add.at(q, e[:, 0], n[e[:, 1]]); np.add.at(q, e[:, 1], n[e[:, 0]]); n = norm(n + q / k)
    return n


# ---- pictures ----
def fingers(idx, pal, k=4, reach=3.4, deep=1.9):
    """The relief of a painted hand: the thin dark lines between its fingers become the grooves they stand for, and what lies
    between two of them is as round as a finger. (reach: half a finger's width in texels; deep: in game units) -> height at (x, y)"""
    L = pal[idx].mean(-1); L[idx == 0] = np.nan; L = np.where(np.isnan(L), np.nanmean(L), L); L = np.asarray(Image.fromarray(L.astype('f4')).resize((L.shape[1] * k, L.shape[0] * k), Image.BICUBIC))
    def slide(x, n, f):
        for ax in (0, 1): q = np.pad(x, [(n, n) if a == ax else (0, 0) for a in (0, 1)], mode='edge'); x = f(np.stack([np.take(q, np.arange(x.shape[ax]) + d, ax) for d in range(2 * n + 1)]), 0)
        return x
    n = int(2.2 * k); hat = slide(slide(L, n, np.max), n, np.min) - L; line = np.clip((hat - 20) / 30, 0, 1)      # (thin and dark, against what is about it)
    R = int(reach * k); H = np.zeros_like(line)
    for dy in range(-R, R + 1):
        for dx in range(-R, R + 1):
            d = np.hypot(dx, dy) / R
            if d < 1: H = np.maximum(H, np.roll(line, (dy, dx), (0, 1)) * (1 - np.sqrt(1 - (1 - d) ** 2)))
    def at(uv, _):
        x, y = np.clip(uv[:, 0] * k - .5, 0, H.shape[1] - 1.01), np.clip(uv[:, 1] * k - .5, 0, H.shape[0] - 1.01); a, b = x.astype(int), y.astype(int); fx, fy = x - a, y - b
        return -deep * ((H[b, a] * (1 - fx) + H[b, a + 1] * fx) * (1 - fy) + (H[b + 1, a] * (1 - fx) + H[b + 1, a + 1] * fx) * fy)
    at.H = H; return at


def cover(shape, tris, grow=0.):
    """The texels that triangles touch"""
    m = np.zeros(shape, bool)
    for q in tris:
        lo = np.maximum(np.floor(q.min(0) - grow).astype(int), 0); hi = np.minimum(np.ceil(q.max(0) + grow).astype(int), [shape[1], shape[0]]); x, y = np.meshgrid(np.arange(lo[0], hi[0]) + .5, np.arange(lo[1], hi[1]) + .5)
        if not x.size: continue
        a = (q[1, 0] - q[0, 0]) * (q[2, 1] - q[0, 1]) - (q[1, 1] - q[0, 1]) * (q[2, 0] - q[0, 0]); s = 1 if a >= 0 else -1; ok = np.ones(x.shape, bool)
        for k in range(3):
            u, v = q[k], q[(k + 1) % 3]; d = v - u; ok &= s * (d[0] * (y - u[1]) - d[1] * (x - u[0])) >= -(.5 * (abs(d[0]) + abs(d[1])) + grow * np.hypot(*d))
        m[lo[1]:hi[1], lo[0]:hi[0]] |= ok
    return m


def islands(uv):
    """Groups of triangles that hang together in the texture"""
    k = np.round(uv.reshape(-1, 2) * 2).astype(int); _, w = np.unique(k, axis=0, return_inverse=True); w = w.reshape(-1, 3); up = np.arange(w.max() + 1)
    while True:
        low = up[w].min(1); new = up.copy(); np.minimum.at(new, w.ravel(), np.repeat(low, 3)); new = new[new]
        if (new == up).all(): return up[w[:, 0]]
        up = new


def fill(a, known, times):
    """Colours carried outwards over what isn't known"""
    a = a.copy(); known = known.copy()
    for _ in range(times):
        if known.all(): break
        for ax, d in ((0, 1), (0, -1), (1, 1), (1, -1)):
            k = np.roll(known, d, ax); v = np.roll(a, d, ax); i = np.arange(a.shape[ax]) == (0 if d > 0 else a.shape[ax] - 1); k = k & ~(i[:, None] if ax == 0 else i[None]); new = k & ~known; a[new] = v[new]; known |= new
    return a, known


def whole_cloth(u, page, sheet):
    """Places in the texture moved off its empty edge (cloth that isn't torn: drawn finer, an edge a pixel too far in would look bitten)"""
    u = u.copy(); q = u.reshape(-1, 2); of = np.repeat(page, 3)
    for g in np.unique(page):
        a = sheet(g) > 0; good = a.copy()
        for ax in (0, 1):
            for d in (1, -1): good &= np.roll(a, d, ax)
        at, back = np.unique(np.round(q[of == g] * 8).astype(int), axis=0, return_inverse=True); at = at / 8.; new = at.copy(); y, x = np.clip(at[:, 1].astype(int), 0, a.shape[0] - 1), np.clip(at[:, 0].astype(int), 0, a.shape[1] - 1)
        for j in np.flatnonzero(~good[y, x]):
            y0, x0 = max(y[j] - 8, 0), max(x[j] - 8, 0); w = np.argwhere(good[y0:y[j] + 9, x0:x[j] + 9])
            if len(w): c = w + [y0, x0] + .5; new[j] = c[np.linalg.norm(c - at[j, ::-1], axis=1).argmin()][::-1]
        q[of == g] = np.where((new != at).any(1)[back.ravel(), None], new[back.ravel()], q[of == g])
    return u


def up(a, k, soft):
    """k times larger, smoothly (a: h, w, channels)"""
    h, w, c = a.shape; r = 3; out = a.astype(np.float32)
    for ax, n in ((0, h), (1, w)):
        x = (np.arange(n * k) + .5) / k - .5; i0 = np.floor(x).astype(int); acc = 0; tot = 0; out = np.moveaxis(out, ax, 0)
        for d in range(1 - r, r + 1):
            g = np.exp(-((i0 + d - x) / soft) ** 2 / 2).astype(np.float32); acc = acc + out[np.clip(i0 + d, 0, n - 1)] * g[:, None, None]; tot = tot + g
        out = np.moveaxis(acc / tot[:, None, None], 0, ax)
    return out


def step(x, a, b): t = np.clip((x - a) / (b - a), 0, 1); return t * t * (3 - 2 * t)


CHIN = [-9.5, -7.5]                                                       # from where up it is the face, in the head's own units
SOFT = [.62]                                                             # how soft every other edge is (a fighter's own: "soft")
FINE = []                                                                # areas drawn as sharply as eyes: small signs (a fighter's own: "fine")
CALM = [0, None]                                                               # how much the folds of a jaw are smoothed (a fighter's own: "calm jaw")
EYES = [.46]                                                             # how soft the edges in an eye are, in texels (a fighter's own: "eyes")


LONG = [0]                                                               # whether what is being rounded is a weapon that is part of a hand
EVEN = {}                                                                # areas with hardly any steps of tone: how much (a fighter's own: "even")


def redraw(idx, pal, k, tones=7, soft=None, crisp=.75):
    """Indexed picture -> colours k times as large, how much each ramp has there, and where there is anything"""
    fine = EYES[0]; soft = soft or SOFT[0]; there = idx > 0; solid = step(up(there[..., None].astype(np.float32), k, soft)[..., 0], .5 - .055, .5 + .055); idx, _ = fill(np.where(there, idx, 1), there, 12) if there.any() else (idx, 0)
    h, w = idx.shape; R = len(RAMPS); one = np.stack([(idx >= a) & (idx <= b) for a, b, _ in RAMPS], -1).astype(np.float32); m = up(one, k, soft)
    small = one[..., [i for i, r in enumerate(RAMPS) if r[2] == 'eyes' or r[2] in FINE]].max(-1, initial=0); near = small.copy()                       # an eye is a few texels: every one of them counts
    for ax in (0, 1):
        for d in (-1, 1, -2, 2): near = np.maximum(near, np.roll(small, d, ax))
    eye = up(near[..., None], k, .8); m = m + eye * (up(one, k, fine) - m)
    s = np.sort(m, -1); m = step(m - (s[..., -2:-1] + s[..., -1:]) / 2 , -.055, .055); m /= np.maximum(m.sum(-1, keepdims=True), 1e-6); C = np.zeros((h * k, w * k, 3), np.float32)
    for r, (a, b, _) in enumerate(RAMPS):
        on = one[..., r] > 0
        if not on.any(): continue
        seg = pal[a:b + 1].astype(np.float32); y = seg @ np.float32([.3, .59, .11]); v, _ = fill(np.where(on, idx.astype(np.float32) - a, 0), on, 6); even = EVEN.get(RAMPS[r][2])
        if even is not None:                                              # (smooth stuff: its light and shade run into each other, no steps)
            for ax in (0, 1, 0, 1): v = (np.roll(v, 1, ax) + 2 * v + np.roll(v, -1, ax)) / 4
        v = up(v[..., None], k, fine if RAMPS[r][2] == 'eyes' or RAMPS[r][2] in FINE else soft)[..., 0]
        n = tones if b - a > 20 else max(3, tones - 2); span = (b - a + 1) / n; q = v / span; i = np.floor(q); q = (i + step(q - i, .5 - .16, .5 + .16) * 1. ) * span; v = v + (crisp if even is None else even) * (q - v); v = np.clip(v, 0, b - a)      # steps of tone with soft edges
        c = np.stack([np.interp(v, np.arange(b - a + 1), seg[:, z]) for z in range(3)], -1)
        if RAMPS[r][2] == 'hair' and a == b: c[:] = 128.                             # (one colour, near black: grey here, and the game's palette gives it its own)
        C += c * m[..., r:r + 1]
    return C, m, solid


def atlas(page, pal, uvs, k):
    """A texture page redrawn, each island for itself so that no colour runs in from the neighbours. -> colours, ramps, the box used"""
    uv = np.concatenate(uvs); lo = np.maximum(np.floor(uv.reshape(-1, 2).min(0)).astype(int) - 2, 0); hi = np.minimum(np.ceil(uv.reshape(-1, 2).max(0)).astype(int) + 2, page.shape[::-1]); own = -np.ones(page.shape, int); isl = islands(uv); groups = []
    for g in np.unique(isl):                                              # islands that share texels are one
        m = cover(page.shape, uv[isl == g]); hit = [x for x in groups if (x & m).any()]; groups = [x for x in groups if not (x & m).any()]
        for x in hit: m = m | x
        groups.append(m)
    H, W = (hi - lo)[::-1]; C = np.zeros((H * k, W * k, 3), np.float32); M = np.zeros((H * k, W * k, len(RAMPS)), np.float32); A = np.ones((H * k, W * k), np.float32); lab = -np.ones((H, W), int)
    for i, g in enumerate(groups): lab[g[lo[1]:hi[1], lo[0]:hi[0]]] = i
    near, _ = fill(lab, lab >= 0, 8); src = page[lo[1]:hi[1], lo[0]:hi[0]]
    for i in range(len(groups)):
        m = near == i; ys, xs = np.nonzero(m)
        if not len(ys): continue                                          # (thinner than a texel)
        y0, y1, x0, x1 = max(ys.min() - 4, 0), min(ys.max() + 5, H), max(xs.min() - 4, 0), min(xs.max() + 5, W); f, _ = fill(src[y0:y1, x0:x1], ((lab == i) | (lab < 0))[y0:y1, x0:x1], 40)
        c, r, a = redraw(f, pal, k); z = m[y0:y1, x0:x1].repeat(k, 0).repeat(k, 1); C[y0 * k:y1 * k, x0 * k:x1 * k][z] = c[z]; M[y0 * k:y1 * k, x0 * k:x1 * k][z] = r[z]; A[y0 * k:y1 * k, x0 * k:x1 * k][z] = a[z]
    return C, M, A, (lo, hi)


# ---- a fighter ----
def connected(t):
    """Which piece each triangle is of"""
    up_ = np.arange(t.max() + 1)
    while True:
        low = up_[t].min(1); new = up_.copy(); np.minimum.at(new, t.ravel(), np.repeat(low, 3)); new = new[new]
        if (new == up_).all(): return up_[t[:, 0]]
        up_ = new


def ramp(x, a, b): return step(x, a, b)


# where a part gives way to the next one along: (part, its neighbour, the joint's own height, how far below and above the joint they blend)
BLEND = {'upperarm': ('forearm', 'forearm', 'down', 11), 'forearm': ('upperarm', 'forearm', 'up', 11), 'thigh': ('hips', 'thigh', 'up', 22)}          # (not the trouser legs: they hang under the coat, stiff, as in the games)


def weights(p, bone, J, B, knee=False, skinny=False):
    """Where two parts meet both go half with each, so that a bent joint stays round"""
    W = np.zeros((len(p), 30)); W[:, B.get(bone, bone)] = 1
    if not isinstance(bone, str): return W
    kind, side = bone.rsplit('_', 1) if bone[-2:] in ('_l', '_r') else (bone, '')
    if skinny and kind in ('thigh', 'shin'):                              # bare legs: round at the knee, and the thigh goes on into the hips
        f = ramp(p[:, 1] - J[B[f'shin_{side}']][1], -9, 9); a, b = B[f'thigh_{side}'], B[f'shin_{side}']; h = ramp(p[:, 1] - J[a][1], -6, 16) * .5 * (kind == 'thigh'); W[:] = 0; W[:, b] = 1 - f; W[:, a] = f * (1 - h); W[:, 0] = f * h; return W
    if skinny and kind == 'chest': f = ramp(p[:, 1] - J[1][1], -8, 10); W[:, 1] = f; W[:, 0] = 1 - f; return W          # (the waist)
    if kind in BLEND:
        other, joint, way, far = BLEND[kind]; other = other if other == 'hips' else f'{other}_{side}'; y = p[:, 1] - J[B[f'{joint}_{side}']][1]; f = ramp(y, -far, far); f = f if way == 'up' else 1 - f; W[:, B[other]] = f; W[:, B[bone]] = 1 - f
    # (trouser legs in two parts with nothing over the knee, `knee`: each ends in a dome about the joint and turns whole, as in the games: blended they would fall in when she kneels)
    return W


NEXT = {'head': 'chest', 'upperarm': 'chest', 'forearm': 'upperarm', 'hand': 'forearm'}


def nearest(a, b, far):
    """For each of a the nearest of b no further than far: how far (else far), and which"""
    d, k = np.full(len(a), float(far)), np.zeros(len(a), int); x = np.flatnonzero(((a > b.min(0) - far) & (a < b.max(0) + far)).all(1)) if len(b) else []
    y = np.flatnonzero(((b > a.min(0) - far) & (b < a.max(0) + far)).all(1)) if len(b) else []
    if not len(x) or not len(y): return d, k
    A, B_ = a[x].astype('f4'), b[y].astype('f4')
    for i in range(0, len(x), 1000):
        q = np.sqrt(((A[i:i + 1000, None] - B_[None]) ** 2).sum(2)); j = q.argmin(1); q = q[np.arange(len(q)), j]; ok = q < far; d[x[i:i + 1000][ok]] = q[ok]; k[x[i:i + 1000][ok]] = y[j[ok]]
    return d, k


GARMENT = [[], []]                                                         # inks that go on from part to part as skin does (a shirt: "one with skin"), and trousers that do from the hips to the legs ("one garment")
BIG = {}                                                                  # looks of the hands that go with a part's second shape


def join(made, pagefile, knee=False, skinny=False):
    """Where skin goes on from one part to the next (throat, shoulder, elbow, wrist) it is one skin: lit as one, and no line is
    drawn between them (at the elbow and the wrist, painted for each part alone, they come to one tone too). -> the parts' normals, and for each point how far it is of such a place, and how near its neighbour is"""
    lo, hi = next((a, b) for a, b, x in RAMPS if x == 'skin'); names = [m[5] if isinstance(m[5], str) else '' for m in made]; bare, worn, N, mark, by = [], [], [m[1].copy() for m in made], [np.zeros(len(m[0])) for m in made], [np.full(len(m[0]), 99.) for m in made]
    for p, n, t, u, page, *_ in made:
        q = u.mean(1); s = np.zeros(len(t)); w_ = np.zeros(len(t))
        for g in np.unique(page): pic = pagefile(g); m = page == g; x = pic[np.clip(q[m, 1].astype(int), 0, pic.shape[0] - 1), np.clip(q[m, 0].astype(int), 0, pic.shape[1] - 1)]; s[m] = np.any([(x >= a_) & (x <= b_) for a_, b_ in [(lo, hi), *GARMENT[0]]], 0); w_[m] = np.any([(x >= a_) & (x <= b_) for a_, b_ in GARMENT[1]], 0) if GARMENT[1] else 0
        for x, to in ((s, bare), (w_, worn)): to.append(np.bincount(t.ravel(), np.repeat(x, 3), len(p)) / np.maximum(np.bincount(t.ravel(), minlength=len(p)), 1))
    shape_of = lambda m: BIG.get(m[6], m[6] - 49 if 49 <= m[6] < 64 else 0)      # (a body in two sizes: each joined to its own)
    for i, a in enumerate(names):
        kind, side = a.rsplit('_', 1) if a[-2:] in ('_l', '_r') else (a, ''); after = {**NEXT, 'shin': 'thigh', 'thigh': 'hips'} if skinny else {**NEXT, **({'thigh': 'hips'} if GARMENT[1] else {'shin': 'thigh'})} if knee else NEXT
        if kind not in after: continue
        b = after[kind]; b = b if b in ('chest', 'hips') else f'{b}_{side}'
        for j in [j for j, x in enumerate(names) if x == b and (b == 'hips' or shape_of(made[i]) == shape_of(made[j]))]:
            for x, y in ((i, j), (j, i)):
                if x == j and i != next(k for k, y in enumerate(names) if y == a and shape_of(made[k]) == shape_of(made[i])): continue
                if kind in (('forearm',) if skinny else ('shin', 'hand')): bare[x], bare[y] = np.ones(len(bare[x])), np.ones(len(bare[y]))      # (cloth, all of it; or the wraps, which go on over the wrist)
                if kind == 'thigh' and GARMENT[1]: bare[x], bare[y] = worn[x], worn[y]
                there = np.flatnonzero(bare[y] > .5)
                if not len(there): continue
                d, k = nearest(made[x][0], made[y][0][there], 14); w = .5 * (1 - step(d, 0, 9)) * bare[x]; mark[x] = np.maximum(mark[x], (.5 - .5 * step(d, 7, 11) + .5 - .5 * (step(d, 0, 6) if b not in ('chest', 'hips') and kind != 'shin' and not (skinny and kind == 'forearm') else 1)) * bare[x]); N[x] = norm(N[x] * (1 - w)[:, None] + made[y][1][there][k] * w[:, None])
                if x == i: by[x] = np.minimum(by[x], d)
    return N, mark, by


CLOTH = {'thigh': 'coat', 'shin': 'trouser legs'}


def main():
    a = argparse.ArgumentParser(description=__doc__.split('\n')[0]); a.add_argument('--character', default='haohmaru'); a.add_argument('--game', required=True); a.add_argument('--parts', required=True, help='folder with mesh_*.obj and tex_*.png'); a.add_argument('--palette', required=True, help='palette dump (.pal); two with a comma between them for a fighter whose versions share a model')
    a.add_argument('--out', required=True); a.add_argument('--scale', type=int, default=6); a.add_argument('--steps', type=int, default=3); a.add_argument('--keep', type=float, default=.8); o = a.parse_args()
    here = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, here); import make_haohmaru as mh, cloth as nets; from import_model import AREAS, CARRIED
    ch = json.load(open(os.path.join(here, 'characters.json'), encoding='utf-8'))[o.character]; own = json.load(open(os.path.join(here, o.character + '.json'), encoding='utf-8')); G = ch['parts'][o.game]; base, B, J = int(G['base'], 16), {**mh.B, 'held_l': mh.B['hand_l'], 'held_r': mh.B['hand_r']}, np.array(G.get('joints', ch['joints']), float)
    pals = []
    for x in o.palette.split(','): w = np.frombuffer(open(x, 'rb').read()[:1024], '>u4'); pals.append(np.stack([(w >> 16) & 255, (w >> 8) & 255, w & 255], 1).astype(np.float32))
    pal = pals[0]; second = {base + G['step'] * i for i in G.get('second look', [])} if len(pals) > 1 else set()      # (heads of another version of the fighter, who shares the rest of the body and has a palette of its own)
    read = lambda i: read_part(f"{o.parts}/mesh_{at(i):06X}.obj"); at = lambda i: int(i) if int(i) > 0xFFFF else base + G['step'] * int(i); game = o.game.split(':')[0]
    worn, knee = {int(i): x for i, x in G.get('worn', {}).items()}, G.get('bare legs', False)
    several = {int(b): x for b, x in G.get('shapes', {}).items()}            # a part the game changes with the pose: [[parts alike], ...], the usual one first
    if 0 in several:                                                      # (each with its own cloth)
        strict_ = own['remaster']['strict']; strict_[o.game] = [y for x in strict_[o.game] for y in ([x] if 'parts' in x else [{**x, 'name': x['name'] + f' {k + 1}' * (k > 0), 'hip': ids[0], 'shape': k + 1} for k, ids in enumerate(several[0])])]
    TAME[0] = own['remaster'].get('tame', 0); HEM[0] = own['remaster'].get('hem', HEM[0]); SPIKES[0] = own['remaster'].get('spikes', 0); EYES[0] = own['remaster'].get('eyes', EYES[0]); SOFT[0] = own['remaster'].get('soft', SOFT[0]); CALM[0] = own['remaster'].get('calm jaw', 0); FINE[:] = own['remaster'].get('fine', []); EVEN.clear(); EVEN.update(own['remaster'].get('even', {}))
    skinny = G.get('skin legs', False); own_ramps = own['remaster'].get('ramps', {}); own_ramps = own_ramps.get(own_ramps.get(o.game) if isinstance(own_ramps.get(o.game), str) else o.game)
    if own_ramps: RAMPS[:] = [(int(a_, 16), int(b_, 16), x) for a_, b_, x in own_ramps]
    AREAS = ['skin'] + [x for x in dict.fromkeys(r[2] for r in RAMPS) if x not in ('skin', '')] if own_ramps else AREAS[:10] + ['hair', 'eyes']; AREAS += [''] * (16 - len(AREAS))
    if G.get('variant') == 'bust': RAMPS[:] = [(a_, b_, 'sash' if x == 'gourd' else x) for a_, b_, x in RAMPS]
    # what to make: (part, bone, look), a look being shown only while the game shows that part: heads 1-48, hips 49-, left hands 64-, right hands 160-
    todo, parts, props = [], [], []; faces = {i: k for k, ids in G['faces'].items() for i in ids}
    for b, ids in G['bones'].items():
        b = int(b); name = mh.BONES[b]
        if name == 'head': plain = [i for i in ids if i not in faces]; order = plain[:1] + sorted(faces); BIG.update({order.index(i) + 1: 1 for i in order if i in G.get('big', [])}); todo += [(i, name, n + 1) for n, i in enumerate(order)]; parts += [(game, at(i), b, 0, order.index(i) if i in order else 0) for i in ids]
        elif b in several: todo += [(ids_[0], name, 49 + k) for k, ids_ in enumerate(several[b])]; parts += [(game, at(i), b, 0, k) for k, ids_ in enumerate(several[b]) for i in ids_]
        else: todo += [(i, name, 0) for i in [i for i in ids if i not in worn][-1:] + [i for i in ids if i in worn]]; parts += [(game, at(i), b, 0, 0) for i in ids]
    def inks(c, uv, page):                                                # the material in the middle of each triangle
        mid, ink = uv.mean(1).astype(int), np.zeros(len(uv), int)
        for g in np.unique(page): sheet = np.asarray(Image.open(glob.glob(f'{o.parts}/tex_{g:X}_pal*_8.png')[0])); m = page == g; ink[m] = sheet[mid[m, 1].clip(0, sheet.shape[0] - 1), mid[m, 0].clip(0, sheet.shape[1] - 1)]
        return np.array([next((r[2] for r in RAMPS if r[0] <= x <= r[1]), '') for x in ink])
    def hand(i): c, uv, page = read(i); g = connected(weld(c)[1]); ok = g == g[np.argmin(np.linalg.norm(c, axis=2).min(1))] if i not in own['remaster'].get('loose fingers', {}).get(o.game, []) else np.ones(len(c), bool); ok = ok | np.isin(inks(c, uv, page), own['remaster'].get('hand plate', {}).get(o.game, [])); return c[ok], uv[ok], page[ok]          # (loose fingers: hands whose fingers aren't sewn on)
    alike = []; tips = {int(i): k for i, k in G.get('tips', {}).items()}     # (many parts are one hand holding different things; tips: which shape the end of what it holds has, where that changes)
    for i in G['hands']:
        c, uv, _ = hand(i); n = next((n for n, (c_, uv_, tip_) in enumerate(alike) if tip_ == tips.get(i) and i not in G.get('held own', []) and c.shape == c_.shape and np.abs(c - c_).max() < .3 and np.abs(uv - uv_).max() < 1.5), len(alike))
        if n == len(alike): alike.append((c, uv, tips.get(i) if i not in G.get('held own', []) else i)); sides_ = G.get('one side', {}).get(str(i), 'lr'); todo += [(i, f'{x}_{z}', k + n) for k, z in ((64, 'l'), (160, 'r')) if z in sides_ for x in ('hand', *['held'] * (i in G.get('held own', [])))] + [(i, 'sword', x + n) for x in (64, 160) if i in tips]
        if i in G.get('big', []): BIG[64 + n] = BIG[160 + n] = 1
        parts.append((game, at(i), 4, 1 if i in G.get('holds more', []) else 4, n))      # (1: what it holds stays the game's own)
    print(f"  {len(G['hands'])} hands, {len(alike)} different"); reliefs = {}; sheets = {}
    slot = lambda k: 17 if k == 8 and own['remaster'].get('hakama') else 20 + k          # (the knees of trousers in one piece have 28 and 29: a ninth piece goes where a charm would)
    for k, i in enumerate(G['hidden'][:10]): todo.append((i, slot(k), 0)); parts.append((game, at(i), 5, 2, 0)); props.append((game, at(i), slot(k), np.concatenate([np.array((G.get('moved turn', []) + [0] * 10)[k] or np.eye(3)).T, np.zeros((1, 3))])))      # his hair: the game moves its three parts
    for k in CARRIED:
        ids = G['carried'].get(k, {}); first = min(map(int, ids), default=0)
        if k == 'charm' and ids: todo.append((first, 'charm', 0)); size = lambda x: np.linalg.norm(x[1])
        for i, x in ids.items():
            at_ = np.array([*(np.eye(3) * size(x) / size(ids[str(first)])), [0, 0, 0]]) if k == 'charm' else np.array([x[1], x[2], np.cross(x[1], x[2]) / max(np.linalg.norm(x[1]), 1e-9), np.array(x[0]) / UNIT]); props.append((game, at(i), CARRIED[k], at_))
            if k == 'charm' and int(i) not in sum(G['bones'].values(), []) or int(i) not in G['hands'] and int(i) not in sum(G['bones'].values(), []): parts.append((game, at(i), 0, 2, 0))      # (or lying about by itself)
    for k in ('sword', 'scabbard'):
        if not G['carried'].get(k): continue
        i, x = next(iter(G['carried'][k].items())); todo.append((int(i), k, 0))
    framed = lambda c, k, i: (c - np.array(G['carried'][k][str(i)][0])) @ np.array([G['carried'][k][str(i)][1], G['carried'][k][str(i)][2], np.cross(*G['carried'][k][str(i)][1:])]).T
    def pieces(c, near):
        g = connected(weld(c)[1]); return g, [q for q in np.unique(g) if near(c[g == q].reshape(-1, 3))]
    held = lambda q: np.percentile(np.linalg.norm(q[:, 1:], axis=1), 80) < own['remaster'].get('held', 13) and np.ptp(q[:, 0]) > 2
    # the shapes
    import straps; hard = own['remaster'].get('hardware', {}).get(o.game, {}); gear, erase = [], {}; gear_page = straps.Page({n: (a_, b_) for a_, b_, n in RAMPS if n}, own['remaster'].get('hardware inks', {}).get(o.game, {})) if hard else None
    made, uvs, plain, back_, of_shin = [], {}, {}, [], {}; pieces_of = {}; own_cloth = [y for x in own['remaster'].get('strict', {}).get(o.game, []) for y in ([{**x, 'part': q} for q in x['parts']] if 'parts' in x else [x])]; moved_at = {slot(k): np.array(x, float) for k, x in enumerate(G.get('moved at', []))}
    for i, bone, look in todo:
        c, uv, page = read(i)
        if i in G.get('both sides', []):                                  # (a flat thing the game has twice, face to face, for its two sides: once, drawn from both sides)
            same = {}; n_ = np.cross(c[:, 1] - c[:, 0], c[:, 2] - c[:, 0])[:, 0]
            for k in np.argsort(-n_): same.setdefault(tuple(sorted(map(tuple, np.round(c[k], 1)))), k)
            ok = np.sort(list(same.values())); c, uv, page = c[ok], uv[ok], page[ok]
        if i in G.get('apart', []) and bone in ('chest', 'charm'):        # (a chest with the scabbard on its back in one part: the body is one thing, what isn't sewn to it another)
            whole = connected(weld(c)[1]); body_ = whole == np.bincount(whole).argmax(); body_ = body_ if bone == 'chest' else ~body_; c, uv, page = c[body_], uv[body_], page[body_]
        if str(i) in G.get('off', {}) and bone in ('chest', 'hips'): whole = connected(weld(c)[1]); keep_ = np.array([(whole == q).sum() not in G['off'][str(i)] for q in whole]); c, uv, page = c[keep_], uv[keep_], page[keep_]      # (what he carries on his back, by its number of triangles: a sword that is drawn from there is one with the one in his hand)
        if str(bone)[:4] == 'shin' and own['remaster'].get('plain top'):  # (the top of a trouser leg, inside the one above it: rounder now, it shows at the knee, and must not show a pattern)
            of_, over = own['remaster']['plain top']; y_ = c[..., 1]; top_ = (y_.min(1) > -3) & (y_.mean(1) > over); k = inks(c, uv, page) == of_; k = k & ~top_
            if k.any() and top_.any(): a_, b_ = uv[:, 1] - uv[:, 0], uv[:, 2] - uv[:, 0]; size = np.abs(a_[:, 0] * b_[:, 1] - a_[:, 1] * b_[:, 0]) * k * np.exp(-((y_.mean(1) + 30) / 20) ** 2); j = size.argmax(); uv[top_] = uv[j].mean(0) + (uv[j] - uv[j].mean(0)) * .08; page[top_] = page[j]
        name = bone if isinstance(bone, str) else 'hair'; kind = 'thing' if name in ('sword', 'scabbard') or name[:4] == 'held' or name == 'charm' and own['remaster'].get('charm') == 'thing' else 'cloth' if name[:4] in ('thig', 'shin') and not skinny or i in worn else 'face' if name == 'head' else 'skin' if name == 'chest' or name[:4] in ('uppe', 'fore', 'hand', 'foot', 'thig', 'shin') else ''
        floor_ = own['remaster'].get('floor', {}).get(o.game, {}).get(name.rsplit('_', 1)[0])
        if floor_ is not None:                                            # (a hollow piece of armour whose underside has a hole in the games' own mesh, which shows more once it is round: a whole one instead)
            whole = connected(weld(c)[1]); big_ = whole == whole[c.reshape(-1, 3)[:, 1].argmax() // 3]; rim_ = np.unique(np.round(c[big_].reshape(-1, 3), 1), axis=0); rim_ = rim_[rim_[:, 1] < floor_]; mid = (rim_.max(0) + rim_.min(0)) / 2; rim_ = rim_[np.argsort(np.arctan2(rim_[:, 2] - mid[2], rim_[:, 0] - mid[0]))]; rim_ = np.array([c[big_].reshape(-1, 3)[np.linalg.norm(c[big_].reshape(-1, 3) - q, axis=1).argmin()] for q in rim_])
            mid = rim_.mean(0); new_ = np.stack([np.repeat(mid[None], len(rim_), 0), rim_, np.roll(rim_, -1, 0)], 1); n_ = np.cross(c[:, 1] - c[:, 0], c[:, 2] - c[:, 0]); under_ = np.flatnonzero(big_ & (c[..., 1].mean(1) < floor_)); k = under_[0]; out_ = np.sign((n_[big_] * (c[big_].mean(1) - c[big_].mean((0, 1)))).sum()); way_ = np.sign(np.cross(new_[0, 1] - new_[0, 0], new_[0, 2] - new_[0, 0])[1]); new_ = new_ if way_ == -out_ else new_[:, ::-1]; print(f'  {name}: a floor of {len(new_)} at {mid[1]:.0f}, was facing {way_ * out_:.0f}')
            old_ = big_ & (c[..., 1].max(1) < floor_); print(f'  {name}: {old_.sum()} of its own away'); uk_, pk_ = uv[k], page[k]; c, uv, page = c[~old_], uv[~old_], page[~old_]; c, uv, page = np.concatenate([c, new_]), np.concatenate([uv, np.repeat((uk_.mean(0) + (uk_ - uk_.mean(0)) * .08)[None], len(new_), 0)]), np.concatenate([page, np.repeat(pk_, len(new_))])
        relief = None
        if name[:4] == 'held':                                            # (a weapon that is another one from picture to picture: each hand has its own)
            mine = connected(weld(c)[1]); ok = mine != mine[np.argmin(np.linalg.norm(c, axis=2).min(1))]; c, uv, page = c[ok], uv[ok], page[ok]
        if name[:4] == 'hand':
            c, uv, page = hand(i); g = int(np.bincount(page).argmax()); lo = np.maximum(uv.reshape(-1, 2).min(0).astype(int) - 6, 0); hi = uv.reshape(-1, 2).max(0).astype(int) + 8; key = (g, *lo, *hi)
            if key not in reliefs: reliefs[key] = fingers(np.asarray(Image.open(glob.glob(f'{o.parts}/tex_{g:X}_pal*_8.png')[0]))[lo[1]:hi[1], lo[0]:hi[0]], pal)
            relief = lambda q, of, f=reliefs[key], lo=lo: f(q - lo, of)
        if name in ('sword', 'scabbard'):
            c = framed(c, name, i); wrist = framed(np.zeros((1, 3)), name, i)[0]; g, mine = pieces(c, held)
            if i in G['hands']: palm = g[np.argmin(np.linalg.norm(c - wrist, axis=2).min(1))]; mine = [q for q in mine if q != palm]
            if name == 'sword' and len(mine) > 1: pass
            few_ = G.get('pieces', {}).get('tip' if look else name)          # (by the triangles in each piece, where the game's own has several)
            if few_: mine = [q for q in np.unique(g) if (g == q).sum() in few_]
            armour_ = np.isin(inks(c, uv, page), own['remaster'].get('hand plate', {}).get(o.game, [])); mine = [q for q in mine if armour_[g == q].mean() < .5 or i not in G['hands']]
            if look: kind = ''
            ok = np.isin(g, mine); c, uv, page = c[ok], uv[ok], page[ok]; print(f'  {name}: {ok.sum()} triangles of part {i}, x {c[..., 0].min():.0f} to {c[..., 0].max():.0f}')
        LONG[0] = name[:4] == 'held'; shape = lambda c, uv, points, kind=kind: rounded(c, uv, o.steps + (relief is not None), (lambda k_: k_.get(o.game, k_))(own['remaster'].get('keep', {})).get(name, own['remaster'].get('keep', {}).get(name.rsplit('_', 1)[0], 1. if kind == 'thing' else .35 if kind == 'face' else o.keep)), .15 if kind == 'thing' or name == 'charm' else .6, kind, relief, None if skinny else (-40, -18) if name[:4] == 'shin' else (-55, -72) if (knee or name[:5] in own['remaster'].get('straight', {})) and name[:5] == 'thigh' else None, points, own['remaster'].get('straight', {}).get(name.rsplit('_', 1)[0], 0) if kind in ('cloth', '') else 0)
        plate = np.isin(inks(c, uv, page), own['remaster'].get('hand plate', {}).get(o.game, [])) if name[:4] == 'hand' else np.zeros(1, bool); few = own['remaster'].get('hair points', own['remaster'].get('points', 0)) if name == 'head' else own['remaster'].get('points', 0) if name in ('hips', 'sword', 'scabbard', 'hair') or name[:4] == 'held' else 0; ribbon = own['remaster'].get('crisp', {}) if name == 'hair' else {}; ink = inks(c, uv, page) if ribbon or name == 'head' else None; whole = connected(weld(c)[1]) if ribbon else None
        sleeve = np.isin(inks(c, uv, page), own['remaster'].get('sleeve', [])) if name[:5] == 'upper' else np.zeros(1, bool)
        if sleeve.any() and 'sleeve below' in own['remaster']: sleeve = sleeve & (c[..., 1].min(1) < own['remaster']['sleeve below'])          # (only its torn end)
        stiff_ = own['remaster'].get('things', {}).get(name, [])
        if stiff_: g_ = connected(weld(c)[1]); k_ = np.isin(inks(c, uv, page), stiff_); thing_ = np.array([k_[g_ == q].mean() > .5 for q in g_]) & ~(('small' in stiff_) & (g_ == np.bincount(g_).argmax())) | (('apart' in stiff_) & (g_ != np.bincount(g_).argmax()))          # ("small": not the body of the part itself; "apart": whatever is not sewn on to it)
        split_ = np.isin(inks(c, uv, page), own['remaster'].get('split', {}).get(name.rsplit('_', 1)[0], []))
        crisp = np.isin(whole, whole[np.isin(ink, list(ribbon))]) if ribbon else np.zeros(len(c), bool)
        if crisp.any() and not crisp.all():                               # (a ribbon in the hair keeps its corners)
            A_, B_ = (shape(c[m], uv[m], *q) for m, q in ((~crisp, (few,)), (crisp, (max(ribbon.values()), 'thing')))); k = len(A_[0]); p, n, t, u, of, moved = (np.concatenate(q) for q in ((A_[0], B_[0]), (A_[1], B_[1]), (A_[2], B_[2] + k), (A_[3], B_[3]), (np.flatnonzero(~crisp)[A_[4]], np.flatnonzero(crisp)[B_[4]]), (A_[5], B_[5])))
        elif plate.any():                                                 # (metal on the back of a glove: a thing of its own, lying on it)
            A_, B_ = shape(c[~plate], uv[~plate], few), rounded(c[plate], uv[plate], o.steps + 1, 1., .15, 'thing'); face_ = np.cross(c[plate][:, 1] - c[plate][:, 0], c[plate][:, 2] - c[plate][:, 0]).sum(0); w_ = norm(c[plate].mean((0, 1)) - c[~plate].mean((0, 1))); w_ = norm(face_) if abs(norm(face_) @ w_) > .5 else w_; w_ = w_ * np.sign(w_ @ (c[plate].mean((0, 1)) - c[~plate].mean((0, 1))))
            under = A_[0][(A_[1] @ w_) > .15]; over = lambda q: q - (q @ w_)[:, None] * w_; far, k = nearest(over(B_[0]), over(under), 4); up_ = np.where(far < 4, np.maximum((under @ w_)[k] + .7 - B_[0] @ w_, 0), 0)
            for _ in range(10): up_ = np.maximum(up_, fine_mean(up_, B_[2]))
            B_ = (B_[0] + up_[:, None] * w_, *B_[1:]); print(f'  part {i}: plate up by {up_.max():.1f}'); k = len(A_[0]); p, n, t, u, of, moved = (np.concatenate(q) for q in ((A_[0], B_[0]), (A_[1], B_[1]), (A_[2], B_[2] + k), (A_[3], B_[3]), (np.flatnonzero(~plate)[A_[4]], np.flatnonzero(plate)[B_[4]]), (A_[5], B_[5])))
        elif name == 'head' and own['remaster'].get('fringe'):            # (a fringe's strands end where they did: rounded over, but not along their edges, which would open and close the gaps between them)
            all_ = connected(weld(c)[1]); main_ = np.bincount(all_[np.isin(ink, ['skin', 'lips', 'eyes'])]).argmax(); m = (all_ != main_) & np.array([(np.isin(ink[all_ == q], ['hair'])).mean() > .8 and c[all_ == q][..., 0].max() > 12 for q in all_])
            CALM[1] = np.isin(ink, ['skin', 'lips', 'eyes'])[~m]; A_, B_ = shape(c[~m], uv[~m], few), shape(c[m], uv[m], 400); CALM[1] = None; k = len(A_[0]); p, n, t, u, of, moved = (np.concatenate(q) for q in ((A_[0], B_[0]), (A_[1], B_[1]), (A_[2], B_[2] + k), (A_[3], B_[3]), (np.flatnonzero(~m)[A_[4]], np.flatnonzero(m)[B_[4]]), (A_[5], B_[5])))
        elif name.rsplit('_', 1)[0] in own['remaster'].get('forged', {}).get(o.game, []) and (name == 'hair' or name[:4] == 'held'): import straps; p, n, t, u, of, moved = straps.forged(c, uv, weld)
        elif name.rsplit('_', 1)[0] in own['remaster'].get('forged', {}).get(o.game, []) and stiff_ and thing_.any():      # (iron driven through him keeps its edges)
            A_, B_ = shape(c[~thing_], uv[~thing_], few), straps.forged(c[thing_], uv[thing_], weld); k = len(A_[0]); p, n, t, u, of, moved = (np.concatenate(q) for q in ((A_[0], B_[0]), (A_[1], B_[1]), (A_[2], B_[2] + k), (A_[3], B_[3]), (np.flatnonzero(~thing_)[A_[4]], np.flatnonzero(thing_)[B_[4]]), (A_[5], B_[5])))
        elif name in own['remaster'].get('turned', []) and not look: p, n, t, u, of, moved = turned(c, uv, o.steps + 1)
        elif stiff_ and thing_.any():                                     # (a case or a box at his belt: a thing, not cloth)
            A_, B_ = shape(c[~thing_], uv[~thing_], few), rounded(c[thing_], uv[thing_], o.steps, 1., .15, 'thing', points=200); k = len(A_[0]); p, n, t, u, of, moved = (np.concatenate(q) for q in ((A_[0], B_[0]), (A_[1], B_[1]), (A_[2], B_[2] + k), (A_[3], B_[3]), (np.flatnonzero(~thing_)[A_[4]], np.flatnonzero(thing_)[B_[4]]), (A_[5], B_[5])))
        elif split_.any() and not split_.all():                           # (the wraps round an ankle, sewn to the hem of the trouser leg over them: a limb, not part of the cloth)
            A_, B_ = shape(c[~split_], uv[~split_], few), shape(c[split_], uv[split_], few, 'skin'); k = len(A_[0]); p, n, t, u, of, moved = (np.concatenate(q) for q in ((A_[0], B_[0]), (A_[1], B_[1]), (A_[2], B_[2] + k), (A_[3], B_[3]), (np.flatnonzero(~split_)[A_[4]], np.flatnonzero(split_)[B_[4]]), (A_[5], B_[5])))
        elif sleeve.any() and not sleeve.all():                           # (a wide sleeve over a bare arm: cloth with a hem, the arm a body)
            A_, B_ = shape(c[~sleeve], uv[~sleeve], few), rounded(c[sleeve], uv[sleeve], o.steps, .9, .6, 'cloth', points=own['remaster'].get('sleeve points', 0)); k = len(A_[0]); p, n, t, u, of, moved = (np.concatenate(q) for q in ((A_[0], B_[0]), (A_[1], B_[1]), (A_[2], B_[2] + k), (A_[3], B_[3]), (np.flatnonzero(~sleeve)[A_[4]], np.flatnonzero(sleeve)[B_[4]]), (A_[5], B_[5])))
        elif crisp.any() and own['remaster'].get('crisp whole'): p, n, t, u, of, moved = shape(c, uv, max(ribbon.values()), 'thing')
        elif name.rsplit('_', 1)[0] in own['remaster'].get('rims', {}).get(o.game, []): p, n, t, u, of, moved = shape(c, uv, few, 'cloth')      # (a guard over the arm, in one piece with it: its rim, where it folds back into its lining, stays an edge)
        else: p, n, t, u, of, moved = shape(c, uv, few)
        if name in own['remaster'].get('true pattern', []):               # (a patterned hem: rounded outwards and inwards only, or its pattern would run in waves)
            b_ = broad(n, t, 4); p = p + moved - b_ * (moved * b_).sum(1, keepdims=True); moved = b_ * (moved * b_).sum(1, keepdims=True)
        if name in ('sword', 'scabbard') and own['remaster'].get('sheathed'):      # (a blade that is seen going into its scabbard has room in it)
            q = own['remaster']['sheathed'][name]; f = step(p[:, 0], 0, 6)[:, None] if name == 'sword' else 1.; mid = np.array([0, *(p[:, 1:].max(0) + p[:, 1:].min(0)) / 2]) if name == 'scabbard' else np.zeros(3); p = p + ((p - mid) * [1, *q] + mid - p) * f
        if name == 'head' and own['remaster'].get('hair over', {}).get(o.game):      # (skin that only shows through a gap between his locks: hair)
            x_, lo_, hi_, z_ = own['remaster']['hair over'][o.game]; k_ = ink[of]; m_ = p[t].mean(1); q = np.isin(k_, ['skin', 'hair', 'eyes']) & (m_[:, 0] < x_) & (m_[:, 1] > lo_) & (m_[:, 1] < hi_) & (np.abs(m_[:, 2]) > z_); h_ = np.flatnonzero((k_ == 'hair') & (m_[:, 0] < -4)); u = u.copy(); print(f'  part {i}: {q.sum()} bits of skin under the hair') if look == 1 else None
            if q.any(): u[q] = u[h_[len(h_) // 2]].mean(0)
        if name == 'head' and own['remaster'].get('ears'):                # (ears that lie under his hair, and stay there)
            lo_, hi_, x_, z_, f = own['remaster']['ears']; skin = np.zeros(len(p)); np.maximum.at(skin, t.ravel(), np.repeat(np.isin(ink, ['skin'])[of], 3).astype(float)); q = skin * step(p[:, 1], lo_ - 4, lo_) * (1 - step(p[:, 1], hi_, hi_ + 4)) * (1 - step(p[:, 0], x_ - 4, x_)); out_ = np.maximum(np.abs(p[:, 2]) - z_, 0); p[:, 2] -= np.sign(p[:, 2]) * out_ * (1 - f) * q
        under_ = own['remaster'].get('under', {}).get(o.game, {}).get(name)
        if under_:                                                        # (a strap that the games run inside the clothes behind: it stays there. Its ink, from where back it goes in, over how much, by how much)
            on = np.zeros(len(p)); np.maximum.at(on, t.ravel(), np.repeat(np.isin(inks(c, uv, page), under_[0])[of], 3).astype(float)); p[:, 0] += on * step(-p[:, 0], under_[1], under_[1] + under_[2]) * under_[3]
        slack = own['remaster'].get('no fuller', {}).get(name.rsplit('_', 1)[0])
        if slack:                                                         # (what is worn under something else: rounded inwards only, not to come through it)
            v = np.zeros(len(p)); np.maximum.at(v, t.ravel(), np.repeat(np.isin(inks(c, uv, page), slack)[of], 3).astype(float)); b_ = broad(n, t, 4); b_ = b_ if ((b_ * (p - p.mean(0))).sum(1) > 0).mean() > .5 else -b_
            p = p - b_ * (v * (np.maximum(-(moved * b_).sum(1), 0) + .4))[:, None]
        if name == 'head' and own['remaster'].get('fringe'):              # the fringe stays before the forehead, both being rounder now
            ink_ = np.isin(ink, ['skin', 'lips', 'eyes'])[of]; loc = connected(weld(c)[1])[of]; sk = np.unique(t[ink_]); sk = sk[p[sk, 0] > 0]; hairs = np.unique(t[~ink_ & (loc != np.bincount(loc[ink_]).argmax())]); hairs = hairs[(p[hairs, 0] > 0) & (p[hairs, 1] > 6)]
            far, k = nearest(p[hairs], p[sk], 30); out_ = norm(p[hairs] * [1, 0, 1]); gap = ((p[hairs] - p[sk][k]) * out_).sum(1); more = np.zeros(len(p)); more[hairs] = np.where(far < 7, np.maximum(own['remaster']['fringe'] - gap, 0), 0)
            for _ in range(6): more = np.maximum(more, fine_mean(more, t))
            print(f'  part {i}: fringe forward by up to {more.max():.1f}') if look == 1 else None; p = p + norm(p * [1, 0, 1]) * more[:, None]
        slim = own['remaster'].get('slimmer', {}).get(o.game, {}).get(name[:-2])
        if slim:                                                          # the belly of a forearm, not its ends: they meet the elbow and the hand
            f = (1 - (1 - slim) * step(-p[:, 1], -2, 16) * (1 - step(-p[:, 1], 36, 50)))[:, None]; mid = np.array([0, 0, 1.5 * np.sign(J[B[bone]][2])]); p[:] = np.where([True, False, True], mid + (p - mid) * f, p)
        wide = own['remaster'].get('fuller', {}).get(o.game, {}).get(name)
        if wide: p[:, 2] += wide * p[:, 2] * step(p[:, 1], -40, -18) * (p[:, 2] * J[B[bone]][2] > 0)      # (a trouser top behind a tear)
        for y, tall, x_, z_, *way in own['remaster'].get('drawn in', {}).get(o.game, {}).get(name.rsplit('_', 1)[0], []):      # (at this height, upright, over so much: drawn in, or out, by so much ahead and across; 1 or -1 after that: only its front or its back)
            y = y - J[B[bone]][1]; q = np.exp(-((p[:, 1] - y) / tall) ** 2); near = p[np.abs(p[:, 1] - y) < 6]; mid = (near.min(0) + near.max(0)) / 2 if name[:4] in ('thig', 'shin') else np.zeros(3); q = q * (step(way[0] * (p[:, 0] - mid[0]), -4, 12) if way else 1); p[:, 0] += x_ * q * (p[:, 0] - mid[0]); p[:, 2] += z_ * q * (p[:, 2] - mid[2])
        if (form_ := own['remaster'].get('arm form', {}).get(o.game, {}).get(name)):      # (a bare arm of even, natural girth: rows of height, half its depth, half its width, where its middle is; the side to the body mostly stays near the shoulder, it meets the chest there)
            rows_ = np.array(sorted(form_['rows']), float); y_ = p[:, 1]; cx_, cz_ = (np.interp(y_, rows_[:, 0], rows_[:, k]) for k in (3, 4)); side_ = np.sign(J[B[bone]][2]); dx, dz = p[:, 0] - cx_, (p[:, 2] - cz_) * side_; r_ = np.maximum(np.hypot(dx, dz), 1e-6); ax_, az_ = (np.interp(y_, rows_[:, 0], rows_[:, k]) for k in (1, 2))
            want = 1 / np.maximum(np.hypot(dx / r_ / np.maximum(ax_, .1), dz / r_ / np.maximum(az_, .1)), 1e-6); w_ = (form_['body'] + (form_['much'] - form_['body']) * np.maximum(step(dz / r_, -.6, .2), step(-y_, 18, 32))) * step(y_, form_['ends'] - 8, form_['ends'] + 8); push = (want - r_) * w_
            for _ in range(6): push = fine_mean(push, t)
            p = p.copy(); p[:, 0] += dx / r_ * push; p[:, 2] += dz / r_ * push * side_; n2 = normals(p, t); n = n2 * np.sign((n2 * n).sum(1, keepdims=True) + 1e-9); print(f'  {name}: girth changed by {push.min():.1f} to {push.max():.1f}')
        if name == 'head' and own['remaster'].get('tuck'):                # where the fringe goes in under the hair of the crown it goes in further: rounder now, it would show an open edge
            cp, ct = weld(c, .6); e, k = np.unique(np.sort(np.concatenate([ct[:, [0, 1]], ct[:, [1, 2]], ct[:, [2, 0]]]), 1), axis=0, return_counts=True); e = e[(k == 1) & (cp[e][:, :, 1].min(1) > 12.5) & (~bool(own['remaster'].get('fringe')) | (cp[e][:, :, 0].min(1) < 11) | (cp[e][:, :, 1].max(1) > 25))]; flat = p + moved; d = np.full(len(p), 99.); under = ~np.isin(ct[of], np.unique(e)).any(1)
            for a_, b_ in cp[e]: x = np.clip(((flat - a_) @ (b_ - a_)) / max((b_ - a_) @ (b_ - a_), 1e-6), 0, 1); d = np.minimum(d, np.linalg.norm(flat - a_ - x[:, None] * (b_ - a_), axis=1))
            rim = np.flatnonzero(d < .05); crown = np.unique(t[under]); crown = crown[d[crown] > .05]
            if len(rim) and len(crown):
                far, k = nearest(p[rim], p[crown], 30); up_ = p[rim] - [0, 5, 0]; high = np.linalg.norm(up_, axis=1) - np.linalg.norm(p[crown][k] - [0, 5, 0], axis=1); down = np.where(far < 16, np.maximum(high + own['remaster']['tuck'], 0), 0); w_ = (1 - step(d, 0, 7)) * down[nearest(p, p[rim], 30)[1]]; high_ = np.zeros(len(p)) if not SPIKES[0] else np.exp(-(nearest(flat, cp[points_of(cp, ct, 135) & (np.linalg.norm(cp - [0, 8, 0], axis=1) > 24)], 40)[0] / 14) ** 2); w_ = w_ * (1 - high_); out_ = norm(p - [0, 5, 0]); on = (1 - high_[:, None]) * (np.array([0, 1, 0]) - out_ * out_[:, 1:2]); p = p - out_ * w_[:, None] + on * (4.5 * (1 - step(d, 0, 8)) * (far < 16)[nearest(p, p[rim], 30)[1]])[:, None]          # (and a little up under it)
        real = n
        raw_ = n; n = n if kind == 'thing' or relief else broad(n, t, 60 if name == 'head' else 25)
        if name == 'head' and own['remaster'].get('face form'):           # nose, cheek and jaw each in their own light and shade, as in the games (a face with strong features)
            times_, much_ = own['remaster']['face form']; skin = np.zeros(len(p)); np.maximum.at(skin, t.ravel(), np.repeat(np.isin(ink, ['skin', 'lips', 'eyes'])[of], 3).astype(float)); w_ = (much_ * skin * step(p[:, 0], 0, 5))[:, None]; n = norm(n * (1 - w_) + broad(raw_, t, times_) * w_)
        if name == 'head' and own['remaster'].get('clear face'):          # a face is lit as it is drawn: no shadow across it, but for one under the nose and one under the jaw
            skin = np.zeros(len(p)); np.maximum.at(skin, t.ravel(), np.repeat(np.isin(ink, ['skin', 'lips', 'eyes'])[of], 3).astype(float)); front = skin * step(p[:, 0], 0, 5) * step(p[:, 1], CHIN[0], CHIN[1]) * step(real[:, 1], *((-.97, -.8) if CALM[0] else (-.8, -.45)))
            tip = (np.abs(p[:, 2]) < 2.5) & (p[:, 1] > 1) & (p[:, 1] < 10); tip = np.flatnonzero(tip & (skin > 0) if (tip & (skin > 0)).any() else tip); tip = p[tip[p[tip, 0].argmax()]]; print(f'  part {i}: nose at {tip.round(1)}') if look == 1 else None
            clean = norm(np.stack([np.maximum(n[:, 0], .2) + .5, np.full(len(n), .32), n[:, 2] * .8], 1)); w_ = (front * own['remaster']['clear face'])[:, None]; n = norm(n * (1 - w_) + clean * w_)
            w_ = (.8 * np.exp(-(((p - tip + [1, .7, 0]) / [3, .8, .8]) ** 2).sum(1)) * skin)[:, None]; n = norm(n * (1 - w_) + np.array([.3, -.9, 0]) * w_)
        if name == 'hips' and not skinny and not own['remaster'].get('hakama', {'seat': 0}).get('seat', 1): q = ramp(-p[:, 1], 2, 24) * (np.abs(p[:, 2]) > 0) * ((p[:, 0] < 22) | knee & (np.abs(p[:, 2]) > 18)) * (.6 if knee else 1); p[:, 0] *= 1 - .09 * q; p[:, 2] *= 1 - .09 * q          # (under the tops of the legs, not over them)
        if name[:5] == 'thigh' and (top_ := own['remaster'].get('leg tops', {}).get(o.game)):      # (a leg that slopes in under a belt: no dome over it. From how far below the hip joint, and how much inside the original)
            g_ = np.stack(np.meshgrid(np.arange(13), np.arange(13)), -1).reshape(-1, 2) / 12; g_ = g_[g_.sum(1) <= 1]; dots = (c[:, None, 0] + g_[None, :, :1] * (c[:, None, 1] - c[:, None, 0]) + g_[None, :, 1:] * (c[:, None, 2] - c[:, None, 0])).reshape(-1, 3)
            f0 = norm(np.cross(c[:, 1] - c[:, 0], c[:, 2] - c[:, 0])); f0 = np.repeat(f0 * np.sign(((c.mean(1) - c.reshape(-1, 3).mean(0)) * f0).sum(1, keepdims=True) + 1e-9), len(g_), 0); d, k = nearest(p, dots, 30); out_ = ((p - dots[k]) * f0[k]).sum(1) + top_[2]
            w_ = np.where(d < 29, step(p[:, 1], top_[0], top_[1]), 0); push = (f0[k] * (np.maximum(out_, 0) * w_)[:, None])
            for _ in range(4): push = np.stack([fine_mean(push[:, x], t) for x in range(3)], 1)
            p = p - push; n2 = normals(p, t); n2 = n2 * np.sign((n2 * n).sum(1, keepdims=True) + 1e-9); w_ = np.clip(np.linalg.norm(push, axis=1) / 2, 0, 1)[:, None]; n = norm(n * (1 - w_) + n2 * w_); print(f'  {name}: its top let in by up to {np.linalg.norm(push, axis=1).max():.1f}')
        if kind == 'cloth' and i not in worn and name.rsplit('_', 1)[0] not in own['remaster'].get('whole', {}).get(o.game, []):      # where it is torn its lining lies further in, not to look out past the tear
            f0 = norm(np.cross(c[:, 1] - c[:, 0], c[:, 2] - c[:, 0])); tuck = np.zeros(len(p)); mid = p[t]
            for g in np.unique(page):
                if g not in sheets: sheets[g] = np.asarray(Image.open(glob.glob(f'{o.parts}/tex_{g:X}_pal*_8.png')[0]))
                for k in np.flatnonzero(page == g):
                    m = cover(sheets[g].shape, uv[k][None])
                    if not m.any() or (sheets[g][m] == 0).mean() < .02: continue
                    A, E1, E2 = c[k, 0], c[k, 1] - c[k, 0], c[k, 2] - c[k, 0]; d = mid - A; far = d @ f0[k]; G2 = np.linalg.inv(np.array([[E1 @ E1, E1 @ E2], [E1 @ E2, E2 @ E2]])); ab = np.stack([d @ E1, d @ E2], -1) @ G2
                    x = uv[k, 0] + ab[..., :1] * (uv[k, 1] - uv[k, 0]) + ab[..., 1:] * (uv[k, 2] - uv[k, 0]); inside = (ab > -.02).all(-1) & (ab.sum(-1) < 1.02) & (np.abs(far) < 14)
                    xi = np.clip(x[..., 0].astype(int), 0, sheets[g].shape[1] - 1); yi = np.clip(x[..., 1].astype(int), 0, sheets[g].shape[0] - 1); tuck[t[(inside & (sheets[g][yi, xi] == 0)).any(1) & (f0[of] @ f0[k] < -.3)]] = 1
            for _ in range(2): tuck = np.maximum(tuck, fine_mean(tuck, t))
            p = p + n * (3.5 * tuck)[:, None]
        if str(i) in own['remaster'].get('let in', {}).get(o.game, {}):  # a layer that came through the one over it: of these inks, between these angles and heights, by how much
            x = own['remaster']['let in'][o.game][str(i)]; mine = np.isin(inks(None, u, page[of]), x['of']); w_ = np.zeros(len(p)); w_[np.unique(t[mine])] = 1; a_ = np.degrees(np.arctan2(p[:, 2], p[:, 0])); q = x['angles']; h_ = x['heights']
            w_ *= step(a_, q[0], q[1]) * (1 - step(a_, q[2], q[3])) * step(p[:, 1], h_[0], h_[1]) * (1 - step(p[:, 1], h_[2], h_[3])); p = p * (1 - np.array([1, 0, 1]) * (w_ * x['by'])[:, None]); print(f'  {name}: {int((w_ > .5).sum())} points let in')
        if str(i) in own['remaster'].get('lining', {}).get(o.game, {}):  # a coat's lining, of these numbers of the palette: further in, not to come through the coat
            lo_, hi_, by_ = own['remaster']['lining'][o.game][str(i)]; mid_ = u.mean(1).astype(int); k_ = np.zeros(len(t), int)
            for g in np.unique(page): S_ = np.asarray(Image.open(glob.glob(f'{o.parts}/tex_{g:X}_pal*_8.png')[0])); m = page[of] == g; k_[m] = S_[mid_[m, 1].clip(0, S_.shape[0] - 1), mid_[m, 0].clip(0, S_.shape[1] - 1)]
            m = (k_ >= lo_) & (k_ <= hi_); w_ = np.zeros(len(p)); c_ = np.zeros(len(p)); np.add.at(w_, t.ravel(), np.repeat(m, 3).astype(float)); np.add.at(c_, t.ravel(), 1.); w_ /= np.maximum(c_, 1); w_ = np.where(w_ > .99, 1, 0.); p = p + n * (by_ * w_)[:, None]; print(f'  {name}: {int(w_.sum())} points of lining further in')
        if str(i) in own['remaster'].get('clothe', {}).get(o.game, {}):  # more of a garment than the games painted (straps.py)
            x = own['remaster']['clothe'][o.game][str(i)]; c_, uv_, page_ = read(x['from']); p, n, u, page_of = straps.clothed(x, p, n, t, u, page[of], np.isin(inks(None, u, page[of]), ['skin']), (c_, uv_, page_), J[B[bone]]); page = np.concatenate([page, page_of]); of = len(page) - len(page_of) + np.arange(len(page_of)); uv = np.concatenate([uv, u])
        if str(i) in own['remaster'].get('sculpt', {}).get(o.game, {}):  # seams and fingers pressed into it (straps.py)
            x = own['remaster']['sculpt'][o.game]; p, n, t, u, of = straps.sculpt([{**(x[q['like']][0] if 'like' in q else {}), **q} for q in x[str(i)]], p, n, t, u, page, of, None, name)
        if os.environ.get('REMASTER_DUMP'): np.savez(f"{os.environ['REMASTER_DUMP']}/{o.game.replace(':', '_')}_{i}_{name}.npz", p=p, n=n, t=t, u=u, page=page[of])      # (to trace straps on: straps.py)
        for g in np.unique(page): uvs.setdefault(int(g), []).append(uv[page == g])
        if str(i) in hard:                                                # straps, buckles and chains as things of their own (straps.py)
            g_ = [{**(hard[x['like']][0] if 'like' in x else {}), **x} for x in hard[str(i)]]; q = straps.build(g_, p, n, t, u, page[of], gear_page, lambda g: np.asarray(Image.open(glob.glob(f'{o.parts}/tex_{g:X}_pal*_8.png')[0])), name)
            if q: gear.append((q[0] + (J[B[bone]] if B.get(bone, 99) < 15 else moved_at.get(bone, 0)), *q[1:], bone, look))
            bare = [x for x in g_ if x.get('erase')]
            for g in np.unique(page) if bare else []: erase.setdefault(int(g), []).append((uv[page == g], bare[0]['erase']))
        if not isinstance(bone, str) and (G.get('moved turn', []) + [0] * 10)[8 if bone == 17 else bone - 20]: A_ = np.array(G['moved turn'][8 if bone == 17 else bone - 20]); p, n = p @ A_, n @ A_          # (as it hangs when they stand)
        p = p + (J[B[bone]] if B.get(bone, 99) < 15 else moved_at.get(bone, 0))
        if name in ('hips', 'hair') and own_cloth:                        # which of its cloths each triangle is
            mid, ink = uv.mean(1).astype(int), np.zeros(len(uv), int)
            for g in np.unique(page):
                sheet = np.asarray(Image.open(glob.glob(f'{o.parts}/tex_{g:X}_pal*_8.png')[0])); m = page == g; ink[m] = sheet[mid[m, 1].clip(0, sheet.shape[0] - 1), mid[m, 0].clip(0, sheet.shape[1] - 1)]
            what = np.array([next((r[2] for r in RAMPS if r[0] <= x <= r[1]), '') for x in ink]); at_c = c.mean(1); whole = connected(weld(c)[1]); label = np.full(len(c), '', object)
            for x in own_cloth:
                if x.get('part', 'hips') != (name if name == 'hips' else i) or x.get('hip', i) != i: continue
                m = np.isin(what, x['of']) if 'of' in x else np.isin(whole, whole[what == x['with']]) if 'with' in x else whole == np.bincount(whole).argmax() if x.get('biggest') else np.ones(len(c), bool); lo_, hi_ = x.get('ahead', [-999, 999]); label[m & (at_c[:, 0] > lo_) & (at_c[:, 0] < hi_) & (label == '')] = x['name']
            pieces_of[len(made)] = label[of]
        if kind == 'cloth' and i not in worn:                             # the lining a little further in, but for its rim: it would come through
            q = (p - [-4, 0, 22 * np.sign(J[B[bone]][2])]) * [1, 0, 1]; inner = step(-(norm(q) * n).sum(1), .1, .5); k = np.round(p * 20).astype(int); _, w = np.unique(k, axis=0, return_inverse=True); w = w.ravel()
            rim = np.zeros(w.max() + 1); np.maximum.at(rim, w, inner); low = np.ones(w.max() + 1); np.minimum.at(low, w, inner); edge = p[(rim[w] > .6) & (low[w] < .2)]; far = np.array([np.sqrt(((edge - x) ** 2).sum(1).min()) if len(edge) else 9. for x in p]); p = p + n * (3.2 * inner * step(far, 0, 9))[:, None]
            if not knee: plain[len(made)] = .5 * (inner > .5) if name[:5] == 'thigh' else .5 * step(p[:, 1] - J[B[bone]][1], -60, -45)          # (no lines on what a tear lets see: the lining and the tops of the trouser legs)
        if name.rsplit('_', 1)[0] in own['remaster'].get('whole', {}).get(o.game, []): u = whole_cloth(u, page[of], lambda g: np.asarray(Image.open(glob.glob(f'{o.parts}/tex_{g:X}_pal*_8.png')[0])))
        if name == 'hips': of_hips = of
        if name[:4] == 'shin': of_shin[name[-1]] = of
        back_.append(moved); made.append((p, n, t, u, page[of], bone, look, i in G.get('both sides', [])))
    if gear: GEAR = 0x270E; Image.fromarray(gear_page.P).save(f'{o.parts}/tex_{GEAR:X}_pal000_8.png'); uvs[GEAR] = [x[3] for x in gear] + [np.array([[[x - 3, y], [x + 3, y], [x + 3, y + h]], [[x - 3, y], [x + 3, y + h], [x - 3, y + h]]], float) for x, y, h in gear_page.patches.values()]
    tubes, whole_leg, hk = {}, None, own['remaster'].get('hakama')
    if hk:                                                                # hips, thighs and shins that are one garment: made one (hakama.py)
        import hakama
        sheet_ = lambda g: np.asarray(Image.open(glob.glob(f'{o.parts}/tex_{g:X}_pal*_8.png')[0])); three = {}; at_ = {m[5]: i for i, m in enumerate(made)}; hip = G['bones']['0'][-1]
        for side in 'lr':
            c, uv, page = read(hip); q = np.isin(inks(c, uv, page), hk['of']) & (c[..., 1].mean(1) < hk['top']) & bool(hk.get('seat', 1)); got = [(c[q] + J[0], uv[q], page[q])]
            for b in (f'thigh_{side}', f'shin_{side}'): c, uv, page = read(G['bones'][str(B[b])][-1]); w_ = connected(weld(c)[1]); q = (w_ == np.bincount(w_).argmax()) & ~np.isin(inks(c, uv, page), hk.get('not', ['skin'])); got.append((c[q] + J[B[b]], uv[q], page[q]))
            three[side] = got
        whole_leg = hakama.Hakama(three, {b: J[B[b]] for b in ('thigh_l', 'shin_l', 'thigh_r', 'shin_r')}, sheet_, pal.sum(1), {k: v for k, v in hk.items() if k not in ('of', 'over')}); PAGE = 0x270F; Image.fromarray(whole_leg.numbers_).save(f'{o.parts}/tex_{PAGE:X}_pal000_8.png'); uvs[PAGE] = []
        names_ = {**B, 'knee_l': 28, 'knee_r': 29}
        for k_, side in enumerate('lr'):
            p, n, t, u, W, inside = whole_leg.leg(k_, names_); i = at_[f'thigh_{side}']; made[i] = (p, n, t, u, np.full(len(t), PAGE), f'thigh_{side}', 0, False); tubes[i] = W; plain[i] = .5 * inside
            i = at_[f'shin_{side}']; m = made[i]; c, uv, page = read(G['bones'][str(B[f'shin_{side}'])][-1]); w_ = connected(weld(c)[1]); k = ((w_ != np.bincount(w_).argmax()) | np.isin(inks(c, uv, page), hk.get('not', ['skin'])))[of_shin[side]]; made[i] = (*m[:2], m[2][k], m[3][k], m[4][k], *m[5:]); plain.pop(i, None)
        if hk.get('seat', 1):                                             # (0: the seat is hidden under a coat and stays as it is)
            i = at_['hips']; m = made[i]; mine = np.isin(inks(None, m[3], m[4]), hk['of']); seat = np.unique(m[2][mine]); n_ = m[1].copy(); one_ = np.zeros(len(n_))      # where a leg goes into the seat both are lit as one, and no line is drawn
            for side in 'lr':
                j = at_[f'thigh_{side}']; a = made[j]; out_ = np.flatnonzero((~whole_leg.inside) & (a[0][:, 1] > J[9][1] - 45)); d, k = nearest(m[0][seat], a[0][out_], 16); d2, k2 = nearest(a[0][out_], m[0][seat], 16)
                w_ = .5 * (1 - step(d, 2, 15)) * ((m[1][seat] * a[1][out_][k]).sum(1) > .2); n_[seat] = norm(n_[seat] * (1 - w_)[:, None] + a[1][out_][k] * w_[:, None]); w_ = .5 * (1 - step(d2, 2, 15)) * ((a[1][out_] * m[1][seat][k2]).sum(1) > .2)
                n2 = a[1].copy(); n2[out_] = norm(n2[out_] * (1 - w_)[:, None] + m[1][seat][k2] * w_[:, None]); made[j] = (a[0], n2, *a[2:]); plain[j] = np.maximum(plain[j], .5 * step(a[0][:, 1], J[9][1] - 48, J[9][1] - 36) * ~whole_leg.inside)
            p_ = m[0].copy(); lo_, hi_, f_, far_ = hk.get('tuck', [-46, -14, .34, 24]); q = p_[seat]      # (between the legs the cloth lies flat and a little back, no pouch: the game's own seat ends in a rounded lobe)
            w_ = (1 - step(q[:, 1], lo_, hi_)) * (1 - step(np.abs(q[:, 2]), far_ * .45, far_)); x0 = hk.get('ax', -5); p_[seat, 0] = x0 + (q[:, 0] - x0) * (1 - f_ * w_); w2 = np.minimum(w_ * 1.3, 1) * (np.abs(n_[seat, 0]) > .2); flat_ = np.stack([np.sign(n_[seat, 0]), 0 * w2 + .05, n_[seat, 2] * .25], 1); n_[seat] = norm(n_[seat] * (1 - w2)[:, None] + norm(flat_) * w2[:, None])
            if hk.get('drop'):                                            # (from the hips the cloth falls straight on to the legs, behind and ahead: no round seat with a dent under it)
                hi_, lo_, much_ = hk['drop'][o.game] if isinstance(hk['drop'], dict) else hk['drop']; legs_ = np.concatenate([made[at_[f'thigh_{x}']][0][~whole_leg.inside] for x in 'lr']); far_ = np.zeros(len(seat)); x0 = hk.get('ax', -5); body_ = p_[seat]
                for way in (-1, 1):
                    side_ = way * (body_[:, 0] - x0) > 0; at1 = legs_[(np.abs(legs_[:, 1] - lo_) < 4) & (way * (legs_[:, 0] - x0) > 0)]; at0 = body_[side_ & (np.abs(body_[:, 1] - hi_) < 4)]
                    if not len(at0) or not len(at1): continue
                    top_, low_ = (np.array([(way * (a_[:, 0] - x0) * np.exp(-((a_[:, 2] - z_) / 4) ** 2)).max() for z_ in body_[:, 2]]) for a_ in (at0, at1)); f_ = np.clip((hi_ - body_[:, 1]) / (hi_ - lo_), 0, 1); line = top_ * (1 - f_) + low_ * f_ - 4 * step(f_, .4, .8)      # (and in under them at last)
                    want = np.where(side_ & (body_[:, 1] < hi_), np.maximum(line * much_ - way * (body_[:, 0] - x0), 0), 0) * step(np.abs(n_[seat, 0]), .15, .5) * (1 - step(np.abs(body_[:, 2]), 26, 36)); far_ += way * want
                push = np.zeros(len(p_)); push[seat] = far_
                for _ in range(6): push = np.where(np.isin(np.arange(len(p_)), seat), fine_mean(push, m[2][mine]), 0)
                p_[:, 0] += push; new_ = normals(p_, m[2]); new_ = new_ * np.sign((new_ * n_).sum(1, keepdims=True) + 1e-9); f_ = np.clip(np.abs(push) / 2, 0, 1)[:, None]; n_ = norm(n_ * (1 - f_) + new_ * f_); print(f'  seat: let down straight, out by up to {np.abs(push).max():.1f}')
            print(f'  seat: y {q[:, 1].min():.0f} to {q[:, 1].max():.0f}, x {q[:, 0].min():.0f} to {q[:, 0].max():.0f}, tucked by up to {np.abs(p_[seat, 0] - q[:, 0]).max():.1f}')
            one_[seat] = .5; made[i] = (p_, n_, *m[2:]); plain[i] = one_
    pages = sorted(uvs); pics = []; boxes = {}
    for g in pages:
        if whole_leg and g == PAGE:
            T, A = whole_leg.picture({q: x[0] for q, x in zip(pages, pics)}, {q: x[1] for q, x in zip(pages, pics)}, boxes, o.scale); boxes[g] = (np.zeros(2), np.array([T.shape[1], T.shape[0]]) / o.scale); pics.append((T, A)); print(f'  hakama: {T.shape[1]} x {T.shape[0]}'); continue
        img = np.asarray(Image.open(glob.glob(f'{o.parts}/tex_{g:X}_pal*_8.png')[0])); C, M, solid, box = atlas(img if g not in erase else straps.erased(img, [(cover(img.shape, a_), [r[:2] for r in RAMPS if r[2] in b_]) for a_, b_ in erase[g]]), pal, uvs[g], o.scale); boxes[g] = box; T = np.concatenate([C, solid[..., None] * 255], -1).clip(0, 255).astype('u1')
        m = M[:M.shape[0] // 2 * 2, :M.shape[1] // 2 * 2]; m = (m[::2, ::2] + m[1::2, ::2] + m[::2, 1::2] + m[1::2, 1::2]) / 4; A = np.zeros(m.shape[:2] + (16,), 'u1')
        for r, (_, _, name) in enumerate(RAMPS):
            if name: A[..., AREAS.index(name)] = (m[..., r] * 255 + .5).astype('u1') if not own_ramps else np.maximum(A[..., AREAS.index(name)], (m[..., r] * 255 + .5).astype('u1'))
        pics.append((T, A)); print(f'  page {g}: {T.shape[1]} x {T.shape[0]}')
    for x in pals[1:]: pics += [(np.concatenate([(lambda q: np.concatenate([q[0], q[2][..., None] * 255], -1))(atlas(np.asarray(Image.open(glob.glob(f'{o.parts}/tex_{g:X}_pal*_8.png')[0])), x, uvs[g], o.scale))]).clip(0, 255).astype('u1'), None) for g in pages]
    VT = np.dtype([('p', '<f4', 3), ('n', '<f4', 3), ('uv', '<f4', 2), ('b', 'u1', 4), ('w', 'u1', 4)]); V, I, secs, loose = [], [], [], []; nv = ni = 0; recipes = {x['name']: x for x in own['remaster'].get('strict', {}).get(o.game, []) + own['remaster']['cloth'] + own['remaster'].get('only', {}).get(o.game, [])}
    def put(p, n, uv, W, t, tex, flags, cloth=None, one=0., bone=None):
        nonlocal nv, ni
        if 49 <= (flags >> 8 & 255) < 64 and bone not in (None, 'hips', 'chest'): flags |= B[bone] + 1 << 24          # (an arm or a foot that grows: shapes of its own)
        v = np.zeros(len(p), VT); v['p'] = p / UNIT; v['n'] = norm(n) * (1 - .7 * np.reshape(one, (-1, 1))); v['uv'] = uv; k = np.argsort(-W, 1)[:, :4]; w = np.take_along_axis(W, k, 1); w = np.floor(255 * w / w.sum(1, keepdims=True)).astype(int); w[:, 0] += 255 - w.sum(1); v['b'], v['w'] = k, w
        if cloth in recipes: loose.append((recipes[cloth], ni, t.size))
        V.append(v); I.append(t.ravel() + nv); secs.append((tex, flags, ni, t.size)); nv += len(p); ni += t.size
    for i, what in pieces_of.items():                                     # where a cloth is sewn to the rest of its part
        for x in own['remaster'].get('strict', {}).get(o.game, []):
            if x['name'] not in what or x['name'] == 'bow': continue
            key = np.round(made[i][0] * 20).astype(int); a_ = np.unique(key[made[i][2][what == x['name']].ravel()], axis=0); b_ = np.unique(key[made[i][2][what == ''].ravel()], axis=0)
            if len(b_): both_ = np.array(sorted(set(map(tuple, a_)) & set(map(tuple, b_))), float).reshape(-1, 3) / 20; recipes[x['name']] = {**recipes[x['name']], 'seam': both_[::3]}
    for x in own['remaster'].get('strict', {}).get(o.game, []):           # a skirt that lies a little inside the trousers, rounder now, is let out over them (as it hangs is as near as it may ever come)
        if not x.get('clear'): continue
        legs = [(q, *nets.shape(m[0], m[2], m[0][:, 1].min(), m[0][:, 1].max())) for m in made if str(m[5])[:5] == 'thigh' for q in [(m[0][:, 1].min(), m[0][:, 1].max())]]
        for i, what in pieces_of.items():
            if x['name'] not in what: continue
            on = np.unique(made[i][2][what == x['name']]); p = made[i][0]; push = np.zeros(len(p)); out = norm(p * [1, 0, 1])
            for _ in range(12):
                for (lo_, hi_), cx, cz, r in legs:
                    d = p + out * push[:, None] - [cx, 0, cz]; j = np.clip((d[:, 1] - lo_) / (hi_ - lo_) * len(r) - .5, 0, len(r) - 1.001); k = np.arctan2(d[:, 2], d[:, 0]) / (2 * np.pi) * r.shape[1] % r.shape[1]; a_, b_ = j.astype(int), k.astype(int); u_, v_ = j - a_, k - b_; b2 = (b_ + 1) % r.shape[1]
                    R_ = (r[a_, b_ % r.shape[1]] * (1 - v_) + r[a_, b2] * v_) * (1 - u_) + (r[a_ + 1, b_ % r.shape[1]] * (1 - v_) + r[a_ + 1, b2] * v_) * u_; far = np.hypot(d[:, 0], d[:, 2]) - R_
                    m = (d[:, 1] > lo_) & (d[:, 1] < min(hi_, -2)) & (far < x['clear']); push[m] += np.minimum(x['clear'] - far[m], 4)
            push = np.minimum(push, x.get('at most', 99)); want = push.copy()
            for _ in range(10): push = np.maximum(want, fine_mean(push, made[i][2]) * .97)
            print(f"  {x['name']}: let out by up to {push[on].max():.1f}"); at_ = np.zeros(len(p), bool); at_[on] = True; p[at_] += (out * (push * step(-p[:, 1], -6, 6))[:, None])[at_]
    GARMENT[:] = [[(a_, b_) for a_, b_, n in RAMPS if n in own['remaster'].get(x, [])] for x in ('one with skin', 'one garment')]
    N, mark, by = join(made, lambda g: np.asarray(Image.open(glob.glob(f'{o.parts}/tex_{g:X}_pal*_8.png')[0])), knee, skinny)
    for i, x in plain.items(): mark[i] = np.maximum(mark[i], x)
    if hk and hk.get('own light'):                                        # (trouser legs under a flap: lit by themselves; lit as one with the flap's underside they had a dark patch in its shape)
        for i in tubes: N[i] = norm(made[i][1])
    for i, m in enumerate(made):                                          # a jaw is not the throat behind it: its line shows (from under the chin up to the ear; a head without a throat: all of it)
        if m[5] != 'head': continue
        if not own['remaster'].get('throat', 1): mark[i] = mark[i] * 0; continue
        q = m[0] - J[5]; bare_ = np.isin(inks(None, m[3], m[4]), ['skin', 'lips']); f = np.unique(m[2][bare_]); f = f[q[f, 0] > q[f, 0].max() - 12]; f = f[(by[i][f] > 4) & (q[f, 1] > own['remaster'].get('chin above', -99))]; low = q[f, 1].min(); f = f[q[f, 1] < low + 1.5]; at = q[f, 0].mean()
        neck = 1 - step(q[:, 1] - low - .85 * (at - q[:, 0]), -2.5, -.5); skin = np.zeros(len(q)); skin[np.unique(m[2][bare_])] = 1; mark[i] = np.maximum(mark[i], .28 * skin) * neck; print(f'  head {m[6]}: chin at {at:.1f} {low:.1f}') if m[6] == 1 else None
    case = next((m[0] for m in made if m[5] == 'scabbard'), None); hangs = next((x for i, x in G['carried'].get('scabbard', {}).items() if int(i) in G['bones']['0']), None)
    press = own['remaster'].get('scabbard', {}).get(o.game, 0); hangs = hangs if press else None
    if case is not None and hangs:                                        # his clothes, rounder now, don't close over the scabbard at his hip: near it they are as they were
        case = case @ np.array([hangs[1], hangs[2], np.cross(hangs[1], hangs[2]) / max(np.linalg.norm(hangs[1]), 1e-9)]) + hangs[0] + J[0]
        for i, m in enumerate(made):
            if m[5] in ('hips', 'thigh_l', 'thigh_r', 'chest'): near = nearest(m[0], case, 24)[0]; m[0][:] += back_[i] * (1 - step(near, 9, 18))[:, None] - m[1] * (press * (1 - step(near, 8, 24)) * (m[5] != 'chest'))[:, None]
    for at_i, ((p, _, t, u, page, bone, look, both), n, one, d) in enumerate(zip(made, N, mark, by)):
        W = weights(p, bone, J, B, knee, skinny) if at_i not in tubes else tubes[at_i]
        stays = own['remaster'].get('rigid', {}).get(o.game, {}); stays = stays.get(str(bone), stays.get(str(bone).rsplit('_', 1)[0]))
        if stays: on = np.zeros(len(p), bool); on[t[np.isin(inks(None, u, page), stays)]] = True; W = W.copy(); W[on] = 0; W[on, B[bone]] = 1          # (a guard of metal, a wide sleeve: it turns with its own part, whatever the joint under it does)
        for a_, b_ in G.get('chains', []):                                # hair in several pieces bends where they meet
            if bone == slot(b_) and both: q_ = norm(moved_at[slot(b_)] - moved_at[slot(a_)]); p -= q_ * (.8 * (np.abs((p - moved_at[slot(b_)]) @ q_) < 2.5))[:, None]      # (and flat ones overlap a little: no crack between them)
            if bone in (slot(a_), slot(b_)): f = ramp((p - moved_at[slot(b_)]) @ norm(moved_at[slot(b_)] - moved_at[slot(a_)]), -7, 7); f = f if bone == slot(b_) else f * (f > 0); W = W * (1 - f)[:, None] if bone == slot(a_) else W * f[:, None]; W[:, slot(b_ if bone == slot(a_) else a_)] += f if bone == slot(a_) else 1 - f
        for x in own_cloth if at_i in pieces_of else []:                  # a short skirt goes some of the way with the thigh under it, the more the lower: over the lap when she kneels
            if 'follow' not in x or not (pieces_of[at_i] == x['name']).any(): continue
            on = np.zeros(len(p), bool); on[t[pieces_of[at_i] == x['name']]] = True; ahead, behind, top, low = x['follow']; f = on * step(-p[:, 1], -top, -low) * (behind + (ahead - behind) * step(p[:, 0], 4, 20)); left = step(p[:, 2], -14, 14); W = W * (1 - f)[:, None]; W[:, B['thigh_l']] += f * left; W[:, B['thigh_r']] += f * (1 - left)
        cloth = None if skinny or knee and str(bone)[:5] == 'thigh' else CLOTH.get(str(bone).rsplit('_', 1)[0])
        if at_i in tubes: cloth = 'hakama'
        if case is not None and hangs and bone[:5] == 'thigh' if isinstance(bone, str) else False: f = (1 - step(nearest(p, case, 30)[0], 15, 30))[:, None]; W = W * (1 - f); W[:, B[bone]] += f[:, 0]          # (and turn as the game turns them)
        if bone == 'head' and own['remaster'].get('throat', 1): f = (1 - step(d, 1, 13)) * (1 - step(p[:, 1] - J[5][1], -5.5, 8.5)); W[:, B['chest']] = f; W[:, B['head']] = 1 - f          # (the throat stays on the chest when he turns his head; not where the head has none: that would be the jaw)
        if at_i in pieces_of:                                             # each cloth of it by itself
            for g in np.unique(page):
                for name in dict.fromkeys(pieces_of[at_i]):
                    s = (page == g) & (pieces_of[at_i] == name)
                    if not s.any(): continue
                    (lo, hi), tt, uu = boxes[g], t[s], u[s]; key = np.c_[tt.ravel(), np.round(uu.reshape(-1, 2) * 64)].astype(int); _, first, back = np.unique(key, axis=0, return_index=True, return_inverse=True); v = tt.ravel()[first]
                    put(p[v], n[v], (uu.reshape(-1, 2)[first] - lo) / (hi - lo), W[v], back.reshape(-1, 3), pages.index(g), (33 if both or name else 97) | look << 8, name or None, one[v])
            continue
        inner_ = own['remaster'].get('leg inside'); leg = np.isin(inks(None, u, page), inner_ if isinstance(inner_, list) else ['skin']) if str(bone)[:4] == 'shin' and inner_ else np.zeros(len(t), bool); leg = leg & (p[t][..., 1].mean(1) - J[B.get(bone, 0)][1] < own['remaster'].get('leg below', 999)) if leg.any() else leg      # (a bare leg in wide trousers doesn't swing with them)
        if tubes and str(bone)[:4] == 'shin': leg[:] = True
        for g, bare_ in [(g, x) for g in np.unique(page) for x in np.unique(leg[page == g])]:      # (a point has one place in the texture: as many points as it has places)
            s = (page == g) & (leg == bare_); (lo, hi), tt, uu = boxes[g], t[s], u[s]; key = np.c_[tt.ravel(), np.round(uu.reshape(-1, 2) * 64)].astype(int); _, first, back = np.unique(key, axis=0, return_index=True, return_inverse=True); v = tt.ravel()[first]
            put(p[v], n[v], (uu.reshape(-1, 2)[first] - lo) / (hi - lo), W[v], back.reshape(-1, 3), pages.index(g), (33 if both else 97) | 16 * (not isinstance(bone, str) and bone - 20 in own['remaster'].get('head hair', [])) | look << 8, 'sash' if bone == 'hips' else f'hair {bone - 19}' if not isinstance(bone, str) else 'top' if bone == 'chest' and both else None if bare_ else cloth, one[v], bone)
    for p, n, t, u, bone, look in gear:                                   # (they go with what they are on)
        W = weights(p, bone, J, B, knee, skinny); (lo, hi) = boxes[GEAR]
        for a_, b_ in G.get('chains', []):
            if bone in (slot(a_), slot(b_)): f = ramp((p - moved_at[slot(b_)]) @ norm(moved_at[slot(b_)] - moved_at[slot(a_)]), -7, 7); W = W * (1 - f)[:, None] if bone == slot(a_) else W * f[:, None]; W[:, slot(b_ if bone == slot(a_) else a_)] += f if bone == slot(a_) else 1 - f
        key = np.c_[t.ravel(), np.round(u.reshape(-1, 2) * 64)].astype(int); _, first, back = np.unique(key, axis=0, return_index=True, return_inverse=True); v = t.ravel()[first]; put(p[v], n[v], (u.reshape(-1, 2)[first] - lo) / (hi - lo), W[v], back.reshape(-1, 3), pages.index(GEAR), 97 | look << 8, bone=bone)
    V, I = np.concatenate(V), np.concatenate(I).astype('<u4'); net = nets.make(V, I, loose, UNIT)
    shapes = []                                                           # the body the strict cloths keep out of
    if own_cloth:
        KIND = {'thigh': 1, 'shin': 1, 'hips': 2, 'chest': 8, 'upperarm': 4, 'forearm': 4, 'head': 16}
        for at_i, m in enumerate(made):
            name = str(m[5]).rsplit('_', 1)[0] if str(m[5]) != 'head' else 'head'
            if name not in KIND or name == 'head' and m[6] != 1 or 49 < m[6] < 64: continue
            t_ = m[2] if name != 'hips' or at_i not in pieces_of else m[2][np.isin(pieces_of[at_i], ['', *[x['name'] for x in own_cloth if x.get('body')]])]
            if not len(t_): continue                                      # (a shin that is all trouser leg)
            over = np.ones(len(t_), bool) if at_i not in tubes else m[0][t_][:, :, 1].mean(1) > J[B['shin_l']][1]          # (one tube for the leg: above the knee it is the thigh, below it the shin)
            for t_, bone_ in ((t_[over], m[5]), (t_[~over], str(m[5]).replace('thigh', 'shin'))):
                if len(t_): y = m[0][np.unique(t_)][:, 1]; x, z, r = nets.shape(m[0], t_, y.min(), y.max()); shapes.append((B[bone_], KIND[name], x, z, y.min(), y.max(), r))
        for side in 'lr':
            q = J[B[f'hand_{side}']]; shapes.append((B[f'hand_{side}'], 4, q[0], q[2], q[1] - 18, q[1] + 4, np.full((24, 32), 9.)))
        print(f'  {len(shapes)} body parts for the cloth to keep out of')
    joined = []                                                           # (neighbouring runs of one kind are drawn as one)
    for tex, fl, a_, n in secs:
        if joined and joined[-1][0] == tex and joined[-1][1] == fl and joined[-1][2] + joined[-1][3] == a_: joined[-1][3] += n
        else: joined.append([tex, fl, a_, n])
    where = {**ch['palette'], **G.get('palette', {})}; used = {}
    for a_, b_, n in RAMPS:
        if n: used[n] = (min(a_, used.get(n, (a_,))[0]), max(b_, used.get(n, (0, b_))[1]))
    lohi = [used[x] if x in used else (int(where[x][0], 16), int(where[x][1], 16)) if x else (1, 0) for x in AREAS]
    # (the picture is right as it is when the palette is the one it was made with)
    home = lambda pal: [np.full(3, 128 / 255) if x == 'hair' and lo == hi else pal[lo:hi + 1].mean(0) / 255 if x else np.ones(3) for x, (lo, hi) in zip(AREAS, lohi)]; sets = b''.join(np.array([q[k] for k in (0, 1) for q in lohi], 'u1').tobytes() + np.array(home(x), '<f4').tobytes() for x in pals)
    with open(o.out, 'wb') as f:
        f.write(b'HNM7' + struct.pack('<I', len(parts)) + b''.join(struct.pack('<12sIBBBB', g.encode(), r, b, q, l, 2 if r in second else 1) for g, r, b, q, l in parts) + struct.pack('<I', len(props)) + b''.join(struct.pack('<12sIB3x', g.encode(), r, b) + m.astype('<f4').tobytes() for g, r, b, m in props))
        f.write(np.zeros((8, 3), '<f4').tobytes() + struct.pack('<I', len(pals)) + sets + (np.array([*J, *[{**moved_at, **({28: J[10], 29: J[13]} if tubes else {})}.get(k, np.zeros(3)) for k in range(15, 30)]]) / UNIT).astype('<f4').tobytes()); f.write(struct.pack('<5I', len(V), len(I), len(joined), len(pics), len(pals)) + V.tobytes() + I.tobytes() + b''.join(struct.pack('<IIiI', a_, n, t, fl) for t, fl, a_, n in joined) + b''.join(struct.pack('<2I', t.shape[1], t.shape[0]) + t.tobytes() for t, _ in pics))
        ms = [(i, m) for i, (_, m) in enumerate(pics) if m is not None]; f.write(struct.pack('<I', len(ms)) + b''.join(struct.pack('<3I', i, m.shape[1], m.shape[0]) + b''.join(m[..., c:c + 4].tobytes() for c in (0, 4, 8, 12)) for i, m in ms)); nets.write(f, net, own['remaster']['bodies'], mh.BONES, UNIT, shapes)
        f.write(b'RAMP' + b''.join(np.clip(x[:256], 0, 255).astype('u1').tobytes() for x in pals))      # (the colours it was made with, one by one: for other choices of colours)
        if tubes: f.write(b'BETW' + struct.pack('<I', 2) + b''.join(struct.pack('<4Bf', *x, 0, .5) for x in ((28, 9, 10), (29, 12, 13))))      # (half way at the knees)
        metal = own['remaster'].get('metal', []); metal = metal.get(o.game, metal.get(o.game.split(':')[0], [])) if isinstance(metal, dict) else metal
        if metal: f.write(b'METL' + struct.pack('<I', sum(1 << AREAS.index(x) for x in metal)))      # (inks that shine as metal does)
        for tag, x in ((b'LEAT', 'leather'), (b'SILK', 'silk')):          # (and as polished leather, as silk)
            x = own['remaster'].get(x, {}).get(o.game, [])
            if x: f.write(tag + struct.pack('<I', sum(1 << AREAS.index(y) for y in x)))
    print(f'{os.path.normpath(o.out)}: {len(V)} vertices, {len(I) // 3} triangles, {os.path.getsize(o.out) / 1e6:.1f} MB')


if __name__ == '__main__': main()
