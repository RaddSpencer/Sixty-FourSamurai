"""Cloth for a replacement model: a coarse net of points over each piece of loose clothing, which the game's side moves
(recomp/runtime/cloth3d.cpp), and which of them each vertex goes by. Everything in the upright pose, game units."""
import heapq
import numpy as np

POINT = np.dtype([('p', '<f4', 3), ('n', '<f4', 3), ('b', 'u1', 4), ('w', 'u1', 4), ('limit', '<f4'), ('inner', '<f4'), ('stiff', '<f4'), ('drag', '<f4'), ('hits', '<u4')])
EDGE = np.dtype([('a', '<u2'), ('b', '<u2'), ('len', '<f4'), ('soft', '<f4')])
BODY = np.dtype([('bone', '<u4'), ('a', '<f4', 3), ('b', '<f4', 3), ('ra', '<f4'), ('rb', '<f4'), ('kind', '<u4')])


def limits(p, x):
    """How far each place may drift from where the body takes it: by height, by how far to the side, or from a point"""
    if 'root' in x: d = np.linalg.norm(p - np.array(x['root'], float), axis=1)
    elif x.get('by') == 'side': d = np.abs(p[:, 2])
    else: d = p[:, 1]
    q = sorted(x['limit']); lim = np.interp(d, [a for a, _ in q], [b for _, b in q])
    if len(x.get('seam', ())):                                         # (sewn to what doesn't move)
        s = x['seam']; far = np.concatenate([np.sqrt(((a[:, None] - s[None]) ** 2).sum(2)).min(1) for a in np.array_split(p, len(p) // 500 + 1)]); f = np.clip((far - .5) / 11, 0, 1); lim = lim * f * f * (3 - 2 * f)
    return lim


def outward(p, x):
    a = x.get('axis', 'body')
    if a == 'body': return p * [1, 0, 1]
    if a == 'legs': return (p - np.stack([0 * p[:, 0] - 4, p[:, 1], (np.full(len(p), x['side']) if 'side' in x else np.sign(p[:, 2])) * 22], 1)) * [1, 0, 1]
    if a == 'none': return None
    if isinstance(a, dict): return (p - np.array([a['x'], 0, a['z']])) * [1, 0, 1]      # round a limb
    if len(a) == 3: return np.tile(np.array(a, float), (len(p), 1))    # one way
    return (p - np.array([a[0], a[1], 0])) * [1, 1, 0]                 # round a shoulder


def spread(near, start, best, reach):
    """Shortest ways over the net from `start`, only where they beat `best`"""
    q = [(0.0, start)]; got = []
    while q:
        d, i = heapq.heappop(q)
        if d >= best[i]: continue
        best[i] = d; got.append(i)
        for j, l in near[i]:
            if d + l < best[j] and d + l < reach: heapq.heappush(q, (d + l, j))
    return got


def nearest(near, starts, k, n):
    """For each place the k points nearest to it over the cloth"""
    have = [dict() for _ in range(n)]; q = [(0.0, s, i) for i, s in enumerate(starts)]; heapq.heapify(q)
    while q:
        d, i, s = heapq.heappop(q); h = have[i]
        if s in h or len(h) >= k: continue
        h[s] = d
        for j, l in near[i]:
            if s not in have[j] and len(have[j]) < k: heapq.heappush(q, (d + l, j, s))
    return have


def make(V, I, pieces, unit):
    """V, I: the model's vertices and triangles. pieces: [(recipe entry, first index, count), ...]; those with one entry belong
    together. -> points, edges, triangles, and for each vertex 4 points and their weights"""
    pts, edges, tris = [], [], []; bind = np.zeros((len(V), 4), '<u2'); how = np.zeros((len(V), 4), 'u1'); base = 0
    todo = {}
    if not pieces: return np.zeros(0, POINT), np.zeros(0, EDGE), np.zeros((0, 3), '<u2'), bind, how
    for x, a, n in pieces:
        t = I[a:a + n].reshape(-1, 3); side = float(np.sign(np.median(V['p'][t.ravel(), 2]))) if x.get('each') else 0      # (`each` leg by itself: wide ones reach past the middle, and would go with the other)
        todo.setdefault((id(x), side), ({**x, 'side': side} if side else x, []))[1].append(t)
    for x, t in todo.values():
        t = np.concatenate(t)
        if 'hang' in x:                                                # of a thing with cords, only what hangs that far down
            _, w = np.unique(np.round(V['p'] * unit * 50).astype(np.int64), axis=0, return_inverse=True); w = w.ravel(); up = np.arange(w.max() + 1)
            while True:
                low = up[w[t]].min(1); new = up.copy(); np.minimum.at(new, w[t].ravel(), np.repeat(low, 3)); new = new[new]
                if (new == up).all(): break
                up = new
            own = up[w[t[:, 0]]]; y = V['p'][t][..., 1] * unit; t = t[np.isin(own, [c for c in np.unique(own) if np.ptp(y[own == c]) > x['hang']])]
        u, t = np.unique(t, return_inverse=True); t = t.reshape(-1, 3); p = V['p'][u].astype(float) * unit; nn = V['n'][u].astype(float)
        lim = limits(p, x); ok = np.ones(len(u), bool)
        for a, b in x.get('gaps', []): ok &= (p[:, 1] < a) | (p[:, 1] > b)
        # the same place more than once (seams in the picture) is one
        key = np.round(p * 20).astype(np.int64); _, first, weld = np.unique(key, axis=0, return_index=True, return_inverse=True); weld = weld.ravel(); q = p[first]; m = len(q)
        # a lining goes by the cloth it is under
        over = np.arange(m); out = outward(q, x)
        if out is not None:
            o = out / np.maximum(np.linalg.norm(out, axis=1, keepdims=True), 1e-9); far = x.get('lining', 6)
            for i in range(m):
                d = q - q[i]; a = d @ o[i]; c = (a > .2) & (a < far); c = np.flatnonzero(c)
                if len(c): side = np.linalg.norm(d[c] - a[c, None] * o[i], axis=1); c = c[(side < 2.5) & (side < a[c] * 1.5 + 1)]
                if len(c): over[i] = c[np.argmax(a[c])]
            for _ in range(4): over = over[over]
        top = over == np.arange(m)
        okq = ok[first]; lq = lim[first]; near = [[] for _ in range(m)]; e = np.concatenate([weld[t[:, [0, 1]]], weld[t[:, [1, 2]]], weld[t[:, [2, 0]]]]); e = np.unique(np.sort(e, 1), axis=0)
        # a lining goes with its cloth: places nearly on each other, of one side of him
        cell = {}; tie = []; thin = x.get('thin', 1.3)
        for i, c in enumerate(map(tuple, np.floor(q / thin).astype(int))): cell.setdefault(c, []).append(i)
        for (a, b, c), us in cell.items():
            for da in (0, 1):
                for db in (-1, 0, 1):
                    for dc in (-1, 0, 1):
                        if (da, db, dc) < (0, 0, 0): continue
                        for i in us:
                            for j in cell.get((a + da, b + db, c + dc), ()):
                                if i < j and np.linalg.norm(q[i] - q[j]) < thin and (x.get('axis') != 'legs' or 'side' in x or q[i][2] * q[j][2] > 0): tie.append((i, j))
        for i, j in np.concatenate([e, np.array(tie, int).reshape(-1, 2)]):
            if i != j and okq[i] and okq[j]: l = max(float(np.linalg.norm(q[i] - q[j])), .05); near[i].append((j, l)); near[j].append((i, l))
        if x.get('blend'):                                             # stiff pieces that hang on one another bend into each other over so many steps of the net
            v0 = u[first]; names = np.unique(V['b'][u]); W = np.zeros((m, 256)); [np.add.at(W, (np.arange(m), V['b'][v0][:, z]), V['w'][v0][:, z] / 255.) for z in range(4)]; W = W[:, names]
            ea = np.array([(i, j) for i in range(m) for j, _ in near[i]], int).reshape(-1, 2); cnt = np.bincount(ea[:, 0], minlength=m)[:, None]
            for _ in range(x['blend']): s_ = W.copy(); np.add.at(s_, ea[:, 0], W[ea[:, 1]]); W = s_ / (cnt + 1)
            o4 = np.argsort(-W, 1)[:, :4]; w4 = np.take_along_axis(W, o4, 1); w4 = w4 / w4.sum(1, keepdims=True); b4 = np.zeros((m, 4), 'u1'); b4[:, :o4.shape[1]] = names[o4]; k4 = np.zeros((m, 4), int); k4[:, :o4.shape[1]] = (w4 * 255).astype(int); k4[:, 0] += 255 - k4.sum(1)
            V['b'][u] = b4[weld]; V['w'][u] = k4[weld]; parted = np.arange(m)
            for _ in range(200):
                new = parted.copy(); np.minimum.at(new, ea[:, 0], parted[ea[:, 1]])
                if (new == parted).all(): break
                parted = new
            print(f"  cloth, {x['name']}: {len(np.unique(parted))} separate pieces, {int((w4[:, 0] < .95).sum())} of {m} places go by more than one bone")
        # points, each as far as can be from those before; the still cloth next to what moves gets some too
        gap = x.get('gap', 8); free = okq & (lq > 0) if not x.get('whole') else okq
        edge = np.full(m, np.inf); h = [(0.0, int(i)) for i in np.flatnonzero(free)]
        while h:
            d, i = heapq.heappop(h)
            if d >= edge[i]: continue
            edge[i] = d
            for j, l in near[i]:
                if d + l < edge[j] and d + l < 1.6 * gap: heapq.heappush(h, (d + l, j))
        area = okq & np.isfinite(edge); best = np.where(area & top, np.inf, -1.0); seeds = []
        while True:
            i = int(np.argmax(np.where(np.isinf(best), 1e9 + lq, best)))
            if best[i] < gap: break
            seeds.append(i); spread(near, i, best, gap * 3)
        way = np.full((len(seeds), m), np.inf, np.float32)               # (along the cloth: not across to the next flap)
        for z, i in enumerate(seeds): spread(near, i, way[z], gap * 3.5)
        have = nearest(near, seeds, 5, m); label = np.array([min(h, key=h.get) if h else -1 for h in have]); k = len(seeds)
        # where each is: weights as the cloth's there, the way out
        s0 = first[seeds]; pt = np.zeros(k, POINT); pt['p'] = q[seeds]; pt['b'] = V['b'][u[s0]]; pt['w'] = V['w'][u[s0]]; pt['limit'] = np.where(lq[seeds] < .3, 0, lq[seeds])
        pt['inner'] = x.get('inner', 1.5); pt['stiff'] = x.get('stiff', 0); pt['drag'] = x.get('drag', 1.5); pt['hits'] = x.get('hits', 0) | x.get('layer', 0) << 8 | x.get('lift', 0) << 12 | ('up' in x) << 16 | bool(x.get('strict')) << 17 | bool(x.get('strict')) << 18 | bool(x.get('yield')) << 19 | x.get('shape', 0) << 20
        out = outward(p, x); fn = nn if out is None else nn * np.where((nn * out).sum(1) < 0, -1, 1)[:, None]; N = np.zeros((k, 3)); lb = label[weld]; g = lb >= 0; np.add.at(N, lb[g], fn[g])
        ln = np.linalg.norm(N, axis=1, keepdims=True); pt['n'] = np.where(ln > .1 * np.bincount(lb[g], minlength=k)[:, None], N / np.maximum(ln, 1e-9), fn[s0])
        if out is None: pt['inner'] = 1e9
        if 'up' in x: pt['n'] = np.array(x['up'], float) / np.linalg.norm(x['up'])
        # what holds them together: neighbours, and more softly those one further
        two = np.unique(np.sort(label[e[okq[e].all(1)]], 1), axis=0); two = two[(two[:, 0] >= 0) & (two[:, 0] != two[:, 1])]; link = [set() for _ in range(k)]
        for a, b in two: link[a].add(int(b)); link[b].add(int(a))
        far = {(min(a, c), max(a, c)) for a in range(k) for b in link[a] for c in link[b] if c != a and c not in link[a]}; far = np.array(sorted(far), int).reshape(-1, 2)
        for ab, soft in ((two, 0.0), (far, x.get('bend', 2e-5))):
            move = (pt['limit'][ab] > 0).any(1); ab = ab[move]; r = np.zeros(len(ab), EDGE); r['a'], r['b'] = ab[:, 0] + base, ab[:, 1] + base; r['len'] = np.linalg.norm(q[seeds][ab[:, 0]] - q[seeds][ab[:, 1]], axis=1); r['soft'] = soft; edges.append(r)
        f = label[weld[t[ok[t].all(1)]]]; f = f[(f >= 0).all(1) & (f[:, 0] != f[:, 1]) & (f[:, 1] != f[:, 2]) & (f[:, 0] != f[:, 2])]; f = np.unique(np.sort(f, 1), axis=0)
        c = np.cross(q[seeds][f[:, 1]] - q[seeds][f[:, 0]], q[seeds][f[:, 2]] - q[seeds][f[:, 0]]); turn = (c * pt['n'][f].sum(1)).sum(1) < 0; f[turn] = f[turn][:, [0, 2, 1]]; tris.append(f + base)
        if 'tuck' in x:                                                 # (what faces inwards, a little further in: it moves nearly like the cloth, not quite)
            i = np.flatnonzero(ok & (lim > 1) & ~top[weld] & ((nn * o[weld]).sum(1) < -.2)); g = np.unique(weld[i]); g = g[~np.isin(g, weld[(nn * o[weld]).sum(1) > .2])]; i = i[np.isin(weld[i], g)]; V['p'][u[i]] -= (o[weld[i]] * x['tuck'] / unit).astype('<f4'); print(f"  cloth, {x['name']}: {len(i)} vertices of the lining moved in")
        for i, w in enumerate(weld):
            if not area[w] or not ok[i]: continue
            if out is None: h = have[w]; d = sorted((d, s) for s, d in h.items())
            else:                                                      # cloth of more than one layer moves as one: nearest points, depth counting little
                v = q[w] - q[seeds]; a = v @ o[w]; r = np.sqrt((v ** 2).sum(1) - a * a * (1 - .25 ** 2)); g = way[:, over[w]]; g = g if np.isfinite(g).any() else way[:, w]; r[~np.isfinite(g)] += 50
                c = np.argsort(r)[:5]; d = [(float(r[z]), int(z)) for z in c]
            if not d: continue
            r = max(d[-1][0] if len(d) > 4 else d[-1][0] * 1.3, 1e-3); c = [((1 - min(a / r, 1)) ** 2 + 1e-6, s) for a, s in d[:4]]; tot = sum(a for a, _ in c)
            v = [int(255 * a / tot) for a, _ in c]; v[0] += 255 - sum(v)
            for z, (_, s) in enumerate(c): bind[u[i], z] = s + base; how[u[i], z] = v[z]
        if 'pin' in x:                                                 # sewn to something still (trousers to the ankle): held there, freer and freer over so far
            still = np.setdiff1d(np.unique(I), np.unique(np.concatenate([I[a:a + n] for _, a, n in pieces]))); at = np.unique(np.round(V['p'][still].astype(float) * unit * 20).astype(np.int64), axis=0)
            held = np.flatnonzero((key[first][:, None] == at[None]).all(2).any(1) & (lq > .3)) if len(at) < 4000 else np.array([i for S in [set(map(tuple, at))] for i in range(m) if tuple(key[first[i]]) in S and lq[i] > .3], int)
            if len(held): d = np.full(m, np.inf); [spread(near, int(i), d, x['pin']) for i in held]; f = np.clip(d / x['pin'], 0, 1); f = f * f * (3 - 2 * f); how[u] = (how[u] * f[weld][:, None]).astype('u1')
            print(f"  cloth, {x['name']}: held at {len(held)} places")
        pts.append(pt); print(f"  cloth, {x['name']}: {k} points ({int((pt['limit'] > 0).sum())} loose; {int((~top).sum())} of {m} places are lining), {len(edges[-1]) + len(edges[-2])} ties"); base += k
    return np.concatenate(pts), np.concatenate(edges), np.concatenate(tris).astype('<u2'), bind, how


def shape(p, t, low, high, rows=24, ways=32):
    """A body part's outline, all round and from bottom to top, for the game's side (ClothShape): p, t its points and triangles"""
    c = p[t]; c = np.concatenate([c.reshape(-1, 3), c.mean(1), (c[:, 0] + c[:, 1]) / 2, (c[:, 1] + c[:, 2]) / 2, (c[:, 2] + c[:, 0]) / 2]); c = c[(c[:, 1] > low) & (c[:, 1] < high)]; x, z = (c.min(0)[[0, 2]] + c.max(0)[[0, 2]]) / 2; d = c - [x, 0, z]
    j = ((c[:, 1] - low) / (high - low) * rows).astype(int).clip(0, rows - 1); i = np.floor(np.arctan2(d[:, 2], d[:, 0]) / (2 * np.pi) * ways + .5).astype(int) % ways; r = np.zeros((rows, ways)); np.maximum.at(r, (j, i), np.hypot(d[:, 0], d[:, 2]))
    for _ in range(rows):                                              # (where there was no point: as round about)
        if (r > 0).all(): break
        q = np.pad(r, ((1, 1), (0, 0)), 'edge'); n = [q[:-2], q[2:], np.roll(r, 1, 1), np.roll(r, -1, 1)]; s = sum(n); k = sum(a > 0 for a in n); r = np.where((r == 0) & (k > 0), s / np.maximum(k, 1), r)
    return x, z, r


def write(f, made, bodies, bones, unit, shapes=None):
    pt, ed, tr, bind, how = made; pt = pt.copy(); f.write(np.array([len(pt), len(ed), len(tr), len(bodies)], '<u4').tobytes()); f.write(pt.tobytes()); f.write(ed.tobytes()); f.write(tr.tobytes())
    b = np.zeros(len(bodies), BODY)
    for i, x in enumerate(bodies): b[i] = (bones.index(x['bone']), x['a'], x['b'], x['r'][0], x['r'][1], x.get('kind', 1))
    f.write(b.tobytes())
    if shapes is not None: f.write(np.array([len(shapes)], '<u4').tobytes() + b''.join(np.array([b_, k], '<u4').tobytes() + np.array([x, z, lo, hi], '<f4').tobytes() + r.astype('<f4').tobytes() for b_, k, x, z, lo, hi, r in shapes))
    f.write(np.concatenate([bind.view('u1').reshape(-1, 8), how], 1).tobytes())
