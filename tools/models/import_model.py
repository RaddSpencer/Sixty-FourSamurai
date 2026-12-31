#!/usr/bin/env python3
"""Turn a character model you exported yourself into a replacement model for a fighter (models/NAME.hnm).

  import_model.py --character haohmaru --folder DIR              (UModel's export of Samurai Shodown (2019), 001HAO)
  import_model.py --character haohmaru --mesh Haohmaru.psk [--mesh Katana.psk ...] [--textures DIR] [--out FILE]

Reads UModel's .psk / .pskx and .glb / .gltf. The model may face any way, be any size and stand in a T or A pose: its
axes are found from its skeleton. Its limbs are straightened into the game's upright pose and each is stretched to
the length of the original fighter's, so his proportions and moves fit; --width, --head, --hands and --feet scale the
rest. Bones the game doesn't have (fingers, twists, clothes) follow the nearest one it has; skirts follow the legs.

Bones are recognised by name. If that fails, --list prints them, and --bone chest=NAME (repeatable) sets one.
Needs Python 3 with numpy and Pillow. The result holds the model's art: keep it to yourself."""
import argparse, copy, base64, json, os, re, struct, sys
import numpy as np
from PIL import Image

BONES = ['hips', 'chest', 'upperarm_l', 'forearm_l', 'hand_l', 'head', 'upperarm_r', 'forearm_r', 'hand_r',
         'thigh_l', 'shin_l', 'foot_l', 'thigh_r', 'shin_r', 'foot_r']
UNIT = 32768.0
SHOULDER = {'_l': 18, '_r': 19}
VERT = np.dtype([('p', '<3f4'), ('n', '<3f4'), ('uv', '<2f4'), ('b', '4u1'), ('w', '4u1')])


sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); import cloth as nets, native


def die(s): sys.exit('import_model: ' + s)


# ---- reading ------------------------------------------------------------------------------------------------------
class Mesh:
    """pos, nrm (or None), uv: per vertex; tris: (n, 3); mat: per triangle; names, parent, joint: per bone;
    wi, ww: (n, 4) bones and weights; materials: [(name, PIL image or None)]"""


