"""Shapes for models made by code (make_haohmaru.py): solids as distance functions, turned into meshes; cutting and colouring
them along smooth lines; brush strokes that lie on a surface; tapered locks. Points are (n, 3) arrays in game units."""
import numpy as np


# ---- solids: a function of points, below 0 inside -----------------------------------------------------------------
def smin(a, b, k):
    k = np.maximum(k, 1e-6); h = np.clip(.5 + .5 * (b - a) / k, 0, 1); return b + (a - b) * h - k * h * (1 - h)


def smax(a, b, k): return -smin(-a, -b, k)


def ball(p, c, r, turn=None):
    q = p - np.asarray(c, float)
    if turn is not None: q = q @ np.asarray(turn, float).T
    r = np.asarray(r, float) * np.ones(3); a = np.linalg.norm(q / r, axis=1); b = np.linalg.norm(q / r ** 2, axis=1); return a * (a - 1) / np.maximum(b, 1e-9)


def limb(p, pts, r, k=0.):
    """Through points, as thick as r at each (flat ends rounded)"""
    d = None
    for a, b, ra, rb in zip(pts[:-1], pts[1:], r[:-1], r[1:]):
        a, b = np.asarray(a, float), np.asarray(b, float); u = b - a; t = np.clip((p - a) @ u / max(u @ u, 1e-9), 0, 1)
        x = np.linalg.norm(p - a - t[:, None] * u, axis=1) - (ra + (rb - ra) * t); d = x if d is None else smin(d, x, k) if k else np.minimum(d, x)
    return d


def curve(xs, ys, x):
    """Smooth through a table (monotone cubic)"""
    xs, ys = np.asarray(xs, float), np.asarray(ys, float); o = np.argsort(xs); xs, ys = xs[o], ys[o]; h = np.diff(xs); s = np.diff(ys) / h
    m = np.r_[s[0], np.where(s[1:] * s[:-1] > 0, 2 * s[1:] * s[:-1] / np.where(np.abs(s[1:] + s[:-1]) < 1e-9, 1, s[1:] + s[:-1]), 0), s[-1]]
    x = np.clip(x, xs[0], xs[-1]); i = np.clip(np.searchsorted(xs, x, 'right') - 1, 0, len(h) - 1); t = (x - xs[i]) / h[i]
    return (2 * t ** 3 - 3 * t ** 2 + 1) * ys[i] + (t ** 3 - 2 * t ** 2 + t) * h[i] * m[i] + (3 * t ** 2 - 2 * t ** 3) * ys[i + 1] + (t ** 3 - t ** 2) * h[i] * m[i + 1]


def loft(p, rows, cz=0., n=2.4):
    """Cross-sections [height, half width, front, back] stacked up; n: 2 round, more: squarer"""
    r = np.array(rows, float); y = p[:, 1]; w, f, b = (curve(r[:, 0], r[:, k], y) for k in (1, 2, 3)); cx, ax = (f + b) / 2, np.maximum((f - b) / 2, .3); w = np.maximum(w, .3)
    u = (np.abs((p[:, 0] - cx) / ax) ** n + np.abs((p[:, 2] - cz) / w) ** n) ** (1 / n); d = (u - 1) * np.minimum(ax, w)
    return np.maximum(d, np.maximum(y - r[:, 0].max(), r[:, 0].min() - y))


# ---- meshes ---------------------------------------------------------------------------------------------------------
class Mesh:
    """p, n: places and normals; t: triangles; b: how much lighter (+) or darker each place is drawn"""
    def __init__(s, p, n, t, b=None): s.p, s.n, s.t = np.asarray(p, float), np.asarray(n, float), np.asarray(t, int).reshape(-1, 3); s.b = np.zeros(len(s.p)) if b is None else b * np.ones(len(s.p))
    def tidy(s):
        u, i = np.unique(s.t, return_inverse=True); return Mesh(s.p[u], s.n[u], i.reshape(-1, 3), s.b[u])
    def mirrored(s): f = np.array([1, 1, -1.]); return Mesh(s.p * f, s.n * f, s.t[:, ::-1], s.b)
    def __add__(s, o): return Mesh(np.r_[s.p, o.p], np.r_[s.n, o.n], np.r_[s.t, o.t + len(s.p)], np.r_[s.b, o.b])


