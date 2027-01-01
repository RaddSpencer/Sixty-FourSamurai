"""The legs of a hakama, each made one from the game's two parts (thigh, shin): a single tube from the hip, where its round top
turns in the seat as the game's own does, to the hem, with the game's own painting laid round it without a break: the stripes go
on from the seat's and over the knee. At the knee it goes by a bone of its own, turned half as far (models3d.h, Model::Between).
(Made one with the seat too, it folded into itself at the hip when a leg goes far back, and the hip caved in.)"""
import numpy as np

PAD = 6                                                                   # texels of the way round that the picture has twice
def step(x, a, b): t = np.clip((x - a) / (b - a), 0, 1); return t * t * (3 - 2 * t)


def blur(a, s, axis, wrap):
    """Evened out over s places"""
    if s <= 0: return a
    r = int(3 * s + 1); k = np.exp(-.5 * (np.arange(-r, r + 1) / s) ** 2); k /= k.sum(); out = np.zeros_like(a, dtype=float); n = a.shape[axis]; at = np.arange(n)
    for d, w in zip(range(-r, r + 1), k): out += w * np.take(a, (at + d) % n if wrap else np.clip(at + d, 0, n - 1), axis)
    return out


def lay(c, uv, page, axis, rows, ways):
    """What of these triangles is outermost, seen from an upright line: at each height and way round -> place in the texture, page, how far out"""
    D = np.stack([np.cos(ways), 0 * ways, np.sin(ways)], 1); far = np.full((len(rows), len(ways)), -1., 'f4'); U = np.zeros((*far.shape, 2), 'f4'); G = np.full(far.shape, -1, int)
    for k in range(len(c)):
        A, E1, E2 = c[k, 0], c[k, 1] - c[k, 0], c[k, 2] - c[k, 0]; N = np.cross(E1, E2); q = np.flatnonzero((rows >= c[k, :, 1].min() - 1e-6) & (rows <= c[k, :, 1].max() + 1e-6)); dn = D @ N
        if not len(q) or N @ N < 1e-9: continue
        w = np.flatnonzero(np.abs(dn) > 1e-7); O = np.stack([np.full(len(q), axis[0]), rows[q], np.full(len(q), axis[1])], 1); t = ((A - O) @ N)[:, None] / dn[w][None]; X = O[:, None] + D[w][None] * t[..., None] - A
        M = np.linalg.inv(np.array([[E1 @ E1, E1 @ E2], [E1 @ E2, E2 @ E2]])); ab = np.stack([X @ E1, X @ E2], -1) @ M; f = far[np.ix_(q, w)]; ok = (t > 0) & (ab > -1e-4).all(-1) & (ab.sum(-1) < 1 + 1e-4) & (t > f); y, x = np.nonzero(ok)
        far[q[y], w[x]] = t[ok]; G[q[y], w[x]] = page[k]; U[q[y], w[x]] = uv[k, 0] + ab[ok] @ np.array([uv[k, 1] - uv[k, 0], uv[k, 2] - uv[k, 0]])
    return U, G, far


def sew(a, b, most, stiff=.35):
    """How far round b must be moved at each place for its stripes to go on where a's stop (both: how light, round one height)"""
    n = len(a); a, b = (x - blur(x, n / 22, 0, True) for x in (a, b)); a, b = a / max(a.std(), 1e-6), b / max(b.std(), 1e-6); S = np.arange(-most, most + 1); cost = np.stack([np.abs(a - np.roll(b, -s)) for s in S], 1) + .012 * np.abs(S) / max(most, 1) * 10
    best = np.zeros_like(cost); back = np.zeros(cost.shape, int); best[0] = cost[0]
    for i in range(1, n):
        o = np.stack([np.concatenate([np.full(max(-d, 0), 1e9), best[i - 1][max(d, 0):len(S) + min(d, 0)], np.full(max(d, 0), 1e9)]) + stiff * abs(d) for d in (-1, 0, 1)]); k = o.argmin(0); best[i] = cost[i] + o[k, np.arange(len(S))]; back[i] = k - 1
    s = np.zeros(n, int); s[-1] = best[-1].argmin()
    for i in range(n - 1, 0, -1): s[i - 1] = s[i] + back[i, s[i]]
    s = S[s].astype(float); e = np.linspace(0, 1, n); s = s - (s[-1] - s[0]) * (e - .5) * (np.abs(e - .5) * 2) ** 8; return blur(s, n / 180, 0, True)


