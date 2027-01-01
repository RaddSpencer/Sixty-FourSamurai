"""The remastered animals: a companion's own parts and textures (tools/dump_mesh_hng64.py), rounded and redrawn as remaster.py
does the fighters', as one body that bends where its parts meet. What is what is in beasts.json. Python 3, numpy, Pillow.
The result holds SNK's textures and shapes: for the player's own use, never to be shared.

  remaster_beast.py --beast wolf --game sams64_2 --parts DIR --palette file.pal --out models/wolf_drawn_wr.hnm"""
import argparse, functools, glob, json, os, struct
import numpy as np
from PIL import Image
import remaster as R, cloth as nets
from remaster import norm, step, UNIT

# the places in a model file the parts can have: the first 15 are bones of their own, the others are carried along (models3d.h)
BODY = 15


def flat(c, uv, steps, solid=False):
    """A part whose outline is in its texture (feathers): cut finer, but every place stays where it was. solid: a body, not a card: its edges are eased a little"""
    of = np.arange(len(c))
    for _ in range(steps):
        cut = lambda t: np.concatenate([np.stack(x, 1) for x in (lambda a, b, d, ab, bd, da: ((a, ab, da), (ab, b, bd), (da, bd, d), (ab, bd, da)))(t[:, 0], t[:, 1], t[:, 2], (t[:, 0] + t[:, 1]) / 2, (t[:, 1] + t[:, 2]) / 2, (t[:, 2] + t[:, 0]) / 2)])
        c, uv, of = cut(c), cut(uv), np.tile(of, 4)
    q = c.reshape(-1, 3) - c.reshape(-1, 3).mean(0); thin = np.linalg.svd(q, full_matrices=False)[2][2]; side = np.cross(c[:, 1] - c[:, 0], c[:, 2] - c[:, 0]) @ thin * (not solid) > 0       # (the two sides of a card are not joined)
    key = np.c_[np.round(c.reshape(-1, 3) * 20), np.repeat(side, 3)].astype(int)
    _, first, t = np.unique(key, axis=0, return_index=True, return_inverse=True); t = t.reshape(-1, 3); p = c.reshape(-1, 3)[first]
    if solid:
        e = np.concatenate([t[:, [0, 1]], t[:, [1, 2]], t[:, [2, 0]]]); q_, n_ = np.unique(np.sort(e, 1), axis=0, return_counts=True); rim = np.zeros(len(p), bool); rim[q_[n_ == 1].ravel()] = True; many = np.bincount(e.ravel(), minlength=len(p))[:, None]
        for f in (.6, -.62) * 6: m = np.zeros_like(p); np.add.at(m, e[:, 0], p[e[:, 1]]); np.add.at(m, e[:, 1], p[e[:, 0]]); p = np.where(rim[:, None], p, p + f * (m / many - p))
    return p, -R.broad(R.normals(p, t), t, 12 if solid else 40), t, uv, of, None