def quat_mat(q):
    x, y, z, w = np.asarray(q, float) / max(np.linalg.norm(q), 1e-12)
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                     [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                     [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


def top4(point_weights, n):
    """[(vertex, bone, weight)] arrays -> the 4 largest of each vertex, adding up to 1"""
    v, b, w = point_weights
    order = np.lexsort((-w, v)); v, b, w = v[order], b[order], w[order]
    first = np.r_[True, v[1:] != v[:-1]] if len(v) else np.zeros(0, bool)
    rank = np.arange(len(v)) - np.maximum.accumulate(np.where(first, np.arange(len(v)), 0))
    keep = rank < 4
    wi, ww = np.zeros((n, 4), int), np.zeros((n, 4))
    wi[v[keep], rank[keep]] = b[keep]; ww[v[keep], rank[keep]] = w[keep]
    ww[ww.sum(1) <= 0, 0] = 1
    return wi, ww / ww.sum(1, keepdims=True)


def read_psk(path):
    d = open(path, 'rb').read()
    if d[:8] != b'ACTRHEAD': die(path + ' is not a PSK file')
    at, ch = 0, {}
    while at + 32 <= len(d):
        name = d[at:at + 20].split(b'\0')[0].decode('latin1'); _, size, count = struct.unpack_from('<3i', d, at + 20)
        ch[name] = (d[at + 32:at + 32 + size * count], size, count); at += 32 + size * count
    def arr(name, dt):
        if name not in ch: return np.zeros(0, dt)
        b, size, count = ch[name]
        if size != np.dtype(dt).itemsize: die(f'{path}: unexpected {name} size {size}')
        return np.frombuffer(b, dt, count)
    pts = np.array(arr('PNTS0000', '<3f4'), float).reshape(-1, 3)
    w = arr('VTXW0000', np.dtype([('p', '<u4'), ('uv', '<2f4'), ('m', 'u1'), ('r', 'u1'), ('pad', '<u2')]))
    point = w['p'] & (0xFFFFFFFF if len(pts) > 65536 else 0xFFFF)
    if 'FACE3200' in ch: f = arr('FACE3200', np.dtype([('v', '<3u4'), ('m', 'u1'), ('a', 'u1'), ('s', '<u4')]))
    else: f = arr('FACE0000', np.dtype([('v', '<3u2'), ('m', 'u1'), ('a', 'u1'), ('s', '<u4')]))
    mats = arr('MATT0000', np.dtype([('n', 'S64'), ('x', '<6i4')]))
    bone_t = np.dtype([('n', 'S64'), ('f', '<u4'), ('c', '<i4'), ('p', '<i4'), ('q', '<4f4'), ('t', '<3f4'), ('l', '<4f4')])
    bones = arr('REFSKELT' if 'REFSKELT' in ch else 'REFSKEL0', bone_t)
    rw = arr('RAWWEIGHTS' if 'RAWWEIGHTS' in ch else 'RAWW0000', np.dtype([('w', '<f4'), ('p', '<u4'), ('b', '<u4')]))
    m = Mesh(); m.pos = pts[point]; m.uv = np.array(w['uv'], float); m.tris = np.array(f['v'], int); m.mat = np.array(f['m'], int)
    m.names = [x.decode('latin1').strip() for x in bones['n']]
    m.parent = [int(p) if i and p != i else -1 for i, p in enumerate(bones['p'])]
    pi, pw = top4((rw['p'].astype(int), rw['b'].astype(int), rw['w'].astype(float)), len(pts))
    # Exporters differ in which way round the rotations are stored: take the reading that puts the bones by their skin.
    best = None
    for conj in (True, False):
        R, T = [], []
        for i, b in enumerate(bones):
            q = b['q'].astype(float).copy()
            if conj and i: q[:3] *= -1
            r, t = quat_mat(q), b['t'].astype(float); p = m.parent[i]
            R.append(R[p] @ r if p >= 0 else r); T.append(R[p] @ t + T[p] if p >= 0 else t)
        T = np.array(T); far = np.linalg.norm(T[pi[:, 0]] - pts, axis=1).mean()
        if best is None or far < best[0]: best = (far, T)
    m.joint = best[1]; m.wi, m.ww = pi[point], pw[point]
    m.nrm = np.array(arr('VTXNORMS', '<3f4'), float).reshape(-1, 3)[point] if 'VTXNORMS' in ch else None
    m.materials = [(x.decode('latin1').strip(), None) for x in mats['n']] or [('material', None)]
    return m


def read_gltf(path):
    d = open(path, 'rb').read()
    if d[:4] == b'glTF':
        n = struct.unpack_from('<I', d, 12)[0]; g = json.loads(d[20:20 + n]); rest = d[20 + n + 8:]
    else: g, rest = json.loads(d), b''
    folder = os.path.dirname(os.path.abspath(path))
    def load(uri): return base64.b64decode(uri.split(',', 1)[1]) if uri.startswith('data:') else open(os.path.join(folder, uri), 'rb').read()
    bufs = [load(b['uri']) if 'uri' in b else rest for b in g['buffers']]
    def view(i): v = g['bufferViews'][i]; return bufs[v['buffer']][v.get('byteOffset', 0):v.get('byteOffset', 0) + v['byteLength']], v.get('byteStride')
    def acc(i):
        a = g['accessors'][i]; dt = np.dtype({5120: 'i1', 5121: 'u1', 5122: '<i2', 5123: '<u2', 5125: '<u4', 5126: '<f4'}[a['componentType']])
        k = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4, 'MAT4': 16}[a['type']]; b, st = view(a['bufferView']); o = a.get('byteOffset', 0); st = st or dt.itemsize * k
        r = np.ndarray((a['count'], k), dt, b, o, (st, dt.itemsize))
        return r / float(np.iinfo(dt).max) if a.get('normalized') else np.array(r)
    nodes = g['nodes']; par = {c: i for i, x in enumerate(nodes) for c in x.get('children', [])}
    def world(i):
        x = nodes[i]
        if 'matrix' in x: M = np.array(x['matrix'], float).reshape(4, 4).T
        else:
            M = np.eye(4); M[:3, :3] = quat_mat(x.get('rotation', [0, 0, 0, 1])) * np.array(x.get('scale', [1, 1, 1])); M[:3, 3] = x.get('translation', [0, 0, 0])
        return world(par[i]) @ M if i in par else M
    m = Mesh(); P, N, U, T, MT, WI, WW = [], [], [], [], [], [], []; base = 0; skin = None
    for x in nodes:
        if 'mesh' not in x: continue
        if 'skin' not in x: print('  (a mesh without a skeleton was left out:', x.get('name'), ')'); continue
        if skin is not None and g['skins'][x['skin']]['joints'] != skin['joints']: die('the file has more than one skeleton')
        skin = g['skins'][x['skin']]
        for p in g['meshes'][x['mesh']]['primitives']:
            a = p['attributes']; pos = acc(a['POSITION']).astype(float); n = len(pos)
            P.append(pos); N.append(acc(a['NORMAL']).astype(float) if 'NORMAL' in a else np.zeros((n, 3))); U.append(acc(a['TEXCOORD_0']).astype(float) if 'TEXCOORD_0' in a else np.zeros((n, 2)))
            t = (acc(p['indices']).astype(int).reshape(-1) if 'indices' in p else np.arange(n)).reshape(-1, 3); T.append(t + base); MT.append(np.full(len(t), p.get('material', 0)))
            ji, jw = [np.concatenate([acc(a[k + str(s)]) for s in (0, 1) if k + str(s) in a], 1) for k in ('JOINTS_', 'WEIGHTS_')]
            wi, ww = top4((np.repeat(np.arange(n), ji.shape[1]), ji.astype(int).ravel(), jw.astype(float).ravel()), n); WI.append(wi); WW.append(ww); base += n
    if skin is None: die('no skinned mesh in ' + path)
    J = skin['joints']; m.names = [nodes[j].get('name', str(j)) for j in J]; m.parent = [J.index(par[j]) if par.get(j) in J else -1 for j in J]
    if 'inverseBindMatrices' in skin: m.joint = np.array([np.linalg.inv(b.reshape(4, 4).T.astype(float))[:3, 3] for b in acc(skin['inverseBindMatrices'])])
    else: m.joint = np.array([world(j)[:3, 3] for j in J])
    m.pos, m.nrm, m.uv, m.tris, m.mat, m.wi, m.ww = map(np.concatenate, (P, N, U, T, MT, WI, WW))
    if (np.abs(m.nrm).sum(1) == 0).any(): m.nrm = None
    m.materials = []
    for x in g.get('materials', [{}]):
        im = None; t = x.get('pbrMetallicRoughness', {}).get('baseColorTexture')
        if t is not None:
            import io
            i = g['images'][g['textures'][t['index']]['source']]; im = Image.open(io.BytesIO(view(i['bufferView'])[0] if 'bufferView' in i else load(i['uri'])))
        m.materials.append((x.get('name', 'material'), im))
    return m


# ---- which bone is which --------------------------------------------------------------------------------------------
def words(name): return re.sub(r'([a-z0-9])([A-Z])', r'\1_\2', name).lower().replace('.', '_').replace('-', '_').replace(' ', '_')


def side(name):
    w = words(name)
    if re.search(r'(^|_)l(eft)?(_|\d|$)|left', w): return '_l'
    if re.search(r'(^|_)r(ight)?(_|\d|$)|right', w): return '_r'
    return ''


KINDS = [('forearm', r'lower_?arm|fore_?arm|(^|_)arm_?2(_|$)|elbow'), ('upperarm', r'upper_?arm|(^|_)arm(_|\d|$)|shoulder_?joint'), ('hand', r'(^|_)hand(_|\d|$)|wrist'),
         ('shin', r'calf|shin|lower_?leg|(^|_)leg_?2(_|$)|knee|(^|_)leg(_|$)'), ('thigh', r'thigh|up_?leg|upper_?leg|(^|_)leg_?1(_|$)|hip_?joint'), ('foot', r'foot|ankle'),
         ('toe', r'ball|toe'), ('head', r'(^|_)head(_|\d|$)'), ('neck', r'neck'), ('hips', r'pelvis|(^|_)hips?(_|\d|$)'), ('spine', r'spine|waist|torso'), ('chest', r'chest')]
NOT = re.compile(r'twist|roll|(^|_)ik|ik(_|$)|socket|attach|weapon|cloth|skirt|hakama|sode|sleeve|finger|thumb|index|dummy|_end|nub|helper|corrective|sub', re.I)


def find_bones(m, given):
    depth = []
    for i, p in enumerate(m.parent): depth.append(0 if p < 0 else depth[p] + 1)
    got = {}
    for i in sorted(range(len(m.names)), key=lambda i: (depth[i], i)):
        w = words(m.names[i])
        if NOT.search(w): continue
        for kind, pat in KINDS:
            if re.search(pat, w):
                k = kind + (side(m.names[i]) if kind not in ('head', 'neck', 'hips', 'spine', 'chest') else '')
                got.setdefault(k, i); break
    # A skeleton may have helper bones about the wrist (twist bones): the hand is the one that carries the fingers.
    for s in '_l', '_r':
        can = [i for i, n in enumerate(m.names) if re.search(r'hand|wrist', words(n)) and side(n) == s]
        below = lambda i: sum(under(m, j, i) for j in range(len(m.names)))
        if can and 'hand' + s in got: got['hand' + s] = max(can, key=lambda i: (below(i), i == got['hand' + s]))
    for k, n in given.items():
        if n not in m.names: die(f'no bone called {n}')
        got[k] = m.names.index(n)
    got.setdefault('chest', got.get('spine', -1))
    if got['chest'] < 0: del got['chest']
    missing = [b for b in BONES if b not in got]
    if missing: die('could not find: ' + ', '.join(missing) + '\nThe skeleton (use --bone name=BONE for each):\n' + '\n'.join('  ' * d + n for d, n in zip(depth, m.names)))
    return got


# ---- fitting --------------------------------------------------------------------------------------------------------
def unit(v): return v / max(np.linalg.norm(v), 1e-12)


def turn(a, b):
    """The shortest turn from direction a to b (column vectors)"""
    a, b = unit(a), unit(b); v, c = np.cross(a, b), float(a @ b)
    if c < -0.9999:
        o = unit(np.cross(a, [1, 0, 0] if abs(a[0]) < .9 else [0, 1, 0])); return 2 * np.outer(o, o) - np.eye(3)
    K = np.array([[0, -v[2], v[1]], [v[2], 0, -v[0]], [-v[1], v[0], 0]]); return np.eye(3) + K + K @ K / (1 + c)


def ramp(x, a, b): t = np.clip((x - a) / (b - a), 0, 1); return t * t * (3 - 2 * t)


def grip(m, got, amount, hilt):
    """Close the hands of the rest pose around a hilt this thick (model's units: its radius, or for each
    hand half its width along the hand and half its depth from the palm). -> each hand's hilt: its line
    (from little finger to index), the way the fingers point and the point in the palm it goes through"""
    held = {}
    for s in '_l', '_r':
        chains = {}
        for i, n in enumerate(m.names):
            r = re.search(r'(thumb|index|middle|ring|pinky|little)_?0*(\d)', words(n))
            if r and side(n) == s: chains.setdefault(r.group(1), {})[int(r.group(2))] = i
        chains = {k: [c[x] for x in sorted(c)] for k, c in chains.items() if len(c) >= 3}
        thumb = chains.pop('thumb', None); fingers = [chains[k][-3:] for k in ('index', 'middle', 'ring', 'pinky', 'little') if k in chains]     # (a fourth bone is in the palm)
        if len(fingers) < 2: continue
        wide, deep = hilt[s[1:]] if isinstance(hilt, dict) else (hilt, hilt)
        J = m.joint; W = J[got['hand' + s]].copy(); knuckles = np.array([J[c[0]] for c in fingers])
        bend = sum(unit(J[c[2]] - J[c[1]]) - unit(J[c[1]] - J[c[0]]) for c in fingers)
        a = unit(knuckles[0] - knuckles[-1]); along = knuckles.mean(0) - W; along -= a * (along @ a); d = unit(along); n = np.cross(d, a); n = n if n @ bend > 0 else -n
        near = np.isin(m.wi[:, 0], [got['hand' + s]] + [i for i in range(len(m.names)) if under(m, i, got['hand' + s])])
        x = m.pos[near] - W; t = x @ d; mid = (t > .6 * (along @ d)) & (t < .9 * (along @ d)) & (np.abs((x - knuckles.mean(0) + W) @ a) < .3 * np.linalg.norm(knuckles[0] - knuckles[-1]))
        palm = np.percentile((x @ n)[mid], 95) if mid.any() else deep; C = W + along * .84 + n * (palm + deep)
        size = np.linalg.norm(J[fingers[0][2]] - J[fingers[0][1]])
        def rotate(j, R):
            below = [i for i in range(len(m.names)) if i == j or under(m, i, j)]; o = m.joint[j].copy()
            w = (m.ww * np.isin(m.wi, below)).sum(1)[:, None]
            m.pos = m.pos * (1 - w) + ((m.pos - o) @ R.T + o) * w
            if m.nrm is not None: m.nrm = m.nrm * (1 - w) + (m.nrm @ R.T) * w
            m.joint[below] = (m.joint[below] - o) @ R.T + o
        def about(axis, deg):
            r = np.radians(deg); K = np.array([[0, -axis[2], axis[1]], [axis[2], 0, -axis[0]], [-axis[1], axis[0], 0]])
            return np.eye(3) + np.sin(r) * K + (1 - np.cos(r)) * K @ K
        def thick(j, k):                                # the flesh about bone j, on its way to k
            v = m.pos[m.wi[:, 0] == j] - m.joint[j]; u = unit(m.joint[k] - m.joint[j]); v = v[(v @ u > 0) & (v @ u < np.linalg.norm(m.joint[k] - m.joint[j]))]
            return float(np.median(np.linalg.norm(v - np.outer(v @ u, u), axis=1))) if len(v) else .25 * size
        def clear(o, e, r, first=0):                    # < 1: a bone from o to e with flesh r about it is in the hilt
            x = o + np.linspace(first, 1, 9)[:, None] * (e - o) - C; return np.hypot(x @ d / (wide + r), x @ n / (deep + r)).min()
        axis = unit(np.cross(d, n)); bent = []; round_ = []
        for c in fingers:
            fat = [thick(c[0], c[1]), thick(c[1], c[2])]; fat.append(fat[1] * .85)
            for k, j in enumerate(c):                   # closed until it touches
                o = m.joint[j]; end = m.joint[c[k + 1]] if k < 2 else o + unit(o - m.joint[c[1]]) * size * .8; deg = 0
                while deg < (95, 110, 80)[k] and clear(o, o + about(axis, deg + 2) @ (end - o), fat[k], .3) >= 1: deg += 2
                bent.append(deg); rotate(j, about(axis, deg * amount))
            tip = m.joint[c[2]] + unit(about(axis, bent[-1] * amount) @ unit(m.joint[c[2]] - m.joint[c[1]])) * size * .8
            round_.append(([m.joint[c[0]], m.joint[c[1]], m.joint[c[2]], tip], fat[1]))
        if thumb:                                       # the thumb closes from the other side, beside the index finger and over its end
            c = thumb[-3:]; o0 = m.joint[c].copy(); ends = [o0[1], o0[2], o0[2] + unit(o0[2] - o0[1]) * size * .75]; r = thick(c[1], c[2])
            index = np.concatenate([np.linspace(x, y, 6) for x, y in zip(round_[0][0], round_[0][0][1:])]); fat = round_[0][1]
            goal = C + n * (deep + r) + d * (.25 * wide) + a * ((index[-6:].mean(0) - C) @ a + (fat + r) * .9)
            def vec(v): g = np.linalg.norm(v); return about(v / g, g) if g > 1e-6 else np.eye(3)
            def chain(q):
                R = np.eye(3); pts = [o0[0]]; Rs = []
                for k in range(3): Rs.append(vec(q[3 * k:3 * k + 3])); R = R @ Rs[k]; pts.append(pts[-1] + R @ (ends[k] - o0[k]))
                return pts, Rs
            def bad(q):
                pts, _ = chain(q); x = np.concatenate([np.linspace(pts[k], pts[k + 1], 7)[1:] for k in range(3)])
                hit = max(0, 1.02 - clear(pts[1], pts[2], r)) + max(0, 1.02 - clear(pts[2], pts[3], r)) + max(0, 1 - clear(pts[0], pts[1], r, .5))
                near = np.linalg.norm(x[:, None] - index[None], axis=2).min(); g = np.linalg.norm(np.reshape(q, (3, 3)), axis=1)
                twist = abs(q[3:6] @ unit(ends[1] - o0[1])) + abs(q[6:9] @ unit(ends[2] - o0[2])); front = pts[3] - goal
                return (front @ front) ** .5 / size + 12 * hit + 2 * max(0, 1 - near / (.85 * (fat + r))) + (g ** 2 @ [1 / 60 ** 2, 1 / 60 ** 2, 1 / 75 ** 2]) * .12 + 3 * np.maximum(0, g / [50, 60, 75] - 1).sum() + twist * .01
            q = np.zeros(9); best = bad(q); rnd = np.random.default_rng(1)
            for step in (25, 15, 8, 4, 2, 1):
                for _ in range(700):
                    t = q + rnd.normal(0, step, 9) * (rnd.random(9) < .4); e = bad(t)
                    if e < best: q, best = t, e
            pts, Rs = chain(q); R = np.eye(3)
            for k, j in enumerate(c): rotate(j, R @ vec(q[3 * k:3 * k + 3] * amount) @ R.T); R = R @ vec(q[3 * k:3 * k + 3] * amount)
            print(f'  thumb: end {np.linalg.norm(pts[3] - goal):.1f} from its place, bent {np.linalg.norm(np.reshape(q, (3, 3)), axis=1).round()}')
        held[s] = (a, d, C, n)
        print(f'  {"left" if s == "_l" else "right"} hand closed around a hilt; fingers bent {bent}')
    return held


def under(m, i, j):
    while i >= 0:
        i = m.parent[i]
        if i == j: return True
    return False


FRAME = {}                                             # the first mesh's facing and size, for others on the same skeleton


def fit(m, got, ch, opt, stretch=(), worn=()):
    held = grip(m, got, opt.curl, opt.hilt) if opt.curl else {}
    J = m.joint; b = {k: J[i] for k, i in got.items()}
    # The game's head turns at the middle of the neck, just under the chin.
    if 'neck' in b: b['head'] = b['neck'] + (b['head'] - b['neck']) * .35
    # The model's own ahead / up / left.
    up = unit(b['head'] - (b['thigh_l'] + b['thigh_r']) / 2); left = b['thigh_l'] - b['thigh_r']; left = unit(left - up * (left @ up))
    ahead = np.cross(up, left)
    toe = b['toe_l'] - b['foot_l'] + b['toe_r'] - b['foot_r'] if 'toe_l' in b and 'toe_r' in b else None
    if toe is None:                                    # no toes: the feet's skin reaches further ahead than behind
        f = np.isin(m.wi[:, 0], [got['foot_l'], got['foot_r']]); toe = m.pos[f].mean(0) - (b['foot_l'] + b['foot_r']) / 2 if f.any() else ahead
    if ahead @ toe < 0: ahead = -ahead
    E = np.stack([ahead, up, left])
    if FRAME.get('names') == m.names: E = FRAME['E']
    c = (b['thigh_l'] + b['thigh_r']) / 2
    pos = (m.pos - c) @ E.T; b = {k: E @ (v - c) for k, v in b.items()}; joints = (J - c) @ E.T
    dst = {k: np.array(v, float) for k, v in zip(BONES, ch['joints'])}
    follow = np.zeros(len(pos), bool)
    for x in stretch:                                  # clothes cut shorter than the original's: longer below a height
        v = np.zeros(len(pos), bool); v[m.tris[np.isin(m.mat, x['materials'])]] = True; v &= pos[:, 1] < x['below']
        pos[v, 1] = x['below'] + (pos[v, 1] - x['below']) * x['by']
        if x.get('legs'): follow |= v
    sole = FRAME['sole'] if FRAME.get('names') == m.names else pos[:, 1].min(); mid = (dst['thigh_l'] + dst['thigh_r']) / 2
    size = (dst['head'][1] - dst['foot_l'][1] + ch['sole']) / (b['head'][1] - sole)         # overall, neck to sole
    print(f"  facing found; {(b['head'][1] - sole):.4g} units neck to sole, overall scale {size:.4g}")
    W = size * opt.width; own = {}; again = FRAME.get('names') == m.names; FRAME.update(names=m.names, E=E, sole=sole)
    def put(name, o_src, o_dst, d_src, d_dst, lo=.4, hi=1.8):
        R = turn(d_src, d_dst); a = unit(d_dst); along = np.linalg.norm(d_dst) / max(np.linalg.norm(d_src), 1e-9); along = float(np.clip(along, size * lo, size * hi))
        d, w = opt.build.get(name.split('_')[0], (1, 1)); Q = np.eye(3) - np.outer(a, a)                # (front to back, side to side)
        S = Q @ np.diag([W * d, W * (d + w) / 2, W * w]) @ Q + along * np.outer(a, a); own[name] = (S @ R, np.asarray(o_src, float), o_dst, np.linalg.inv(S) @ R)
        if not again: print(f'  {name:11s} length x{along / size:.2f}')
    # The game's upper body turns at the waist, a model's chest bone sits higher: the same place on both is used, or the
    # chest would be drawn out and the belly pressed together.
    up = np.array([0, opt.raise_hips, 0]); b['chest'] = b['head'] * (dst['chest'][1] - mid[1] - up[1]) / (dst['head'][1] - mid[1] - up[1])
    put('hips', [0, 0, 0], mid + up, b['chest'], dst['chest'] - mid - up)
    put('chest', b['chest'], dst['chest'], b['head'] - b['chest'], dst['head'] - dst['chest'])
    for s in '_l', '_r':
        for a, z in (('upperarm', 'forearm'), ('forearm', 'hand'), ('thigh', 'shin'), ('shin', 'foot')):
            if a == 'upperarm':                        # hung in the model's own socket, which is not where the game's is
                A, o, d, _ = own['chest']; seat = (A @ (b[a + s] - o) + d - dst[a + s]) * np.asarray(opt.shoulders); dst[a + s] = dst[a + s] + seat
                if not again: FRAME['seat' + s] = seat / UNIT; print(f'  shoulder{s} moved by {seat.round(1)}')
            put(a + s, b[a + s], dst[a + s], b[z + s] - b[a + s], dst[z + s] - dst[a + s])
        own['shoulder' + s] = own['upperarm' + s]
        if not again: FRAME['arm' + s] = unit(b['forearm' + s] - b['upperarm' + s])
        R = turn(b['hand' + s] - b['forearm' + s], [0, -1, 0]); own['hand' + s] = (size * opt.hands * R, b['hand' + s], dst['hand' + s], R)
        if s in held and 'grip' in ch:                 # turned and moved so that the hilt of the original lies in it
            line, through = np.array(ch['grip'][s[1:]][1], float), np.array(ch['grip'][s[1:]][0], float); line = unit(line)
            a, d, C, n = E @ held[s][0], E @ held[s][1], E @ (held[s][2] - c), E @ held[s][3]
            down = unit(np.array([0, -1, 0]) - line * -line[1]); A = np.stack([a, d, np.cross(a, d)]); G = np.stack([line, down, np.cross(line, down)]); R2 = G.T @ A
            S = size * opt.hands * R2; at = through - S @ (C - b['hand' + s]); at = at - line * (at @ line)              # (anywhere along the hilt will do: nearest the wrist)
            own['hand' + s] = (S, b['hand' + s], dst['hand' + s] + at, R2)
            if not again: FRAME['grip' + s] = np.stack([(through - line * (through @ line)) / UNIT, line])
            print(f"  hand{s} turned {np.degrees(np.arccos(np.clip((np.trace(R2 @ R.T) - 1) / 2, -1, 1))):.0f} degrees and moved {np.linalg.norm(at):.1f} to the hilt; palm faces {(R2 @ n).round(1)}")
        tall = b['foot' + s][1] - sole; d = b['toe' + s] - b['foot' + s] if 'toe' + s in b else np.array([1., 0, 0]); R = turn([d[0], 0, d[2]], [1, 0, 0])
        S = np.diag([size * opt.feet, ch['sole'] / tall if tall > 0 else size, size * opt.feet]); own['foot' + s] = (S @ R, b['foot' + s], dst['foot' + s], np.linalg.inv(S) @ R)
    own['head'] = (size * opt.head * np.eye(3), b['head'], dst['head'], np.eye(3))
    if not again: FRAME['head'] = own['head'][0] @ E
    # Every bone follows the nearest one above it that the game has.
    index = {got[k]: BONES.index(k) for k in BONES}; to = []
    for i, p in enumerate(m.parent):
        j = i
        while j >= 0 and j not in index: j = m.parent[j]
        to.append(index[j] if j >= 0 else 0)
        for s in '_l', '_r':                           # helper bones about the shoulder: halfway between chest and arm (SHOULDER)
            if i not in index and to[-1] == BONES.index('chest') and np.linalg.norm(joints[i] - b['upperarm' + s]) < .02 * (b['head'][1] - sole): to[-1] = SHOULDER[s]
    to = np.array(to); known = np.array([i in index for i in range(len(to))])
    n = len(pos); w = np.zeros((n, SHOULDER['_r'] + 1))
    for k in range(4): np.add.at(w, (np.arange(n), to[m.wi[:, k]]), m.ww[:, k])
    # Clothes hanging from the hips would stay stiff with them while the legs step out through them: they go with the legs.
    loose = sum(m.ww[:, k] * (~known[m.wi[:, k]] & (to[m.wi[:, k]] == 0)) for k in range(4))
    loose = np.maximum(loose, follow)
    knee = (b['shin_l'][1] + b['shin_r'][1]) / 2; hip = 0.0; leg = hip - knee
    drape = np.minimum(loose, w[:, 0]) * ramp(-pos[:, 1], 0, leg * .35)
    half = abs(b['thigh_l'][2])                        # (a coat's tail hangs in one piece: its middle stays with the hips)
    drape *= 1 - .6 * follow * ramp(-pos[:, 0], 0, half / 2) * (1 - ramp(np.abs(pos[:, 2]), half / 2, half * 2))
    if drape.max() > 0:
        L = ramp(pos[:, 2], -half, half); low = ramp(knee - pos[:, 1], -leg * .25, leg * .25)
        w[:, 0] -= drape
        for s, f in (('_l', L), ('_r', 1 - L)):
            w[:, BONES.index('thigh' + s)] += drape * f * (1 - low); w[:, BONES.index('shin' + s)] += drape * f * low
        print(f'  {int((drape > .5).sum())} vertices of hanging clothes follow the legs')
    # Skin that is part the chest's and part the arm's goes with the bone halfway: it doesn't pinch when the arm turns.
    for s in '_l', '_r':
        C, A = BONES.index('chest'), BONES.index('upperarm' + s); both = np.minimum(w[:, C], w[:, A]); w[:, C] -= both; w[:, A] -= both; w[:, SHOULDER[s]] += 2 * both
    # Clothes over the shoulder move with the skin right under them, or it would come through.
    for x in worn:
        vs, vc = np.unique(m.tris[np.isin(m.mat, x['skin'])]), np.unique(m.tris[np.isin(m.mat, x['cloth'])]); cols = [BONES.index('upperarm_l'), BONES.index('upperarm_r'), SHOULDER['_l'], SHOULDER['_r']]
        for i in range(0, len(vc), 256):
            v = vc[i:i + 256]; d = np.linalg.norm(pos[v][:, None] - pos[vs][None], axis=2); near = np.argsort(d, axis=1)[:, :8]; dn = np.take_along_axis(d, near, 1); k = 1 / (dn + .1); k /= k.sum(1, keepdims=True)
            f = (1 - ramp(dn[:, 0], x['within'] / 2, x['within'])) * ramp(pos[v, 1], b['upperarm_l'][1] - x['down'], b['upperarm_l'][1]); a = (w[vs[near]][:, :, cols] * k[..., None]).sum(1) * f[:, None]
            own_ = w[v][:, cols] * (1 - f[:, None]); rest = w[v].copy(); rest[:, cols] = 0; rest *= ((1 - a.sum(1) - own_.sum(1)) / np.maximum(rest.sum(1), 1e-9))[:, None]; rest[:, cols] = a + own_; w[v] = np.maximum(rest, 0) / np.maximum(rest, 0).sum(1, keepdims=True)
    if m.nrm is None:
        nrm = smooth(pos, m.tris); out = ((nrm * (pos - pos.mean(0))).sum(1) > 0).mean(); nrm = nrm if out > .5 else -nrm; FRAME['turned'] = out <= .5
    else: nrm = m.nrm @ E.T
    P, N = np.zeros((n, 3)), np.zeros((n, 3))
    for i, k in [*enumerate(BONES), *((i, 'shoulder' + s) for s, i in SHOULDER.items())]:
        A, o, d, B = own[k]; P += w[:, i:i + 1] * ((pos - o) @ A.T + d); N += w[:, i:i + 1] * (nrm @ B.T)
    N /= np.maximum(np.linalg.norm(N, axis=1, keepdims=True), 1e-9)
    if opt.girth in native.ARMS:                       # arms as thick as the original's
        much = w[:, [BONES.index(k + s) for k in ('upperarm', 'forearm') for s in ('_l', '_r')] + [SHOULDER['_l'], SHOULDER['_r']]].sum(1); probe = much > .97
        if worn: only = np.zeros(n, bool); only[m.tris[np.isin(m.mat, worn[0]['skin'])]] = True; probe &= only
        if 'girth' not in FRAME: FRAME['girth'] = native.arms(opt.girth, P, probe); print('  arms: broader by up to x%.2f (depth), x%.2f (width)' % tuple(FRAME['girth'][:, 3:5].max(0)))
        P, N = native.fill(P, N, much, FRAME['girth'], 0.)
    order = np.argsort(-w, axis=1)[:, :4]; ww = np.take_along_axis(w, order, 1); ww /= ww.sum(1, keepdims=True)
    q = np.floor(ww * 255 + .5).astype(int); q[:, 0] += 255 - q.sum(1)
    return P, N, order, q


# ---- expressions -----------------------------------------------------------------------------------------------------
def pose_face(m, moves, frame):
    """The mesh's points with the bones of the face moved. moves: {bone name without its side: [out, up, ahead, turn]},
    model's units and degrees (turn: about the left-right axis through the bone named after it, or itself: forehead
    towards chin); "L_x" or "R_x" moves one side only and goes before "x"."""
    out, up, ahead = frame; n = len(m.names); A = [None] * n
    for i in range(n):
        R, t = np.eye(3), np.zeros(3); name = m.names[i]; bare = re.sub('^[LRC]_', '', name); mv = moves.get(name, moves.get(bare))
        if mv:
            sgn = 1 if name[0] == 'L' else -1 if name[0] == 'R' else 0; pivot = m.joint[m.names.index(name[:2] + mv[4])] if len(mv) > 4 else m.joint[i]
            a = np.radians(mv[3]); x = out; K = np.array([[0, -x[2], x[1]], [x[2], 0, -x[0]], [-x[1], x[0], 0]]); R = np.eye(3) + np.sin(a) * K + (1 - np.cos(a)) * K @ K
            if (R @ ahead) @ up > 0 and mv[3] > 0 or (R @ ahead) @ up < 0 and mv[3] < 0: R = R.T
            t = out * mv[0] * sgn + up * mv[1] + ahead * mv[2] + pivot - R @ pivot
        p = m.parent[i]; A[i] = (R, t) if p < 0 else (A[p][0] @ R, A[p][0] @ t + A[p][1])
    RR, TT = np.array([a[0] for a in A]), np.array([a[1] for a in A]); P = np.zeros_like(m.pos)
    for k in range(4): P += m.ww[:, k:k + 1] * (np.einsum('nij,nj->ni', RR[m.wi[:, k]], m.pos) + TT[m.wi[:, k]])
    return P


# ---- what he carries --------------------------------------------------------------------------------------------------
CARRIED = {'sword': 15, 'scabbard': 16, 'charm': 17}


def carried(m, kind, how, parity):
    """A sword, scabbard or gourd in a frame of its own: X along it from the guard, mouth or neck, Y to its spine (sword),
    upper side as worn (scabbard); a gourd is 1 long. In the games' units."""
    p = m.pos; x = unit(np.array(how['along'], float)); y = np.array(how['up'], float); y = unit(y - x * (y @ x)); z = np.cross(x, y) * parity
    o = np.array(how['from'], float); q = np.stack([(p - o) @ x, (p - o) @ y, (p - o) @ z], 1); T = np.stack([x, y, z])
    k = how.get('thick', 1.0)
    if kind == 'sword':
        ahead = q[:, 0] > 0; tip = q[:, 0].argmax(); lean = q[tip, 1] / q[tip, 0] * how.get('straighten', 0)
        q[:, 1] -= np.maximum(q[:, 0], 0) * lean; q[:, 0] *= np.where(ahead, how['blade'] / q[:, 0].max(), how['hilt'] / -q[:, 0].min()); q[:, 1:] *= k
    else: q *= np.array([how['length'], k, k]) / [np.ptp(q[:, 0]) if kind == 'charm' else q[:, 0].max(), 1, 1]
    return q, (np.zeros_like(q) if m.nrm is None else m.nrm @ T.T)


def smooth(pos, tris):
    """Normals of a mesh without any, facing outwards"""
    key = np.unique(np.round(pos / np.ptp(pos) * 1e5).astype(int), axis=0, return_inverse=True)[1].reshape(-1)
    f = np.cross(pos[tris[:, 1]] - pos[tris[:, 0]], pos[tris[:, 2]] - pos[tris[:, 0]]); a = np.zeros((key.max() + 1, 3))
    for k in range(3): np.add.at(a, key[tris[:, k]], f)
    return a[key]


# ---- textures -------------------------------------------------------------------------------------------------------
def find_texture(name, folders):
    files = {}
    for d in folders:
        for r, _, fs in os.walk(d):
            for f in fs: files.setdefault(f.lower(), os.path.join(r, f))
    def image(stem):
        for e in ('.png', '.tga', '.dds', '.jpg', '.bmp'):
            if stem.lower() + e in files: return files[stem.lower() + e]
    for e in ('.mat', '.props.txt'):                    # what UModel writes beside a material
        if name.lower() + e in files:
            t = open(files[name.lower() + e], errors='replace').read(); r = re.search(r'(?im)^\s*Diffuse\s*=\s*(\S+)', t) or \
                re.search(r"(?is)(?:base_?colou?r|diffuse|albedo)[^=\n]*.{0,200}?Texture2D'[^']*?\.([^'.]+)'", t)
            if r and image(r.group(1)): return image(r.group(1))
    core = re.sub(r'^(mi|m|mat|t)_', '', name.lower()); core = re.sub(r'_(inst|mat|mi)$', '', core); hits = []
    for f, p in files.items():
        s, e = os.path.splitext(f)
        if e not in ('.png', '.tga', '.dds', '.jpg', '.bmp'): continue
        k = re.search(r'_(d|c|bc|col|color|colour|diff|dif|diffuse|albedo|basecolor|base_color)\d*$', s)
        if core in s or (k and re.sub(r'^t_', '', s[:k.start()]) in core): hits.append((not k, abs(len(s) - len(core)), p))
    return min(hits)[2] if hits else None


def noted(name, folders):
    """Whether UModel wrote notes on the material. Its games keep shading data in alpha, so it isn't taken for holes then."""
    return any(f.lower() == name.lower() + '.props.txt' for d in folders for _, _, fs in os.walk(d) for f in fs)


# ---- his colours: which part of the picture follows which of the game's --------------------------------------------------
AREAS = ['skin', 'light', 'dark', 'wraps', 'sash', 'gold', 'hilt', 'gourd', 'saya', 'cord', '', '']      # (light, dark: of the clothes)


def areas(im, rules):
    """How far each texel belongs to each area (12 channels, half the size). A rule: the area, the UV boxes it lies in, and
    what the texel must look like (lum 0-255, sat 0-1, hue 0-360, warm: red less blue); the first that fits counts."""
    a = np.asarray(im)[..., :3].astype(np.float32); h, w = a.shape[:2]; top, low = a.max(-1), a.min(-1); d = np.maximum(top - low, 1e-6)
    lum = a @ np.float32([.299, .587, .114]); sat = (top - low) / np.maximum(top, 1); r, g, b = a[..., 0], a[..., 1], a[..., 2]
    hue = np.where(top == r, (g - b) / d % 6, np.where(top == g, (b - r) / d + 2, (r - g) / d + 4)) * 60
    out = np.zeros((h, w, 12), np.float32); free = np.ones((h, w), bool)
    for x in rules:
        inside = np.zeros((h, w), bool)
        for u0, v0, u1, v1 in x['boxes']: inside[int(v0 * h):int(v1 * h), int(u0 * w):int(u1 * w)] = True
        for v, k in ((lum, 'lum'), (sat, 'sat'), (hue, 'hue'), (r - b, 'warm')):
            if k in x: lo, hi = x[k]; inside &= (v >= lo) & (v <= hi) if lo <= hi else (v >= lo) | (v <= hi)
        inside &= free; free &= ~inside
        if x['area'] in AREAS: out[inside, AREAS.index(x['area'])] = 1
    h, w = h // 2 * 2, w // 2 * 2
    return ((out[:h:2, :w:2] + out[1:h:2, :w:2] + out[:h:2, 1:w:2] + out[1:h:2, 1:w:2]) * 63.75).astype(np.uint8)


# ---- a second look: torn clothes, scars ----------------------------------------------------------------------------------
def places(P, uv, tris, size):
    """Where on the upright figure each texel is (NaN: nowhere), a little beyond the edges too"""
    w, h = size; out = np.full((h, w, 3), np.nan, np.float32); grow = .8
    for t in tris:
        q = uv[t] * (w, h) - .5; x0, y0 = np.floor(q.min(0) - 1).astype(int); x1, y1 = np.ceil(q.max(0) + 2).astype(int); x0, y0 = max(x0, 0), max(y0, 0); x1, y1 = min(x1, w), min(y1, h)
        a, b, c = q; D = (b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1])
        if x0 >= x1 or y0 >= y1 or abs(D) < 1e-6: continue
        X, Y = np.meshgrid(np.arange(x0, x1), np.arange(y0, y1))
        u = ((X - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (Y - a[1])) / D; v = ((b[0] - a[0]) * (Y - a[1]) - (X - a[0]) * (b[1] - a[1])) / D
        e = grow * np.array([np.hypot(*(c - b)), np.hypot(*(c - a)), np.hypot(*(b - a))]) / abs(D); m = (1 - u - v >= -e[0]) & (u >= -e[1]) & (v >= -e[2])
        here = P[t[0]] + u[..., None] * (P[t[1]] - P[t[0]]) + v[..., None] * (P[t[2]] - P[t[0]]); out[y0:y1, x0:x1][m] = here[m]
    return out


def tatter(deg, teeth, seed):
    """A torn edge round the body: how deep (0-1) it is torn at each angle"""
    r = np.random.default_rng(seed); at = np.sort(r.uniform(-180, 180, teeth)); deep = r.uniform(.15, 1, teeth) ** 1.5; x, y = [], []
    for a, b, d in zip(at, np.append(at[1:], at[0] + 360), deep): m = a + (b - a) * r.uniform(.25, .75); x += [a, m]; y += [0, d]
    return np.interp(deg, x, y, period=360)


def tear(P, x):
    """Which of the places a cut takes away: those between two heights, each given by angle (0 ahead, 90 his left), torn;
    or those farther out to the sides than "wider" """
    deg = np.degrees(np.arctan2(P[..., 2], P[..., 0])); line = lambda t: np.interp(deg, [a for a, _ in t], [y for _, y in t], period=360)
    seed = x.get('seed', 1); n = x.get('teeth', 40); fine = x.get('fray', 1.5) * tatter(deg, n * 5, seed + 7)
    lo = line(x['from']) - x.get('down', 0) * tatter(deg, n, seed) - fine if 'from' in x else -1e9
    hi = line(x['to']) + x.get('up', 0) * tatter(deg, n, seed + 1) + fine if 'to' in x else 1e9
    out = (P[..., 1] > lo) & (P[..., 1] < hi)
    if 'wider' in x:
        h = P[..., 1] * 4 + np.where(P[..., 0] > 0, 0, 180) + np.where(P[..., 2] > 0, 0, 90)
        out &= np.abs(P[..., 2]) > np.interp(P[..., 1], *zip(*x['wider'])) - x.get('in', 0) * tatter(h, n, seed + 2) - x.get('fray', 1.5) * tatter(h, n * 3, seed + 3)
    return out


def wing(P, wi, ww, under, skin, s, x):
    """Ragged cloth over a shoulder that the model doesn't have: a sheet from the coat outwards, round the arm hole from the
    front over the top to the back. It lies clear of what is under it; its outer part moves with the skin there.
    s: 1 his left, -1 his right. reach: [angle from the top, how far out], lift: how far above the shoulder at its edge."""
    m, n = 220, 12; A = np.array([x['round'][0], x['round'][1]]); ang = np.linspace(-x['to'][0], x['to'][1], m)      # (behind is negative)
    Q = P[under]; Q = Q[Q[:, 2] * s > x['from'] - 6]; a = np.degrees(np.arctan2(Q[:, 0] - A[0], Q[:, 1] - A[1])); r = np.hypot(Q[:, 0] - A[0], Q[:, 1] - A[1]); z = Q[:, 2] * s
    deep = tatter(ang, x['teeth'], x['seed'] + s) * x['torn'] + tatter(ang, x['teeth'] * 4, x['seed'] + 5 + s) * x['torn'] * .3
    out = np.interp(np.abs(ang), *zip(*x['reach'])) - deep; t = np.linspace(0, 1, n); Z = x['from'] + (out[:, None] - x['from']) * t
    wrap = np.zeros((m, n))
    for i in range(m):
        d = np.abs((a - ang[i] + 180) % 360 - 180) < 6
        for k in range(n):
            near = d & (np.abs(z - Z[i, k]) < 2.5); wrap[i, k] = np.quantile(r[near], .9) if near.any() else 0
    for k in range(1, n): wrap[:, k] = np.maximum(wrap[:, k], wrap[:, k - 1] * .97)       # (it spans hollows, and falls off slowly past the edge)
    soft = np.ones(15) / 15; wrap = np.stack([np.convolve(np.pad(wrap[:, k], 7, 'edge'), soft, 'valid') for k in range(n)], 1)
    top = np.maximum(np.cos(np.radians(ang)), 0)[:, None] ** .7; clear = x['clear'] * (2.2 * ramp(t, 0, .25) - 1.2)      # (it comes out of the coat)
    rad = np.maximum(wrap + clear, (wrap[:, :1] + clear + x['lift'] * t ** 1.5) * top); rad = np.stack([np.convolve(np.pad(q, 2, 'edge'), np.array([1, 2, 3, 2, 1]) / 9, 'valid') for q in rad])
    rad += 1.1 * t * np.sin(np.radians(ang) * 11 + s)[:, None]                                # folds
    c, q = np.sin(np.radians(ang))[:, None], np.cos(np.radians(ang))[:, None]; V = np.stack([A[0] + rad * c, A[1] + rad * q, Z * s], -1).reshape(-1, 3)
    g = np.arange(m * n).reshape(m, n); f = np.concatenate([np.stack([g[:-1, :-1], g[1:, :-1], g[1:, 1:]], -1).reshape(-1, 3), np.stack([g[:-1, :-1], g[1:, 1:], g[:-1, 1:]], -1).reshape(-1, 3)])
    N = smooth(V, f); away = V - np.array([A[0], A[1], 0]) * [1, 1, 0] - V * [0, 0, 1]; N *= np.sign((N * away).sum(1, keepdims=True)); N /= np.maximum(np.linalg.norm(N, axis=1, keepdims=True), 1e-9)
    u0, v0, u1, v1 = x['cloth']; uv = np.stack([u0 + (u1 - u0) * np.repeat(np.linspace(0, 1, m), n), v0 + (v1 - v0) * np.tile(t, m)], 1)
    W = np.zeros((len(V), 20)); S = P[skin]
    for i in range(0, len(V), 128):
        d = np.linalg.norm(V[i:i + 128, None] - S[None], axis=2); near = np.argpartition(d, 12, axis=1)[:, :12]
        for k in range(4): np.add.at(W, (np.arange(i, i + len(d))[:, None], wi[skin[near], k]), ww[skin[near], k] / 255 / 12)
    much = np.tile(ramp(t, .15, .8), m)[:, None] * x.get('follow', 1); W *= much; W[:, 1] += 1 - much[:, 0]
    o = np.argsort(-W, axis=1)[:, :4]; w = np.take_along_axis(W, o, 1); w = np.floor(w / w.sum(1, keepdims=True) * 255 + .5).astype(int); w[:, 0] += 255 - w.sum(1)
    return V, N, uv, o, w, f


def trousers(P, N, uv, W, tris, x):
    """Wide trousers in one piece hang from a low seam, and between legs that step apart they make an arch. The original's are a
    closed cone to each leg, up to the crotch, that reach past the middle into each other. So: cut along the middle from
    crotch to seam, each half given an inner side, and all of it near the middle moved with its own leg.
    W: weights, a column to a bone. over: how far a leg reaches past the middle, from crotch down to knee."""
    top, seam, over, knee = x['crotch'], x['seam'], x['over'], x['knee']; out = []; base = 0
    A = np.concatenate([P, N, uv, W], 1); t = A[tris]
    for s, thigh, shin, o_thigh, o_shin in ((1, 9, 10, 12, 13), (-1, 12, 13, 9, 10)):
        got = []; line = []; low = t[:, :, 1].max(1) < seam; mid = (t[:, :, [8 + thigh, 8 + shin]].sum(2) - t[:, :, [8 + o_thigh, 8 + o_shin]].sum(2)).mean(1)
        got.append(t[(low & (mid > 0)) | (~low & ((t[:, :, 2] * s).min(1) >= 0))])
        for q in t[~low & ((t[:, :, 2] * s).min(1) < 0) & ((t[:, :, 2] * s).max(1) > 0)]:
            z = q[:, 2] * s; poly = []; cut = []
            for a in range(3):
                b = (a + 1) % 3
                if z[a] >= 0: poly.append(q[a])
                if (z[a] >= 0) != (z[b] >= 0): c = q[a] + (q[b] - q[a]) * (z[a] / (z[a] - z[b])); c[2] = 0; poly.append(c); cut.append(c)
            got += [np.stack([poly[0], poly[k], poly[k + 1]])[None] for k in range(1, len(poly) - 1)]; line += cut
        flat = np.concatenate(got); line += [q for q in flat.reshape(-1, flat.shape[2]) if abs(q[2]) < 1e-3 and q[1] > seam]
        line = np.array(line); line = line[(line[:, 1] <= top + 6) & (line[:, 1] >= seam - 1)]; bottom = line[np.argmin(line[:, 1])]; front, back = (line[(line[:, 0] - bottom[0]) * d >= 0] for d in (1, -1))
        front, back = (e[np.argsort(e[:, 1])] for e in (front, back)); m, n = 36, 15; y = np.linspace(top, bottom[1], m)
        F, B = (np.stack([np.interp(y, e[:, 1], e[:, c]) for c in range(e.shape[1])], 1) for e in (front, back)); th = np.linspace(0, np.pi, n); k = (.5 + .5 * np.cos(th))[None, :, None]
        G = F[:, None] * k + B[:, None] * (1 - k); G[..., 2] = -s * x['round'] * np.sin(th) * ramp(top - y, 0, 10)[:, None] * (1 - ramp(top - y, .7 * (top - bottom[1]), top - bottom[1]))[:, None]
        G[..., 3] = np.cos(th); G[..., 4] = -.2; G[..., 5] = -s * np.sin(th); G[..., 6] = (.02 + .46 * np.arange(n) / (n - 1)) + .5 * (s < 0); G[..., 7] = (.02 + .96 * np.arange(m) / (m - 1))[:, None]
        g = np.arange(m * n).reshape(m, n); fan = np.concatenate([np.stack([g[:-1, :-1], g[1:, :-1], g[1:, 1:]], -1).reshape(-1, 3), np.stack([g[:-1, :-1], g[1:, 1:], g[:-1, 1:]], -1).reshape(-1, 3)])
        v, i = np.unique(flat.reshape(-1, flat.shape[2]), axis=0, return_inverse=True); v = np.concatenate([v, G.reshape(-1, flat.shape[2])]); f = np.concatenate([i.reshape(-1, 3), fan + len(v) - m * n])
        w = v[:, 8:]; z = v[:, 2] * s; h = v[:, 1]; much = ramp(top - h, 0, x['within']) * (1 - ramp(z, 22, 45))      # its own leg's, whatever it was
        for a, b in ((0, thigh), (o_thigh, thigh), (o_shin, shin)): d = w[:, a] * much; w[:, a] -= d; w[:, b] += d
        v[:, 2] -= s * over * ramp(top - h, 0, x['within']) * (1 - ramp(-h, -knee - 25, -knee + 20)) * np.clip(1 - np.maximum(z, 0) / 24, 0, 1)
        axis = np.array([(front[:, 0].mean() + back[:, 0].mean()) / 2, 0, s * x['axis']]); out_ = (v[:, :3] - axis) * [1, 0, 1]; out_ /= np.maximum(np.linalg.norm(out_, axis=1, keepdims=True), 1e-9)      # lit as the cone it is, without the old seam's folds
        much = (ramp(top - h, 0, 14) * (1 - ramp(-h, -knee, -knee + 30)) * (1 - ramp(z, 14, 34)))[:, None]; v[:, 3:6] = v[:, 3:6] * (1 - much) + out_ * much
        o = np.argsort(-w, axis=1)[:, :4]; q = np.take_along_axis(w, o, 1); q = np.floor(q / q.sum(1, keepdims=True) * 255 + .5).astype(int); q[:, 0] += 255 - q.sum(1)
        if s > 0 and x.get('gusset'):                  # a strip under the crotch, held by both thighs: it rounds off the point between them
            a, b = np.meshgrid(np.linspace(0, np.pi, 25), np.linspace(-1, 1, 25), indexing='ij'); low = top + 2 - x['gusset']; g = np.arange(625).reshape(25, 25)
            y = top + 2 - (top + 2 - low + 16 * b ** 2) * np.sin(a); f0, b0 = (np.interp(y, e[:, 1], e[:, 0]) for e in (front, back)); c0, r0 = (f0 + b0) / 2, (f0 - b0) / 2 - 1
            p = np.stack([c0 + r0 * np.sign(np.cos(a)) * np.abs(np.cos(a)) ** .6, y, b * x['wide']], -1).reshape(-1, 3); fa = np.concatenate([np.stack([g[:-1, :-1], g[1:, :-1], g[1:, 1:]], -1).reshape(-1, 3), np.stack([g[:-1, :-1], g[1:, 1:], g[:-1, 1:]], -1).reshape(-1, 3)])
            nn = smooth(p, fa); nn *= np.sign((nn * (p - [0, top + 2, 0])).sum()); e = np.zeros((625, v.shape[1])); e[:, :3] = p; e[:, 3:6] = nn / np.maximum(np.linalg.norm(nn, axis=1, keepdims=True), 1e-9)
            e[:, 6] = (.02 + .46 * a / np.pi).ravel(); e[:, 7] = np.clip(.02 + .96 * (top - y) / (top - bottom[1]), .02, .98).ravel(); left = (255 * (.5 + .5 * b) + .5).astype(int).ravel()
            f = np.concatenate([f, fa + len(v)]); v = np.concatenate([v, e]); o = np.concatenate([o, np.tile([9, 12, 0, 0], (625, 1))]); q = np.concatenate([q, np.stack([left, 255 - left, 0 * left, 0 * left], 1)])
        out.append((v[:, :3], v[:, 3:6] / np.maximum(np.linalg.norm(v[:, 3:6], axis=1, keepdims=True), 1e-9), v[:, 6:8], o, q, f, len(i.reshape(-1, 3)), F[:, 6:8], B[:, 6:8]))
    return out


def inner_sides(im, edges, cloth):
    """A picture for the inner sides of both legs: from the colours along their front edge to those along the back, with the weave
    of a plain piece of the same cloth. edges: for each leg the front and the back edge's places in im."""
    a = np.asarray(im).astype(np.float32)[..., :3]; h, w = a.shape[:2]; n = 256; out = np.zeros((n, 2 * n, 4), np.float32); out[..., 3] = 255
    u0, v0, u1, v1 = cloth; p = a[int(v0 * h):int(v1 * h), int(u0 * w):int(u1 * w)]; p = p - p.mean((0, 1)); p = np.concatenate([p, p[::-1]]); p = np.concatenate([p, p[:, ::-1]], 1); p = np.tile(p, (n // p.shape[0] + 1, n // p.shape[1] + 1, 1))[:n, :n]
    for i, two in enumerate(edges):
        rows = []
        for uv in two:
            t = (np.linspace(0, 1, n) - .02) / .96 * (len(uv) - 1); q = np.stack([np.interp(t, np.arange(len(uv)), uv[:, c]) for c in (0, 1)], 1)
            c = np.mean([a[np.clip((q[:, 1] * h).astype(int) + dy, 0, h - 1), np.clip((q[:, 0] * w).astype(int) + dx, 0, w - 1)] for dy in range(-3, 4) for dx in range(-3, 4)], 0); c = np.stack([np.convolve(np.pad(c[:, j], 8, 'edge'), np.ones(17) / 17, 'valid') for j in range(3)], 1); rows.append(c)
        k = (.5 + .5 * np.cos(np.linspace(0, np.pi, n)))[None, :, None]; out[:, i * n:(i + 1) * n, :3] = rows[0][:, None] * k + rows[1][:, None] * (1 - k) + p
    return Image.fromarray(out.clip(0, 255).astype(np.uint8))


def scar(a, P, x):
    """A scar along points on the figure ([height, to his left], seen from ahead): a line with a shade beside it, thinner to its ends"""
    pts = np.array(x['points'], np.float32); best = np.full(P.shape[:2], 1e9, np.float32); along = np.zeros_like(best); total = np.linalg.norm(np.diff(pts, axis=0), axis=1).sum(); at = 0
    Q = np.nan_to_num(np.where(P[..., :1] > x.get('ahead', 0), P[..., 1:], np.nan), nan=1e6); rough = x.get('rough', .25)
    Q = Q + rough * np.sin(Q[..., ::-1] * 3.1 + 1) + rough * .6 * np.sin(Q[..., ::-1] * 7.7)
    for p, q in zip(pts, pts[1:]):
        L = np.linalg.norm(q - p); t = np.clip((Q - p) @ (q - p) / L ** 2, 0, 1); d = np.linalg.norm(Q - p - t[..., None] * (q - p), axis=-1); k = d < best; best[k] = d[k]; along[k] = (at + t[k] * L) / total; at += L
    r = np.random.default_rng(int(abs(pts).sum())); wide = x.get('width', .5) * (np.sin(np.pi * np.clip(along, .04, .96)) ** .6) * np.interp(along, np.linspace(0, 1, 14), r.uniform(.7, 1.3, 14))
    core = np.clip(1.5 - best / np.maximum(wide, .05), 0, 1)[..., None]; edge = np.clip(1.3 - best / np.maximum(wide * 2.6, .1), 0, 1)[..., None]
    a[..., :3] = a[..., :3] * (1 - edge * .35 * np.float32([.6, 1, 1])); a[..., :3] = a[..., :3] * (1 - core * x.get('strength', .85)) + np.float32(x['colour']) * core * x.get('strength', .85)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    here = os.path.dirname(os.path.abspath(__file__))
    ap.add_argument('--character', required=True); ap.add_argument('--mesh', action='append', default=[]); ap.add_argument('--folder', help='an export of a whole character that characters.json has a recipe for')
    ap.add_argument('--textures', action='append', default=[]); ap.add_argument('--out'); ap.add_argument('--list', action='store_true')
    ap.add_argument('--bone', action='append', default=[], help='chest=NAME'); ap.add_argument('--texture', action='append', default=[], help='MATERIAL=FILE, or MATERIAL=none to leave it out')
    for k in ('width', 'head', 'hands', 'feet', 'brightness', 'saturation'): ap.add_argument('--' + k, type=float)
    ap.add_argument('--curl', type=float, default=1.0, help='how far to close the hands (0 = as they are)')
    ap.add_argument('--holes', action='append', default=[], help='MATERIAL whose alpha means holes')
    ap.add_argument('--texture-size', type=int, default=2048)
    ap.add_argument('--only-first', action='store_true', help='leave out his other versions')
    opt = ap.parse_args()
    chars = json.load(open(os.path.join(here, 'characters.json'), encoding='utf-8')); ch = chars.get(opt.character)
    if not ch or opt.character == '_': die('characters known: ' + ', '.join(k for k in chars if k != '_'))
    recipe = {}
    if opt.folder:
        files = {f.lower(): os.path.join(r, f) for r, _, fs in os.walk(opt.folder) for f in fs}; opt.textures.append(opt.folder)
        recipe = next((r for r in ch.get('recipes', []) if r['meshes'][0].lower() + '.psk' in files), None)
        if not recipe: die('nothing in ' + opt.folder + ' matches a recipe; use --mesh')
        for n in recipe['meshes']:
            if n.lower() + '.psk' in files: opt.mesh.append(files[n.lower() + '.psk'])
            else: print('  not exported, left out:', n)
    if not opt.mesh: die('give --folder or --mesh')
    things = {k: h for k, h in recipe.get('carried', {}).items() if h['mesh'].lower() + '.psk' in files}  if recipe else {}
    for h in things.values(): opt.mesh.append(files[h['mesh'].lower() + '.psk'])
    looks = [(None, recipe)] + [(k, {**recipe, **v}) for k, v in recipe.get('variants', {}).items() if not opt.only_first]
    for variant, r in looks: build(copy.copy(opt), ch, r, things, variant, {k for k, _ in looks if k})


def build(opt, ch, recipe, things, variant, others):
    FRAME.clear(); here = os.path.dirname(os.path.abspath(__file__))
    opt.hilt = recipe.get('hilt', 0) or 2.0
    leave = recipe.get('leave_out', {}); opt.build = recipe.get('build', {}); opt.raise_hips = recipe.get('raise_hips', 0); opt.shoulders = recipe.get('shoulders', 1.0); opt.girth = recipe.get('girth')
    for k in ('width', 'head', 'hands', 'feet', 'brightness', 'saturation'):
        if getattr(opt, k) is None: setattr(opt, k, recipe.get(k, 1.0))
    given = dict(x.split('=', 1) for x in opt.bone); chosen = dict(x.split('=', 1) for x in opt.texture)
    V, I, S, T, masks = [], [], [], [], {}; base = count = 0; seen = {}; painted = set(); used = []; apart = []; loose = []
    clothes = recipe.get('cloth', []); note = lambda k, a, n, kind='': loose.extend((x, a, n) for x in clothes if x['mesh'] == base_name and (kind == x['part'] if 'part' in x else k in x.get('materials', [])))
    for path in opt.mesh:
        m = (read_psk if path.lower().endswith(('.psk', '.pskx')) else read_gltf)(path)
        print(f'{os.path.basename(path)}: {len(m.pos)} vertices, {len(m.tris)} triangles, {len(m.names)} bones, {len(m.materials)} materials')
        if opt.list:
            for i, n in enumerate(m.names): print(f'  {i:3d} {n}  under {m.names[m.parent[i]] if m.parent[i] >= 0 else "-"}  at {m.joint[i].round(3)}')
            continue
        base_name = os.path.splitext(os.path.basename(path))[0]; kind = next((k for k, h in things.items() if h['mesh'] == base_name), None)
        if kind:
            parity = np.sign(np.linalg.det(FRAME['E'])); P, N = carried(m, kind, things[kind], parity)
            if m.nrm is None: N = smooth(P, m.tris) * (-1 if FRAME.get('turned') else 1)
            N = N / np.maximum(np.linalg.norm(N, axis=1, keepdims=True), 1e-9); wi = np.zeros((len(P), 4), int); wi[:] = [CARRIED[kind], 0, 0, 0]; ww = np.zeros((len(P), 4), int); ww[:, 0] = 255
        else:
            looks = recipe.get('faces', {}).get(base_name, {}); got = find_bones(m, given); posed = []; rest = m.pos.copy()
            if looks:                                  # out, up, ahead of the model
                J = m.joint; up = unit(J[got['head']] - (J[got['thigh_l']] + J[got['thigh_r']]) / 2); left = J[got['thigh_l']] - J[got['thigh_r']]; left = unit(left - up * (left @ up)); ahead = np.cross(up, left)
                if ahead @ (J[got['toe_l']] - J[got['foot_l']]) < 0: ahead = -ahead
                more = recipe.get('every_face', {}); add = lambda mv: {**mv, **{b: [p + q if not isinstance(p, str) else p for p, q in zip(mv.get(b, [0] * 4 + d[4:]), d)] for b, d in more.items()}}
                posed = [pose_face(m, add(mv), (left, up, ahead)) - rest for mv in looks.values()]
            P, N, wi, ww = fit(m, got, ch, opt, recipe.get('stretch', {}).get(base_name, ()), recipe.get('worn', {}).get(base_name, ()))
        for x in recipe.get('tuck', []):                # draw cloth in towards him between two heights
            if x['mesh'] == base_name:
                u = np.unique(m.tris[np.isin(m.mat, x['materials'])]); y = P[u, 1]; a, b = x['between']; k = 1 - (1 - x['by']) * ramp(y, a - 5, a) * (1 - ramp(y, b, b + 5)); P[u, 0] *= k; P[u, 2] *= k
        v = np.zeros(len(P), VERT)
        v['p'], v['n'], v['uv'], v['b'], v['w'] = P / UNIT, N, m.uv, wi, ww; V.append(v)
        extra, lively, copies = [], np.zeros(len(m.tris), bool), []
        if not kind and posed:                         # each expression has the triangles that move in any of them to itself
            moved = np.any([np.abs(d).max(1) > 1e-4 * np.ptp(m.pos) / 100 for d in posed], axis=0); lively = moved[m.tris].any(1); own = np.unique(m.tris[lively]); new = np.zeros(len(P), int)
            for d in posed:
                Q = P + d @ FRAME['head'].T; M = smooth(Q, m.tris); M /= np.maximum(np.linalg.norm(M, axis=1, keepdims=True), 1e-9); M *= np.sign((M * N).sum())
                x = np.zeros(len(own), VERT); x['p'], x['n'], x['uv'], x['b'], x['w'] = Q[own] / UNIT, M[own], m.uv[own], wi[own], ww[own]
                new[own] = len(P) + sum(map(len, extra)) + np.arange(len(own)); copies.append(new.copy()); extra.append(x)
            print(f'  {len(posed)} expressions: {", ".join(looks)} ({int(lively.sum())} triangles each)')
        V += extra
        for k, (name, im) in enumerate(m.materials):
            t = m.tris[m.mat == k]
            if not len(t) or chosen.get(name) == 'none': continue
            if k in leave.get(os.path.splitext(os.path.basename(path))[0], []): print(f'  material {name}: {len(t)} triangles left out (not for show)'); continue
            src = 'in the file'; folders = opt.textures + [os.path.dirname(os.path.abspath(path))]
            if name in chosen: src = chosen[name]
            elif im is None: src = find_texture(name, folders)
            print(f'  material {name}: {len(t)} triangles, texture {os.path.basename(src) if src else "NOT FOUND (grey)"}')
            tint = tuple(recipe.get('tint', {}).get(name, (1, 1, 1))); key = (src if src != 'in the file' else (path, k), tint)
            if key not in seen:
                if src and src != 'in the file': im = Image.open(src)
                im = im.convert('RGBA') if im else Image.new('RGBA', (4, 4), (150, 150, 150, 255))
                holes = (np.asarray(im)[..., 3] < 128).mean()
                if opt.brightness != 1 or opt.saturation != 1 or tint != (1, 1, 1):
                    a = np.asarray(im).astype(np.float32); g = a[..., :3] @ np.float32([.299, .587, .114]); rgb = (g[..., None] + (a[..., :3] - g[..., None]) * opt.saturation) * opt.brightness * np.float32(tint)
                    over = np.maximum(rgb - 200, 0); rgb = np.minimum(rgb, 200) + 55 * (1 - np.exp(-over / 55)); a[..., :3] = np.clip(rgb, 0, 255); im = Image.fromarray(a.astype(np.uint8))
                if max(im.size) > opt.texture_size:
                    to = [max(1, round(x * opt.texture_size / max(im.size))) for x in im.size]; alpha = im.getchannel('A').resize(to, Image.BOX)      # (apart: together, Pillow blackens what alpha hides)
                    im = im.convert('RGB').resize(to, Image.BOX); im.putalpha(alpha)
                seen[key] = (len(T), int(.001 < holes < .97)); T.append(im); masks[len(T) - 1] = areas(im, [{**x, 'area': recipe.get('feet_are', 'light')} if x['area'] == 'feet' else x for x in recipe.get('areas', [])])
            tex, holes = seen[key]; holes = int(name in opt.holes or holes and not noted(name, folders))
            for i, x in enumerate(recipe.get('paint', []) + recipe.get('paint_too', [])):         # another colour, or (times) a tint of what is grey there
                if x['material'] == name and (tex, i) not in painted:
                    painted.add((tex, i)); a = np.array(T[tex]).astype(np.float32); h, w = a.shape[:2]
                    if 'area' in x: much = (masks[tex][..., AREAS.index(x['area'])] / 255).repeat(2, 0).repeat(2, 1)[:h, :w, None]; a[..., :3] *= 1 + (np.float32(x['times']) - 1) * much
                    for u0, v0, u1, v1 in x.get('boxes', []):
                        q = a[int(v0 * h):int(v1 * h), int(u0 * w):int(u1 * w), :3]
                        if 'times' in x: q *= np.where(q.max(-1, keepdims=True) - q.min(-1, keepdims=True) < .3 * q.max(-1, keepdims=True), np.float32(x['times']), 1)
                        else: q += (np.float32(x['colour']) - q) * x['amount']
                    T[tex] = Image.fromarray(a.clip(0, 255).astype(np.uint8))
            cuts, scars = ([x for x in recipe.get(w, []) if k in x['materials'] and x['mesh'] == base_name] for w in ('cuts', 'scars'))
            if cuts or scars:
                a = np.array(T[tex]).astype(np.float32); W = places(P, m.uv, t, T[tex].size); known = ~np.isnan(W[..., 0])
                if cuts:
                    a[known, 3] = 255; holes = 1
                    for x in cuts:
                        off = known & tear(np.nan_to_num(W), x)
                        if 'box' in x: h, w = off.shape; u0, v0, u1, v1 = x['box']; o = np.zeros_like(off); o[int(v0 * h):int(v1 * h), int(u0 * w):int(u1 * w)] = True; off &= o
                        a[off, 3] = 0
                for x in scars: scar(a, W, x)
                T[tex] = Image.fromarray(a.clip(0, 255).astype(np.uint8))
            used.append((tex, name)); split = next((x for x in recipe.get('legs', []) if x['mesh'] == base_name and k in x['materials']), None)
            if split: apart.append((split, t, tex, holes)); continue
            still, live = t[~lively[m.mat == k]], t[lively[m.mat == k]]
            for tt, fl in [(still, 0)] + [(c[live], (e + 1) << 8) for e, c in enumerate(copies)]:
                if len(tt): note(k, count, tt.size); S.append((count, tt.size, tex, holes | fl)); I.append((tt + base).ravel()); count += tt.size
        base += len(P) + sum(map(len, extra))
        for x, t, tex, holes in apart:
            W = np.zeros((len(P), 20)); start = count
            for k in range(4): np.add.at(W, (np.arange(len(P)), wi[:, k]), ww[:, k] / 255)
            legs = trousers(P, N, m.uv, W, t, x); inside = []
            for p, nn, uv, bb, bw, f, cloth, *_ in legs:
                v = np.zeros(len(p), VERT); v['p'], v['n'], v['uv'], v['b'], v['w'] = p / UNIT, nn, uv, bb, bw; V.append(v); I.append((f[:cloth] + base).ravel()); inside.append((f[cloth:] + base).ravel()); base += len(p); count += cloth * 3
            legs_at = start; S.append((start, count - start, tex, holes)); I += inside; S.append((count, sum(map(len, inside)), len(T), 0)); count += sum(map(len, inside)); note(x['materials'][0], legs_at, count - legs_at); print(f'  trousers: a closed leg each, {(count - start) // 3} triangles')
            T.append(inner_sides(T[tex], [q[-2:] for q in legs], x['cloth'])); mask = np.zeros((128, 256, 12), np.uint8); mask[..., AREAS.index(x['area'])] = 255; masks[len(T) - 1] = mask
        apart = []
        for x in recipe.get('wings', []):
            if x['mesh'] != base_name: continue
            under, skin = (np.unique(m.tris[np.isin(m.mat, x[k])]) for k in ('over', 'skin')); start = count
            if 'without' in x: u0, v0, u1, v1 = x['without']; q = m.uv[under]; under = under[~((q[:, 0] > u0) & (q[:, 0] < u1) & (q[:, 1] > v0) & (q[:, 1] < v1))]
            for s in (1, -1):
                p, nn, uv, bb, bw, f = wing(P, wi, ww, under, skin, s, x); v = np.zeros(len(p), VERT); v['p'], v['n'], v['uv'], v['b'], v['w'] = p / UNIT, nn, uv, bb, bw
                V.append(v); I.append((f + base).ravel()); base += len(p); count += f.size
            S.append((start, count - start, next(t for (t, k) in used if k == x['material']), 0)); note(-1, start, count - start, 'wings'); print(f'  ragged cloth over the shoulders: {(count - start) // 3} triangles')
    if opt.list: return
    parts, props, face = [], [], {}; order = next((list(f) for f in recipe.get('faces', {}).values()), [])
    whole = 'sword' in things and 'scabbard' in things      # nothing of the original's is left in his hands or at his hips
    sets, of = [], {}
    for game, p in ch['parts'].items():
        if (variant or '') != (p.get('variant', '') if p.get('variant') in others else ''): continue
        game = game.split(':')[0]; first = len(parts); at = lambda i: int(p['base'], 16) + p['step'] * int(i)
        for look, ids in p.get('faces', {}).items():
            if look in order: face.update({(game, at(i)): order.index(look) for i in ids})
        for bone, ids in p['bones'].items(): parts += [(game, at(i), int(bone), 3 if i in p.get('keep_loose', []) and not whole else 0) for i in ids]
        parts += [(game, at(i), 4, 4 if whole else 1) for i in p['hands']] + [(game, at(i), 5, 2) for i in p['hidden']]
        for k in things:
            if k != 'charm' and not whole: continue
            for i, (o, x, y) in p.get('carried', {}).get(k, {}).items():
                props.append((game, at(i), CARRIED[k], np.array([x, y, np.cross(x, y) / max(np.linalg.norm(x), 1e-9), np.array(o) / UNIT])))
                if k == 'charm': parts.append((game, at(i), 0, 2))
        if 'palette' in ch:                             # which of the game's colours each area follows, and those the picture is right for
            where = {**ch['palette'], **p.get('palette', {})}; sets.append(np.array([int(where[x][n], 16) if x else 1 - n for n in (0, 1) for x in AREAS], 'u1').tobytes() +
                np.array([[int(p['home'].get(x, 'ffffff')[n:n + 2], 16) / 255 for n in (0, 2, 4)] for x in AREAS], '<f4').tobytes()); of.update({(g, r): len(sets) for g, r, *_ in parts[first:]})
    if opt.out and variant: opt.out = os.path.splitext(opt.out)[0] + f'_{variant}.hnm'
    out = opt.out or os.path.join(here, '..', '..', 'recomp', 'models', opt.character + (f'_{variant}' if variant else '') + '.hnm'); os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    V, I = np.concatenate(V), np.concatenate(I).astype('<u4')
    made = nets.make(V, I, loose, UNIT) if loose else None
    with open(out, 'wb') as f:
        f.write((b'HNM5' if made else b'HNM4') + struct.pack('<I', len(parts)))
        for g, r, b, k in parts: f.write(struct.pack('<12sIBBBB', g.encode(), r, b, k, face.get((g, r), 0), of.get((g, r), 0)))
        f.write(struct.pack('<I', len(props)))
        for g, r, b, m in props: f.write(struct.pack('<12sIB3x', g.encode(), r, b) + m.astype('<f4').tobytes())
        f.write(np.array([FRAME.get('grip' + s, np.zeros((2, 3))) for s in ('_l', '_r')], '<f4').tobytes())
        f.write(np.array([FRAME.get('arm' + s, np.zeros(3)) for s in ('_l', '_r')], '<f4').tobytes())
        f.write(np.array([FRAME.get('seat' + s, np.zeros(3)) for s in ('_l', '_r')], '<f4').tobytes())
        f.write(struct.pack('<I', len(sets)) + b''.join(sets))
        J = np.array(ch['joints'], '<f4'); J[2] += FRAME['seat_l'] * UNIT; J[6] += FRAME['seat_r'] * UNIT
        f.write((J / np.float32(UNIT)).tobytes()); f.write(struct.pack('<4I', len(V), len(I), len(S), len(T)))
        f.write(V.tobytes()); f.write(I.tobytes())
        for s in S: f.write(struct.pack('<IIiI', *s))
        for im in T: f.write(struct.pack('<2I', *im.size) + im.tobytes())
        masks = {k: x for k, x in masks.items() if x.any() and sets}; f.write(struct.pack("<I", len(masks)))
        for k, x in masks.items(): f.write(struct.pack('<3I', k, x.shape[1], x.shape[0]) + b''.join(x[..., c:c + 4].tobytes() for c in (0, 4, 8)))
        if made: nets.write(f, made, recipe.get('bodies', []), BONES, UNIT)
    print(f'{os.path.normpath(out)}: {len(V)} vertices, {len(I) // 3} triangles, {os.path.getsize(out) / 1e6:.1f} MB')


if __name__ == '__main__': main()