class Hakama:
    def __init__(self, parts, joints, sheet, light, x):
        """parts: for each side ('l', 'r') [(triangles, uv, page) of hips, thigh, shin], upright, in place, cloth of the leg only; sheet(page) -> palette
        numbers; light: how light each number is; x: settings (top, crotch, ways, rows, scale of the picture ...)"""
        self.x = x = {'top': 9, 'ways': 96, 'rows': 62, 'ax': -5, 'even': [2.2, 2.5], 'around': 256, 'fade': 45, 'lining': 60, **x}; self.k = 6; self.legs = []
        z = x.get('az', abs(joints['thigh_l'][2])); low = min(p[2][0][..., 1].min() for p in parts.values()); self.high = int(np.ceil(x['top'] - low)) + 1; self.J = joints; n = x['around']; self.wide = n + 2 * PAD
        fine = x['top'] - (np.arange(self.high * self.k) + .5) / self.k; way = ((np.arange(self.wide * self.k) + .5) / self.k - PAD) / n * 2 * np.pi; radius, hems = [], []
        for side, three in parts.items():
            s = 1 if side == 'l' else -1; got = [lay(c * [1, 1, s], uv, page, (x['ax'], z), fine, way) for c, uv, page in three[:3]]      # (the right leg as if it were the left)
            hips, thigh, shin = (g[2] for g in got); r = np.maximum(thigh, shin); hem = np.array([fine[np.flatnonzero(shin[:, i] > 0)].min() for i in range(shin.shape[1])]); m = slice(PAD * self.k, -PAD * self.k)
            # where one part takes over from the next: a smooth line round the leg
            def line(up_, down_, lo, hi):
                f = np.array([next((fine[j] for j in range(len(fine)) if fine[j] < hi and down_[j, i] > up_[j, i]), lo) for i in range(up_.shape[1])]); f = np.clip(f, lo, hi)[m]; f = blur(f, len(f) / 40, 0, True); return np.concatenate([f[-PAD * self.k:], f, f[:PAD * self.k]])
            a = line(hips, thigh, -60, -8); b = line(thigh, shin, joints['shin_l'][1] - 25, joints['shin_l'][1] + 22) + (lambda f, k: k + (f - k) * step(np.cos(way), -.2, .6))(*x.get('knee', [0, 0]))      # (knee: so much higher ahead, and behind: not through a sign painted there)
            Y = fine[:, None]; which = np.where(Y > a, 0, np.where(Y > b, 1, 2)); U, G = np.zeros((*r.shape, 2), 'f4'), np.full(r.shape, -1, int)
            for j, (u, g, _) in enumerate(got): q = (which == j) & (g >= 0); U[q], G[q] = u[q], g[q]
            for j in (1, 0, 2): u, g, _ = got[j]; q = (G < 0) & (g >= 0) & ((j != 0) | (Y > -30)); U[q], G[q] = u[q], g[q]
            self.fill(U, G); num = self.numbers(U, G, sheet); L = light[num].astype(float)
            # the stripes below each line are moved to go on from those above it, less and less further down; and the tone with them
            shift, gain = np.zeros(r.shape), np.ones(r.shape); rng = np.arange(r.shape[1]); say = []
            for at in (a, b):
                j = np.clip(np.round((x['top'] - at) * self.k).astype(int), 8 * self.k, len(fine) - 8 * self.k); up_, dn = (np.mean([L[j - d, rng] for d in range(8, 26, 3)], 0), np.mean([L[j + d, rng] for d in range(8, 26, 3)], 0))
                most = int(x.get('most', .028) * n * self.k); s_ = sew(up_[m][::4], dn[m][::4], most // 4); say.append(np.abs(s_).max() * 4 / self.k); s_ = np.interp(np.arange(n * self.k), np.arange(0, n * self.k, 4), s_ * 4); s_ = np.concatenate([s_[-PAD * self.k:], s_, s_[:PAD * self.k]]); below = at[None] - Y; f = (below > 0) * (1 - step(below, 0, x['fade'])); f = np.where(below <= 0, at is a, f); shift += f * s_[None]
                g_ = blur(up_[m], n * self.k / 30, 0, True) / np.maximum(blur(dn[m], n * self.k / 30, 0, True), 1); g_ = np.clip(g_, .8, 1.25); g_ = np.concatenate([g_[-PAD * self.k:], g_, g_[:PAD * self.k]]); gain *= 1 + (g_[None] - 1) * ((below > 0) * (1 - step(below, 0, 30)))
            print(f"  hakama, {side}: stripes moved by up to {say[0]:.1f} at the hip and {say[1]:.1f} at the knee, of {n} round")
            which = np.where(Y > b, 1, 2)
            # (moved round in the parts' own pictures, each by itself: the line between them stays where it is)
            at = np.arange(r.shape[1])[None] + shift; span = n * self.k; at = (at - PAD * self.k) % span + PAD * self.k; U2, G2 = np.zeros_like(U), np.full(G.shape, -1, int); i = np.clip(np.round(at).astype(int), 0, r.shape[1] - 1); jj = np.broadcast_to(np.arange(len(fine))[:, None], r.shape); e = int(x.get('edge', 3) * self.k)
            ja, jb = (np.round((x['top'] - q) * self.k).astype(int)[None] for q in (a, b)); jj = np.where(which == 1, np.minimum(jj, jb - e), np.maximum(jj, jb + e)).clip(0, len(fine) - 1)      # (not the last of each picture: its edge shows as a line)
            for j, (u, g, _) in enumerate(got): q = (which == j) & (g[jj, i] >= 0); U2[q], G2[q] = u[jj, i][q], g[jj, i][q]
            self.fill(U2, G2); self.legs.append([side, U2, G2, gain]); radius.append(r[:, m]); hems.append(hem[m])
        r = (radius[0] + radius[1]) / 2; hem = blur((hems[0] + hems[1]) / 2, n * self.k / 60, 0, True); self.numbers_ = np.concatenate([self.numbers(U[3::6, 3::6], G[3::6, 3::6], sheet) for _, U, G, _ in self.legs], 1)
        ok = r > 0
        first = int(np.argmax(ok.mean(1) > .5))
        for j in range(first + 1, len(r)): r[j] = np.where(ok[j], r[j], r[j - 1])
        r[:first] = 0
        size = r.mean(1, keepdims=True); r = blur(blur(r, x['even'][0] / 360 * n * self.k * 2, 1, True), x['even'][1] * self.k, 0, False); r *= blur(size, self.k, 0, False) / np.maximum(r.mean(1, keepdims=True), 1e-6); r[:first] = 0; self.r, self.hem, self.fine, self.z = r, hem, fine, z; self.shape()

    def fill(self, U, G):
        for way in (1, -1):                                               # (up under the sash and down past the hem: as the next that is there)
            for j in range(len(G))[::way]:
                if 0 <= j - way < len(G): q = (G[j] < 0) & (G[j - way] >= 0); U[j][q], G[j][q] = U[j - way][q], G[j - way][q]

    def numbers(self, U, G, sheet):
        out = np.zeros(G.shape, 'u1')
        for g in np.unique(G):
            if g >= 0: s = sheet(g); q = G == g; out[q] = s[np.clip(U[q][:, 1].astype(int), 0, s.shape[0] - 1), np.clip(U[q][:, 0].astype(int), 0, s.shape[1] - 1)]
        z = out == 0
        if z.any() and not z.all(): out[z] = np.bincount(out[~z].ravel()).argmax()
        return out

    def shape(self):
        x, J = self.x, self.J; n, rows = x['ways'], x['rows']; ax, z = x['ax'], self.z; top = x['top'] - .5 - np.argmax(self.r.max(1) > 0) / self.k; turn = -145 if self.hem.min() < -160 else self.hem.min() + 35
        s = np.linspace(0, 1, rows + 1); th0 = np.arange(n + 1) / n * 2 * np.pi; hem = np.interp(th0, np.arange(len(self.hem) + 1) / len(self.hem) * 2 * np.pi, np.append(self.hem, self.hem[0])); cut = (top - turn) / (top - self.hem.mean()); v = s / cut; v = np.where(v < .16, v ** 2 / .32 + 0, v - .08) / .92      # (rows closer together over the round top)
        y = np.where(s[:, None] < cut, top - v[:, None] * (top - turn), turn + (s[:, None] - cut) / (1 - cut) * (hem[None] - turn))
        def radius(y, th):
            j = np.clip((x['top'] - y) * self.k - .5, 0, len(self.r) - 1.001); i = th / (2 * np.pi) * self.r.shape[1] % self.r.shape[1]; a, b = j.astype(int), i.astype(int) % self.r.shape[1]; u, v = j - a, i - np.floor(i); b2 = (b + 1) % self.r.shape[1]
            return (self.r[a, b] * (1 - v) + self.r[a, b2] * v) * (1 - u) + (self.r[a + 1, b] * (1 - v) + self.r[a + 1, b2] * v) * u
        th = np.repeat(th0[None], rows + 1, 0); 
        r = radius(y, th);
        P = np.stack([ax + r * np.cos(th), y, z + r * np.sin(th)], -1)
        a = (np.arange(rows)[:, None] * (n + 1) + np.arange(n)[None]).ravel(); T = np.concatenate([np.stack([a, a + 1, a + n + 1], 1), np.stack([a + 1, a + n + 2, a + n + 1], 1)]); p = P.reshape(-1, 3)
        f = np.cross(p[T[:, 1]] - p[T[:, 0]], p[T[:, 2]] - p[T[:, 0]]); mid = p[T].mean(1); out = mid - np.stack([np.full(len(mid), ax), mid[:, 1], np.full(len(mid), z)], 1)
        if (f * out).sum() < 0: T = T[:, [0, 2, 1]]; f = -f
        hid = np.zeros(len(T), bool); N = np.zeros_like(p); [np.add.at(N, T[~hid][:, k], f[~hid]) for k in range(3)]; N = N.reshape(rows + 1, n + 1, 3); N[:, 0] += N[:, -1]; N[:, -1] = N[:, 0];
        g = N.reshape(-1, 3); g[(np.abs(g).sum(1) < 1e-9)] = [0, 0, -1]; g /= np.maximum(np.linalg.norm(g, axis=1, keepdims=True), 1e-9)
        uv = np.stack([PAD + th / (2 * np.pi) * x['around'], x['top'] - y], -1).reshape(-1, 2)
        # the lining: the lower part again, a little further in, facing in, and closed above
        keep = np.flatnonzero(y.max(1) < self.hem.max() + x['lining']); q = P[keep].copy(); c = np.array([ax, 0, z]); d = (q - c) * [1, 0, 1]; l = np.linalg.norm(d, axis=-1, keepdims=True); up_ = np.linspace(1, 0, len(keep))[:, None, None]; thin = np.clip(1.6 * np.minimum((1 - up_) * 8, 1), 0, None); q = q - d / l * thin; q = q.copy(); q[0] = q[0] * [0, 1, 0] + c * [1, 0, 1] + (q[0] - c) * [.02, 0, .02]
        self.p = np.concatenate([p, q.reshape(-1, 3)]); m = len(keep); b = (np.arange(m - 1)[:, None] * (n + 1) + np.arange(n)[None]).ravel(); T2 = np.concatenate([np.stack([b, b + 1, b + n + 1], 1), np.stack([b + 1, b + n + 2, b + n + 1], 1)]) + len(p); T2 = T2[:, [0, 2, 1]] if (T[0] == [a[0], a[0] + 1, a[0] + n + 1]).all() else T2
        g2 = -N.reshape(rows + 1, n + 1, 3)[keep].reshape(-1, 3); self.n = np.concatenate([g, g2 / np.maximum(np.linalg.norm(g2, axis=1, keepdims=True), 1e-9)]); self.t = np.concatenate([T[~hid], T2]); self.uv = np.concatenate([uv, uv.reshape(rows + 1, n + 1, 2)[keep].reshape(-1, 2)]); self.inside = np.arange(len(self.p)) >= len(p)

    def leg(self, k, bones):
        """-> places, normals, triangles, uv (three a triangle, in texels of the picture), weights, which are lining"""
        s = 1 if self.legs[k][0] == 'l' else -1; side = self.legs[k][0]; p = self.p * [1, 1, s]; t = self.t if s < 0 else self.t[:, [0, 2, 1]]; hip, knee = self.J['thigh_l'][1], self.J['shin_l'][1]; y = self.p[:, 1]; W = np.zeros((len(p), 30))
        ease = lambda y, a, b: .45 * step(y, a, b) + .55 * np.clip((y - a) / (b - a), 0, 1); up_ = ease(y, knee + 2, knee + 25); low = 1 - ease(y, knee - 25, knee - 2)
        W[:, bones[f'thigh_{side}']] = up_; W[:, bones[f'knee_{side}']] = 1 - up_ - low; W[:, bones[f'shin_{side}']] = low
        uv = (self.uv + [k * self.wide, 0])[t]
        if 'inside' in self.x:                                            # (the game's lining is one plain dark colour: the middle of the plainest such place there is)
            lo, hi = self.x['inside']; q = self.numbers_; ok = np.cumsum(np.cumsum(np.pad(((q >= lo) & (q <= hi)).astype(int), ((1, 0), (1, 0))), 0), 1); w = 9; f = ok[w:, w:] - ok[:-w, w:] - ok[w:, :-w] + ok[:-w, :-w]; j, i = np.unravel_index(f.argmax(), f.shape); uv[self.inside[t].all(1)] = [i + w / 2, j + w / 2]
            if not k: print(f'  lining: plain, {f.max()} of {w * w}')
        return p, self.n * [1, 1, s], t, uv, W, self.inside

    def picture(self, big, small, boxes, scale):
        """The hakama's picture from the parts' own as they were drawn finer: big[page], small[page] (half as fine), boxes[page] -> the same two"""
        out = []
        for pics, k in ((big, scale), (small, scale / 2)):
            legs = []
            for _, U, G, gain in self.legs:
                if k != self.k: f = int(round(self.k / k)); U, G, gain = U[f // 2::f, f // 2::f], G[f // 2::f, f // 2::f], gain[f // 2::f, f // 2::f]
                im = None
                for g in np.unique(G):
                    if g < 0: continue
                    T = pics[g]; im = np.zeros((*G.shape, T.shape[-1]), 'f4') if im is None else im; q = G == g; u = (U[q] - boxes[g][0]) * k - .5; i = np.clip(np.floor(u).astype(int), 0, [T.shape[1] - 2, T.shape[0] - 2]); f = np.clip(u - i, 0, 1)[..., None]
                    im[q] = (T[i[:, 1], i[:, 0]] * (1 - f[:, 0]) + T[i[:, 1], i[:, 0] + 1] * f[:, 0]) * (1 - f[:, 1]) + (T[i[:, 1] + 1, i[:, 0]] * (1 - f[:, 0]) + T[i[:, 1] + 1, i[:, 0] + 1] * f[:, 0]) * f[:, 1]
                if pics is big: im[..., :3] *= gain[..., None]; im[..., 3] = 255
                legs.append(im)
            out.append(np.concatenate(legs, 1).clip(0, 255).astype('u1'))
        return out