def main():
    a = argparse.ArgumentParser(description=__doc__.split('\n')[0]); a.add_argument('--beast', required=True); a.add_argument('--game', required=True); a.add_argument('--parts', required=True); a.add_argument('--palette', required=True); a.add_argument('--out', required=True)
    a.add_argument('--steps', type=int, default=3); a.add_argument('--scale', type=int, default=6); o = a.parse_args()
    B = json.load(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'beasts.json'), encoding='utf-8'))[o.beast]; G = B['games'][o.game]; base = int(G['base'], 16); rom = lambda i: base + 7 * i; parent = B['parents']
    R.RAMPS[:] = [(int(x, 16), int(y, 16), n) for x, y, n in B['ramps']]; R.EYES[0] = B.get('eyes', .6); AREAS = [''] + list(dict.fromkeys(n for *_, n in R.RAMPS)); AREAS += [''] * (16 - len(AREAS))
    if 'soft fur' in B: R.redraw = functools.partial(R.redraw, crisp=B['soft fur'])       # (steps of tone make rings of it)
    w = np.frombuffer(open(o.palette, 'rb').read()[:1024], '>u4'); pal = np.stack([(w >> 16) & 255, (w >> 8) & 255, w & 255], 1).astype(np.float32)
    at = {}                                                               # each part's joint, all of them turned alike
    for n in parent: at[n] = np.array(B['joints'][n], float) + (at[parent[n]] if parent[n] else 0)
    slot = B['slots']; parts, props, todo = [], [], []
    for n, ids in G['parts'].items():
        goes = B.get('goes with', {}).get(n, n); s = slot[goes]; looks = []
        for i in ids:
            c, u, page = R.read_part(f'{o.parts}/mesh_{rom(i):06X}.obj'); key = sorted(map(tuple, np.concatenate([c.reshape(-1, 3), u.reshape(-1, 2)], 1).round().tolist())); k = next((k for k, x in enumerate(looks) if x == key), len(looks))
            if k == len(looks): looks.append(key); todo.append((n, i, c, u, page, k))
            kind = 5 if i in G.get('unlit', []) else 2 if s >= BODY or goes != n else 0; assert kind != 5 or s >= BODY; parts.append((rom(i), 0 if kind else s, kind, k))
            if s >= BODY and goes == n: props.append((rom(i), s))
        if len(looks) > 1: print(f'  {n}: {len(looks)} different'); assert n in ('head', 'chest')
        if len(looks) == 1: todo[-1] = (*todo[-1][:5], -1)
    made = []
    def cloth_of(u, page):                                                # the triangles of a part that are cloth tied round it (inks in "cards"): flat, whatever it is
        e = np.zeros(len(u), int)
        for g in np.unique(page): P = np.asarray(Image.open(glob.glob(f'{o.parts}/tex_{g:X}_pal*_8.png')[0])); s = page == g; q = np.round(u[s].mean(1)).astype(int) % 1024; e[s] = P[q[:, 1], q[:, 0]]
        return np.any([(e >= x) & (e <= y) for x, y, m in R.RAMPS if m in B.get('cards', [])] or [np.zeros(len(u), bool)], 0)
    split = []
    for n, i, c, u, page, k in todo:
        q = cloth_of(u, page)
        for s, card in ((~q, False), (q, True)):
            if s.any(): split.append((n, i, c[s], u[s], page[s], k, card))
    for n, i, c, u, page, k, card in split:
        x = {**B['shape'].get('all', {}), **B['shape'].get(n.rstrip('0123456789lr') if n not in B['shape'] else n, {})}
        if card: x = {**x, 'kind': 'flat'}
        p, nn, t, uv, of, _ = flat(c, u, o.steps, x['kind'] == 'solid') if x.get('kind') in ('flat', 'solid') else R.rounded(c, u, o.steps, x.get('keep', .8), .6 if x.get('kind') != 'thing' else .15, x.get('kind', ''), points=x.get('points', 220))
        nn = nn if x.get('kind') in ('thing', 'flat', 'solid') else R.broad(nn, t, x.get('even', 12)); made.append([p + at[n], nn, t, uv, page[of], n, k, card])
    # cloth lies on the rounded body, not in it
    for m in made:
        if not m[7]: continue
        near_ = [q for q in made if not q[7] and q[6] <= 0 and q[5] in {m[5], *[x for x in parent if parent[x] == m[5]]}]; p0 = m[0].copy(); e = np.concatenate([m[2][:, [0, 1]], m[2][:, [1, 2]], m[2][:, [2, 0]]]); many = np.bincount(e.ravel(), minlength=len(p0))[:, None]
        for turn in range(8):
            for q in near_:
                out = q[1] * np.sign(((q[0] - q[0].mean(0)) * q[1]).sum()); d, k = R.nearest(m[0], q[0], 30); deep = ((m[0] - q[0][k]) * out[k]).sum(1); push = np.clip(2.5 - deep, 0, 12) * (d < 29); m[0] += out[k] * push[:, None]
            if turn < 6: far_ = m[0] - p0; a_ = np.zeros_like(p0); np.add.at(a_, e[:, 0], far_[e[:, 1]]); np.add.at(a_, e[:, 1], far_[e[:, 0]]); m[0] = p0 + .5 * far_ + .5 * a_ / many
        m[1] = norm(m[1])
    # where a part goes on into the next: no line between them, and lit alike
    near_of = lambda n: {parent[n], *[m for m in parent if parent[m] == n]} - {None}; marks = []; N = [m[1].copy() for m in made]
    for i, m in enumerate(made):
        mark = np.zeros(len(m[0]))
        for j, q in enumerate(made):
            if q[5] not in near_of(m[5]) or q[6] > 0 or q[7] or m[7]: continue
            d, k = R.nearest(m[0], q[0], 14); mark = np.maximum(mark, .5 - .5 * step(d, 6, 12)); same = (m[1] * q[1][k]).sum(1); f = .5 * (1 - step(d, 0, 9)) * step(same, 0, .5); N[i] = norm(N[i] * (1 - f)[:, None] + q[1][k] * f[:, None])
        marks.append(mark)
    def weights(p, n):
        W = np.zeros((len(p), 30)); W[:, slot[B.get('goes with', {}).get(n, n)]] = 1; far = B['bend']
        for child, up_, here in [(n, parent[n], 0)] + [(m, n, 1) for m in parent if parent[m] == n]:
            r = far.get(child, 0)
            if not up_ or not r: continue
            way = norm(np.array(B['way'][child], float)); f = step((p - at[child]) @ way, -r, r); a_, b_ = slot[B.get('goes with', {}).get(up_, up_)], slot[B.get('goes with', {}).get(child, child)]
            if B.get('round', {}).get(child): f = f * np.exp(-(np.maximum(np.linalg.norm(p - at[child], axis=1) - B['round'][child], 0) / 8) ** 2) if here else np.maximum(f, step(np.linalg.norm(p - at[child], axis=1), B['round'][child], B['round'][child] + 12))      # (a leg is a place on the side of the body, not an end of it)
            if here: W *= (1 - f)[:, None]; W[:, b_] += f                 # the end of this part, towards its child
            elif n not in B.get('whole', []): W *= f[:, None]; W[:, a_] += 1 - f
        return W
    page_no = sorted({int(g) for m in made for g in np.unique(m[4])}); pics, boxes = [], {}
    for g in page_no:
        img = np.asarray(Image.open(glob.glob(f'{o.parts}/tex_{g:X}_pal*_8.png')[0])); C, M, solid, boxes[g] = R.atlas(img, pal, [c_u[3][c_u[4] == g] for c_u in todo], o.scale) if 0 else R.atlas(img, pal, [u[pg == g] for _, _, _, u, pg, _ in todo], o.scale)
        T = np.concatenate([C, solid[..., None] * 255], -1).clip(0, 255).astype('u1'); m = M[:M.shape[0] // 2 * 2, :M.shape[1] // 2 * 2]; m = (m[::2, ::2] + m[1::2, ::2] + m[::2, 1::2] + m[1::2, 1::2]) / 4; A = np.zeros(m.shape[:2] + (16,), 'u1')
        for r, (_, _, name) in enumerate(R.RAMPS): A[..., AREAS.index(name)] = np.maximum(A[..., AREAS.index(name)], (m[..., r] * 255 + .5).astype('u1'))
        pics.append((T, A)); print(f'  page {g:X}: {T.shape[1]} x {T.shape[0]}')
    VT = np.dtype([('p', '<f4', 3), ('n', '<f4', 3), ('uv', '<f4', 2), ('b', 'u1', 4), ('w', 'u1', 4)]); V, I, secs = [], [], []; nv = ni = 0
    for (p, _, t, u, page, n, k, card), nn, one in zip(made, N, marks):
        W = weights(p, n)
        if card and n not in B.get('goes with', {}): W[:] = 0; W[:, slot[n]] = 1      # (hangs from it, and doesn't bend with its neighbours)
        look = 0 if k < 0 else k + (1 if n == 'head' else 64)
        for g in np.unique(page):
            s = page == g; (lo, hi), tt, uu = boxes[g], t[s], u[s]; key = np.c_[tt.ravel(), np.round(uu.reshape(-1, 2) * 64)].astype(int); _, first, back = np.unique(key, axis=0, return_index=True, return_inverse=True); v = tt.ravel()[first]
            q = np.zeros(len(v), VT); q['p'] = p[v] / UNIT; q['n'] = norm(nn[v]) * (1 - .7 * one[v, None]); q['uv'] = (uu.reshape(-1, 2)[first] - lo) / (hi - lo); o4 = np.argsort(-W[v], 1)[:, :4]; w4 = np.take_along_axis(W[v], o4, 1); w4 = np.floor(255 * w4 / w4.sum(1, keepdims=True)).astype(int); w4[:, 0] += 255 - w4.sum(1); q['b'], q['w'] = o4, w4
            V.append(q); I.append(back.reshape(-1) + nv); secs.append((page_no.index(g), (161 if card or n in G.get('both sides', []) else 225) | look << 8, ni, tt.size)); nv += len(q); ni += tt.size
    V, I = np.concatenate(V), np.concatenate(I).astype('<u4'); lohi = [next(((x, y) for x, y, m in R.RAMPS if m == n), (1, 0)) if n else (1, 0) for n in AREAS]; J = np.zeros((30, 3))
    for n, s in slot.items(): J[s] = at[n]
    game = o.game.encode()
    with open(o.out, 'wb') as f:
        f.write(b'HNM7' + struct.pack('<I', len(parts)) + b''.join(struct.pack('<12sIBBBB', game, r, b, k, l, 1) for r, b, k, l in parts) + struct.pack('<I', len(props)) + b''.join(struct.pack('<12sIB3x', game, r, b) + np.concatenate([np.eye(3), np.zeros((1, 3))]).astype('<f4').tobytes() for r, b in props))
        up_of = np.zeros(96, 'u1'); up_of[31] = 1                              # (whose part each is, where a fighter's file has his grips)
        for n, q in slot.items(): up_of[q] = slot[parent[n]] + 1 if parent[n] else 0
        f.write(up_of.tobytes() + struct.pack('<I', 1) + np.array([q[k] for k in (0, 1) for q in lohi], 'u1').tobytes() + np.array([pal[x:y + 1].mean(0) / 255 if n else np.ones(3) for n, (x, y) in zip(AREAS, lohi)], '<f4').tobytes() + (J / UNIT).astype('<f4').tobytes())
        f.write(struct.pack('<5I', len(V), len(I), len(secs), len(pics), 1) + V.tobytes() + I.tobytes() + b''.join(struct.pack('<IIiI', x, n, t, fl) for t, fl, x, n in secs) + b''.join(struct.pack('<2I', t.shape[1], t.shape[0]) + t.tobytes() for t, _ in pics))
        f.write(struct.pack('<I', len(pics)) + b''.join(struct.pack('<3I', i, m.shape[1], m.shape[0]) + b''.join(m[..., c:c + 4].tobytes() for c in (0, 4, 8, 12)) for i, (_, m) in enumerate(pics)))
        nets.write(f, nets.make(V, I, [], UNIT), [], [], UNIT, [])
    print(f'{os.path.normpath(o.out)}: {len(V)} vertices, {len(I) // 3} triangles, {os.path.getsize(o.out) / 1e6:.1f} MB')


if __name__ == '__main__': main()