def norm(v): return v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-9)


def slope(f, p, e=.15):
    g = np.stack([f(p + d) - f(p - d) for d in np.eye(3) * e], 1) / (2 * e); return g


def solid(f, lo, hi, step, soft=2):
    """The surface of a solid (surface nets, then drawn onto it)"""
    ax = [np.arange(a, b + step, step) for a, b in zip(lo, hi)]; G = np.stack(np.meshgrid(*ax, indexing='ij'), -1); S = G.shape[:3]
    F = np.concatenate([f(q) for q in np.array_split(G.reshape(-1, 3), max(1, G.size // 600000))]).reshape(S); s = F < 0
    c = np.zeros(tuple(k - 1 for k in S), int)
    for i in (0, 1):
        for j in (0, 1):
            for k in (0, 1): c += s[i:S[0] - 1 + i, j:S[1] - 1 + j, k:S[2] - 1 + k]
    on = (c > 0) & (c < 8); idx = np.full(on.shape, -1); idx[on] = np.arange(on.sum()); p = G[:-1, :-1, :-1][on] + step / 2; T = []
    for a in range(3):
        u, v = (a + 1) % 3, (a + 2) % 3; A = np.moveaxis(s, (a, u, v), (0, 1, 2)); I = np.moveaxis(idx, (a, u, v), (0, 1, 2)); x = A[:-1, 1:-1, 1:-1] != A[1:, 1:-1, 1:-1]
        i, j, k = np.nonzero(x); q = np.stack([I[i, j, k], I[i, j + 1, k], I[i, j + 1, k + 1], I[i, j, k + 1]], 1); back = ~A[i, j + 1, k + 1]; q[back] = q[back][:, ::-1]; T += [q[:, [0, 1, 2]], q[:, [0, 2, 3]]]
    T = np.concatenate(T); T = T[(T >= 0).all(1)]
    e = np.unique(np.sort(np.concatenate([T[:, [0, 1]], T[:, [1, 2]], T[:, [2, 0]]]), 1), axis=0)
    for z in range(8):
        if z < soft + 3 and z:
            m = np.zeros_like(p); k = np.zeros(len(p)); np.add.at(m, e[:, 0], p[e[:, 1]]); np.add.at(m, e[:, 1], p[e[:, 0]]); np.add.at(k, e.ravel(), 1); p += .5 * (m / k[:, None] - p)
        g = slope(f, p); d = f(p); p -= np.clip(d / np.maximum((g * g).sum(1), .05), -step, step)[:, None] * g
    return Mesh(p, norm(slope(f, p, .3)), T)


def facing(m):
    """Triangles the way round their normals say"""
    t = m.t; c = np.cross(m.p[t[:, 1]] - m.p[t[:, 0]], m.p[t[:, 2]] - m.p[t[:, 0]]); w = (c * m.n[t].sum(1)).sum(1) < 0; m.t = t.copy(); m.t[w] = t[w][:, ::-1]; return m


def cut(m, v):
    """In two along v = 0: (where v > 0, the rest)"""
    v = np.where(np.abs(v) < 1e-6, 1e-6, v); s = v > 0; t = m.t; k = s[t].sum(1); P, N, B = [m.p], [m.n], [m.b]; new = {}; at = [len(m.p)]; out = [[], []]
    def mid(a, b):
        key = (min(a, b), max(a, b))
        if key not in new:
            f = v[a] / (v[a] - v[b]); P.append((m.p[a] + f * (m.p[b] - m.p[a]))[None]); N.append(norm(m.n[a] + f * (m.n[b] - m.n[a]))[None]); B.append(np.array([m.b[a] + f * (m.b[b] - m.b[a])])); new[key] = at[0]; at[0] += 1
        return new[key]
    for x in t[(k > 0) & (k < 3)]:
        one = s[x].sum() == 1; i = int(np.flatnonzero(s[x] == one)[0]); a, b, c = x[i], x[(i + 1) % 3], x[(i + 2) % 3]; ab, ac = mid(a, b), mid(a, c)
        out[0 if one else 1].append((a, ab, ac)); out[1 if one else 0] += [(ab, b, c), (ab, c, ac)]
    p, n, b = np.concatenate(P), np.concatenate(N), np.concatenate(B)
    return tuple(Mesh(p, n, np.concatenate([t[k == q], np.array(o, int).reshape(-1, 3)]), b).tidy() for q, o in ((3, out[0]), (0, out[1])))


def normals(p, t):
    c = np.cross(p[t[:, 1]] - p[t[:, 0]], p[t[:, 2]] - p[t[:, 0]]); n = np.zeros_like(p); [np.add.at(n, t[:, k], c) for k in range(3)]; return norm(n)


def sheet(f, us, vs, round_=False, out=None):
    """A net over f(u, v) -> places. round_: the last column meets the first; out: a function of places, the way out"""
    U, V = np.meshgrid(us, vs, indexing='ij'); p = f(U.ravel(), V.ravel()); a, b = len(us), len(vs); I = np.arange(a * b).reshape(a, b)
    if round_: I = np.r_[I, I[:1]]
    q = np.stack([I[:-1, :-1], I[1:, :-1], I[1:, 1:], I[:-1, 1:]], -1).reshape(-1, 4); t = np.concatenate([q[:, :3], q[:, [0, 2, 3]]]); n = normals(p, t)
    if out is not None:
        if (n * out(p)).sum() < 0: t = t[:, ::-1]; n = -n
    return Mesh(p, n, t)


# ---- the brush ------------------------------------------------------------------------------------------------------
def onto(f, p, steps=30, way=None):
    """Points brought to the surface of f, along `way` if given"""
    p = np.array(p, float)
    if way is not None:
        way = norm(np.asarray(way, float))
        q = p.copy()
        for _ in range(60): q -= way * np.clip(f(q), -3, 3)[:, None] * .8
        off = np.abs(f(q)) > .3                                         # (it passes the shape by there: the nearest place instead)
        if off.any(): q[off] = onto(f, p[off])
        return q
    for _ in range(steps): g = slope(f, p); p -= np.clip(f(p) / np.maximum((g * g).sum(1), .05), -2, 2)[:, None] * g
    return p


def spline(pts, n):
    q = np.asarray(pts, float); d = np.r_[0, np.cumsum(np.linalg.norm(np.diff(q, axis=0), axis=1))]; x = np.linspace(0, d[-1], n); return np.stack([curve(d, q[:, k], x) if len(q) > 2 else np.interp(x, d, q[:, k]) for k in range(q.shape[1])], 1)


def stroke(f, pts, wide, way=None, lift=.22, taper=(.35, .5), n=None, lean=0.):
    """A brush stroke on f through pts: `wide` at its fullest, drawn out to a point at both ends (taper: how much of its length)"""
    pts = np.asarray(pts, float); long = np.linalg.norm(np.diff(pts, axis=0), axis=1).sum(); n = n or int(np.clip(long / .8, 6, 60)); q = onto(f, spline(pts, n), way=way); s = np.linspace(0, 1, n)
    w = wide * np.minimum(np.clip(s / max(taper[0], 1e-6), 0, 1) ** .7, np.clip((1 - s) / max(taper[1], 1e-6), 0, 1) ** .8) / 2; nn = norm(slope(f, q, .3)); along = norm(np.gradient(q, axis=0)); side = norm(np.cross(nn, along))
    L, R = q + side * (w * (1 + lean))[:, None], q - side * (w * (1 - lean))[:, None]; p = np.stack([L, q, R], 1).reshape(-1, 3); p = onto(f, p, 6); m = norm(slope(f, p, .3)); p += m * lift; I = np.arange(3 * n).reshape(n, 3); T = []
    for k in (0, 1): a, b, c, d = I[:-1, k], I[1:, k], I[1:, k + 1], I[:-1, k + 1]; T += [np.stack([a, b, c], 1), np.stack([a, c, d], 1)]
    return facing(Mesh(p, m, np.concatenate(T)))


def patch(f, outline, way=None, lift=.15, n=6):
    """A flat shape on f, given by its outline (star-shaped about its middle)"""
    q = np.asarray(outline, float); c = q.mean(0); r = np.linspace(0, 1, n + 1)[1:]; p = np.concatenate([[c]] + [c + (q - c) * k for k in r]); p = onto(f, p, way=way); m = norm(slope(f, p, .3)); p += m * lift; k = len(q); T = [(0, 1 + i, 1 + (i + 1) % k) for i in range(k)]
    for a in range(n - 1):
        for i in range(k): x, y = 1 + a * k + i, 1 + a * k + (i + 1) % k; T += [(x, x + k, y + k), (x, y + k, y)]
    return facing(Mesh(p, m, T))


def lock(pts, wide, thick, face=(0, 0, 1), n=14, root=.35, tip=1., rise=.12):
    """A lock of hair along pts: flat like a blade, pointed at its end; face: the way its flat side looks"""
    q = spline(pts, n); s = np.linspace(0, 1, n); al = norm(np.gradient(q, axis=0)); face = np.asarray(face, float) * np.ones((n, 3)); side = norm(np.cross(al, face)); up = norm(np.cross(side, al))
    w = wide / 2 * (root + (1 - root) * np.clip(s / max(rise, 1e-3), 0, 1) ** .6) * np.clip(1 - s ** (1.6 * tip), 0, 1) ** .85; h = thick / 2 * np.clip(1 - s ** 2, 0, 1)
    ring = [(1, 0), (.35, .9), (-.35, .9), (-1, 0), (-.35, -.9), (.35, -.9)]; p = np.stack([q + side * (a * w)[:, None] + up * (b * h)[:, None] for a, b in ring], 1).reshape(-1, 3); k = len(ring); I = np.arange(n * k).reshape(n, k); J = np.roll(I, -1, 1)
    T = np.concatenate([np.stack([I[:-1], J[:-1], J[1:]], -1).reshape(-1, 3), np.stack([I[:-1], J[1:], I[1:]], -1).reshape(-1, 3)]); o = np.repeat(q, k, 0); m = Mesh(p, norm(p - o + 1e-6 * np.tile(up, (1, k)).reshape(-1, 3)), T); return facing(m)


def wobble(x, seed, octaves=3):
    """Smooth noise between -1 and 1 along x"""
    r = np.random.default_rng(seed); o = 0; a = 1.
    for k in range(octaves): v = r.uniform(-1, 1, 4096); i = np.floor(x * 2 ** k).astype(int); t = x * 2 ** k - i; t = t * t * (3 - 2 * t); o = o + a * (v[i % 4096] * (1 - t) + v[(i + 1) % 4096] * t); a *= .5
    return o / 1.75


def teeth(x, seed, sharp=2.2):
    """Torn edge: points hanging down (0 to 1) of uneven width and length along x (about one per unit)"""
    r = np.random.default_rng(seed); at = np.cumsum(r.uniform(.45, 1.6, 4000)); at -= at[2000]; h = r.uniform(.25, 1, 4000); i = np.clip(np.searchsorted(at, x) - 1, 0, 3998); t = (x - at[i]) / (at[i + 1] - at[i]); k = .25 + .5 * r.uniform(0, 1, 4000)[i]
    return h[i] * np.where(t < k, t / k, (1 - t) / (1 - k)) ** (1 / sharp * 2)
