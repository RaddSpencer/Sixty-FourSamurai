#!/usr/bin/env python3
"""An original Haohmaru (Slash) for Samurai Shodown 64 and Warriors Rage: every shape, colour and line of him is made here,
by code, for the cel shader (flat colours, black brush shapes, after the look of the games' own artwork). Nothing is read
but characters.json: which parts of the games' figures he stands in for, their joints and their colours.
    make_haohmaru.py [--out file.hnm]
Upright pose, X ahead, Y up, Z to his left, in game units (a fighter is about 300 tall). See sculpt.py for the tools."""
import argparse, json, os, struct
import numpy as np
from sculpt import *
import cloth as nets
import brush
import native
from import_model import AREAS, CARRIED

UNIT = 32768.; HERE = os.path.dirname(os.path.abspath(__file__))
BONES = ['hips', 'chest', 'upperarm_l', 'forearm_l', 'hand_l', 'head', 'upperarm_r', 'forearm_r', 'hand_r', 'thigh_l', 'shin_l', 'foot_l', 'thigh_r', 'shin_r', 'foot_r', 'sword', 'scabbard', 'charm', 'shoulder_l', 'shoulder_r']
B = {n: i for i, n in enumerate(BONES)}; OTHER = [B[n[:-2] + {'_l': '_r', '_r': '_l'}[n[-2:]]] if n[-2:] in ('_l', '_r') else i for i, n in enumerate(BONES)]

# ---- colours: name: (colour, the area of the game's palette it follows) ----
PAINT = {'skin': ('ffca86', 'skin'), 'lip': ('d98a5c', 'skin'), 'light': ('ffffff', 'light'), 'dark': ('241c18', 'dark'), 'lining': ('6d675c', 'light'), 'wraps': ('b82a26', 'wraps'), 'sash': ('b82a26', 'sash'),
         'gold': ('f0c02c', 'gold'), 'hilt': ('2f4a4a', 'hilt'), 'gourd': ('b06a34', 'gourd'), 'saya': ('2a2a33', 'saya'), 'cord': ('b82a26', 'cord'), 'ink': ('040303', ''), 'hair': ('040303', ''),
         'steel': ('f4f6fc', ''), 'spine': ('8f97a8', ''), 'eye': ('ffffff', ''), 'iris': ('1a1210', ''), 'tabi': ('f2efe8', ''), 'straw': ('c9a262', ''), 'hatch': ('782e0c', 'skin'), 'gloss': ('373737', ''), 'sheen': ('5b574d', '')}
ROWS = {n: i for i, n in enumerate(PAINT)}; ROW, WIDE = 16, 256

PIECES = []                                             # (Mesh, paint, weights (n, 20), cloth name, texture, uv)
CHART, FACE, SIDE, BRUSH, SHEEN, BREAST, COAT, COAT2, LEG, GI, TAIL, LOCK, ARM, CHEEK, CALM = range(15)      # textures: flat colours; the face from ahead and from the side; ink strokes; the same in grey; neck and chest; two panels of the coat, a trouser leg, the upper garment's left front; ponytail and forelock
SHADES, GROUP = [], ['']                                # shadows that lie along the ink lines (deepen); what they fall on
DICE = np.random.default_rng(7)


def strip(s, v, k=None, flip=None):
    """Where on the sheet of ink strokes: s along one of them, v across (-1 to 1)"""
    k = int(DICE.integers(len(brush.STROKES))) if k is None else k; flip = DICE.random() < .5 if flip is None else flip; return np.stack([.004 + .992 * s, (k + .5 + .49 * v * (-1 if flip else 1)) / len(brush.STROKES)], 1)


plain_stroke = stroke


def stroke(f, pts, wide, dark=None, **k): m = plain_stroke(f, pts, wide, **k); m.again = (f, pts, wide, k); m.dark = wide * 4.2 if dark is None else dark; return m


def add(m, paint, weigh, cloth=None, both=False, tex=CHART, uv=None, seen=0):
    """weigh: a bone's name, or a function of places giving {bone: weight}"""
    if paint in ('ink', 'sheen') and hasattr(m, 'again'):               # a line: one of the real strokes laid along it
        f, pts, wide, k = m.again; dark = m.dark; m = plain_stroke(f, pts, wide * 1.75, **{**k, 'taper': (.3, 1e-6)}); n = len(m.p) // 3; uv = strip(np.repeat(np.linspace(0, 1, n), 3), np.tile([-1., 0, 1], n), int(DICE.choice([0, 1, 2, 4]))); tex = BRUSH if paint == 'ink' else SHEEN
        if paint == 'ink' and GROUP[0] and dark: SHADES.append((GROUP[0], m.p[1::3], m.n[1::3], dark)); both and SHADES.append((GROUP[0], m.p[1::3] * [1, 1, -1], m.n[1::3] * [1, 1, -1], dark))
    def w(p):
        W = np.zeros((len(p), 20))
        if isinstance(weigh, str): W[:, B[weigh]] = 1
        else:
            for k, v in weigh(p).items(): W[:, B[k]] += v
        return W / np.maximum(W.sum(1, keepdims=True), 1e-9)
    if not len(m.t): return
    W = w(m.p); PIECES.append((m, paint, W, cloth, tex, uv, seen))
    if seen == 1 and paint != 'hair': PIECES.append((m.mirrored(), paint, W[:, OTHER], cloth, tex, uv, 3))            # the portrait's near side is always the one seen
    if both: PIECES.append((m.mirrored(), paint, W[:, OTHER], cloth, tex, uv, seen))


def settle(m, v, times=8):
    """A value at each place, evened out over the surface"""
    _, k = np.unique(np.round(m.p * 500).astype(np.int64), axis=0, return_inverse=True); k = k.ravel(); n = k.max() + 1; c = np.bincount(k, minlength=n); x = np.bincount(k, v, n) / c; t = k[m.t]; a, b = t.ravel(), np.roll(t, 1, 1).ravel(); d = np.bincount(a, minlength=n) + np.bincount(b, minlength=n) + 1e-9
    for _ in range(times): x = .4 * x + .6 * (np.bincount(a, x[b], n) + np.bincount(b, x[a], n)) / d
    return x[k]


def hollow(f, m, k=.8, far=7.):
    """Darker where the shape closes in on itself, and on the undersides: two steps, as a brush would lay them"""
    o = settle(m, sum(np.clip(1 - f(m.p + m.n * h) / h, 0, 1.5) for h in (far * .3, far * .6, far)) / 3); return -k * (ramp(o, .10, .22) * .62 + ramp(o, .26, .42) * .6) - .34 * ramp(settle(m, -m.n[:, 1]), .25, .7)


def deepen():
    """The shadow that lies against each ink line: a wedge, a darker one inside it"""
    for m, paint, _, _, tex, *_ in PIECES:
        if tex != CHART: continue
        for g, c, n, wide in SHADES:
            if paint != g: continue
            near = np.flatnonzero(np.all((m.p > c.min(0) - wide - 2) & (m.p < c.max(0) + wide + 2), 1))
            if not len(near): continue
            t = norm(np.gradient(c, axis=0)); side = norm(np.cross(t, n)); side *= np.sign((side * [-.45, -1, 0]).sum(1).mean() + 1e-6); p = m.p[near]; j = ((p[:, None] - c[None]) ** 2).sum(-1).argmin(1); o = p - c[j]; s = j / (len(c) - 1); w = wide * np.sin(np.pi * np.clip(s, .02, .98) ** .7) ** .8 + 1e-3; u = (o * side[j]).sum(1) / w; end = np.abs((o * t[j]).sum(1)) < 3; ok = end & (np.abs((o * n[j]).sum(1)) < 5) & (u > -.12) & (u < 1.15) & ((m.n[near] * n[j]).sum(1) > 0)
            m.b[near] = np.minimum(m.b[near], np.where(ok, -.6 * (1 - ramp(u, .8, 1.1)) - .4 * (1 - ramp(u, .3, .5)), 1))
        if paint in ('skin', 'light'): m.b = settle(m, m.b, 3)


def ramp(x, a, b): t = np.clip((x - a) / (b - a), 0, 1); return t * t * (3 - 2 * t)


def rim(m, deep):
    """The thickness of a cloth's edge: a strip inwards from every open edge"""
    k = np.round(m.p * 1000).astype(np.int64); _, w = np.unique(k, axis=0, return_inverse=True); w = w.ravel(); e = np.concatenate([m.t[:, [0, 1]], m.t[:, [1, 2]], m.t[:, [2, 0]]]); s = np.sort(w[e], 1)
    _, i, c = np.unique(s, axis=0, return_index=True, return_counts=True); e = e[i[c == 1]]; a, b = e[:, 0], e[:, 1]; n = len(e); P = np.concatenate([m.p[a], m.p[b], m.p[b] - m.n[b] * deep, m.p[a] - m.n[a] * deep])
    N = norm(np.cross(m.p[b] - m.p[a], m.n[a] + m.n[b])); i = np.arange(n); return facing(Mesh(P, np.tile(N, (4, 1)), np.concatenate([np.stack([i, i + n, i + 2 * n], 1), np.stack([i, i + 2 * n, i + 3 * n], 1)]), -.1))


def inside(m, deep): return Mesh(m.p - m.n * deep, -m.n, m.t[:, ::-1], -.5)


# ---- the body --------------------------------------------------------------------------------------------------------
def torso(p):
    q = p.copy(); q[:, 2] = np.abs(q[:, 2])
    d = loft(p, [(-12, 26, 16, -18), (5, 24, 15, -16), (20, 25.5, 16, -16.5), (35, 28.5, 18, -18), (50, 32, 20, -20), (62, 33, 20, -21), (74, 29, 16, -19), (84, 17, 9, -15), (90, 11, 7, -12)])
    d = smin(d, limb(q, [(-6, 91, 9), (-6, 81.5, 27), (-5, 75, 42)], [8, 7, 8]), 6)                                   # trapezius to shoulder
    d = smin(d, ball(q, (13.5, 60.5, 15), (10.5, 11.5, 16)), 3)                                                       # chest
    for y, r in ((40, 6.2), (29.5, 6), (18.5, 6.5)): d = smin(d, ball(q, (15.2 - (y < 20) * 1, y, 6), (4.6, r - .4, 5.6)), 1.6)
    d = smin(d, limb(q, [(11, 80, 3.5), (12, 81.5, 12), (3, 78.5, 25)], [1.7, 1.6, 1.8]), 2)                              # collar bones
    d = smin(d, limb(p, [(-6, 78, 0), (-3, 98, 0), (-2, 112, 0)], [15, 13.2, 10.5]), 3); d = smin(d, limb(q, [(10.5, 81, 2.5), (3, 92, 7.5), (-3, 106, 9.5)], [2, 2.2, 2]), 1.6)
    return d


def arm(p):                                             # his left; the shoulder's joint at (-5.4, 67.5, 45.1), the elbow's at (0, 20.5, 50.5)
    d = limb(p, [(-5, 66, 45), (-3, 45, 48), (0, 22, 50.5)], [11.6, 8.8, 8.0], 3)
    d = smin(d, ball(p, (-5, 64, 49.5), (15.4, 17.5, 13.4)), 2.2)                                                           # deltoid
    d = smin(d, limb(p, [(4.5, 50, 47), (6.8, 40, 48), (5.5, 29, 49.5)], [6, 9.2, 5.6], 4), 1.0)                       # biceps
    d = smin(d, limb(p, [(-9, 54, 48), (-9.5, 42, 51), (-6, 27, 51)], [7, 8.2, 5], 4), 1.1)                             # triceps
    d = smin(d, limb(p, [(0, 21, 50.5), (0, 4, 51), (0, -16, 50.5), (0, -33, 50.5)], [8.2, 10.2, 7.8, 6.2], 4), 2.5)
    d = smin(d, limb(p, [(6, 24, 53), (6.5, 9, 53.5), (3, -8, 52)], [4.5, 7.0, 4.5], 3), 1.1); d = smin(d, limb(p, [(-4, 19, 48), (-4, 6, 47.5), (-2, -10, 49)], [4.5, 6.6, 4], 3), 1.1)
    return smin(d, ball(p, (-8, 21, 50.5), (4, 5, 4.5)), 2)


def arm_weights(p):
    y = p[:, 1]; up = 1 - ramp(-y, -28, -13); wrist = ramp(-y, 28, 35); s = ramp(y, 44, 66); c = ramp(y, 70, 84) * ramp(-p[:, 2], -46, -34) * .6
    return {'chest': c, 'shoulder_l': up * s * (1 - c), 'upperarm_l': up * (1 - s) * (1 - c), 'forearm_l': (1 - up) * (1 - wrist), 'hand_l': (1 - up) * wrist}


# neck and chest of the victory portrait, his left half (the other mirrors it): height, sideways, place in the picture
CHESTBOX = (318, 196, 402, 438)
CHEST = [(79, 0, 331, 328), (62, 0, 328, 368), (50.5, 0, 325, 418), (49.5, 12, 364, 432), (58, 22, 400, 396), (81, 12, 362, 316), (82.5, 21, 397, 304), (88, 0, 328, 292), (92, 9.5, 367, 262), (104, 10.5, 373, 202), (88, 14, 396, 268), (96, 13, 392, 220), (70, 12, 362, 350), (70, 22, 400, 350)]


def make_body():
    t = solid(torso, (-26, 2, -44), (28, 110, 44), 2.1); y, z = t.p[:, 1], np.abs(t.p[:, 2]); t.b = -.45 * ramp(y, 86, 91) - .8 * ramp(y, 91.5, 93.5) * (z < 9.5) - .35 * np.exp(-((y - 49.5) / 3) ** 2) * (z < 26) - .25 * np.exp(-(z / 1.8) ** 2) * (y < 74) + hollow(torso, t); GROUP[0] = 'skin'
    neck = lambda p: {'chest': 1 - .75 * ramp(p[:, 1], 84, 100), 'head': .75 * ramp(p[:, 1], 84, 100)}
    PIC = brush.warp([(a, b) for a, b, *_ in CHEST], [(c, d) for *_, c, d in CHEST]); s = np.abs(t.p[:, 2]); hold = Mesh(np.c_[t.p[:, 1], s, s], t.n, t.t); front = np.minimum(np.minimum(t.p[:, 0] - curve([50, 84, 92, 104], [-4, -3, 3.5, 4], y), 21.5 - s), np.minimum(y - 50.3, 104 - y)); art, rest = cut(t, front); at = cut(hold, front)[0].p[:, :2]
    add(art, 'skin', neck, tex=BREAST, uv=np.clip((PIC(at) - CHESTBOX[:2]) / (np.array(CHESTBOX[2:]) - CHESTBOX[:2]), .003, .997)); rest.b -= (.4 * ramp(-rest.p[:, 0], -5, -2) + .45 * ramp(-rest.p[:, 0], 2, 4)) * (rest.p[:, 1] > 84); add(rest, 'skin', neck)
    L = lambda pts, w, **k: add(stroke(torso, pts, w, way=(1, 0, 0), **k), 'ink', neck, both=True)
    L([(4, 102, 10), (6, 94, 10), (10, 86, 6)], 2.0, taper=(.4, .4))
    M = lambda pts, w: add(stroke(torso, pts, w, way=(1, 0, 0)), 'ink', neck); M([(20, 45, 0), (20, 32, .3), (20, 17, 0)], 1.1)
    L([(20, 49.8, 1.6), (20, 49.2, 8), (20, 50, 16), (20, 54, 22)], 1.9, taper=(.25, .6))
    L([(20, 46, 13.5), (20, 34, 13), (20, 22, 12)], 1.2, taper=(.5, .6)); L([(20, 34.7, 2), (20, 34.2, 7), (20, 35.6, 11)], .9); L([(20, 24.2, 2), (20, 23.8, 7), (20, 25, 11)], .9)
    a = solid(arm, (-26, -40, 30), (20, 86, 70), 1.9); g = lambda p: -9.0 - 1.6 * np.sin(p[:, 0] * .35) + 1.2 * np.sin(p[:, 2] * .5) - p[:, 1]            # the wraps begin
    a.b = -.45 * np.exp(-((a.p[:, 1] - 48) / 3) ** 2) - .2 * ramp(-a.p[:, 2], -46, -38) + hollow(arm, a, .95); _, bare = cut(a, g(a.p)); 
    ax = np.stack([curve([-16, 0, 22, 45, 66, 80], [0, 0, 0, -2.5, -5, -5], bare.p[:, 1]), curve([-16, 0, 22, 45, 66, 80], [50.5, 51, 50.5, 48.5, 46.5, 46], bare.p[:, 1])], 1); ph = np.arctan2(bare.p[:, 2] - ax[:, 1], bare.p[:, 0] - ax[:, 0]) - 1.0
    s_ = curve([-14, 8, 21, 46, 80], [1, .74, .55, .3, 0], bare.p[:, 1]); add(bare, 'skin', arm_weights, both=True, tex=ARM, uv=np.stack([s_, .5 + .47 * np.sin(ph)], 1).clip(.004, .996))      # as seen from there, the other side the same
    # wrapped forearms: a spiral of cloth, each turn over the one before
    def wrap(p): s = (p[:, 1] + 1.6 * np.arctan2(p[:, 2] - 50.5, p[:, 0]) / np.pi * 2.6) / 5.2; return arm(p) - 1.0 - 1.1 * (s - np.floor(s))
    w = solid(wrap, (-16, -36, 34), (18, 0, 66), 1.0, soft=0); w, _ = cut(w, g(w.p) + .5); w, _ = cut(w, w.p[:, 1] + 34); s = (w.p[:, 1] + 1.6 * np.arctan2(w.p[:, 2] - 50.5, w.p[:, 0]) / np.pi * 2.6) / 5.2; w.b = .1 + 0 * s; GROUP[0] = ''
    add(w, 'wraps', arm_weights, both=True); add(rim(w, 2.4), 'wraps', arm_weights, both=True)
    for i in range(12):                                                 # where one turn ends on the next
        t = np.linspace(i * 1.05, i * 1.05 + 1.7, 9) * np.pi; y = -11.5 - 5.2 * t / 2 / np.pi - .8 * np.sin(t * 1.3)
        if y.min() > -33: add(stroke(wrap, np.stack([14 * np.cos(t), y, 50.5 + 14 * np.sin(t)], 1), 1.3, taper=(.4, .4), lift=.3), 'ink', arm_weights, both=True)


# ---- fists around the hilt: its line goes through GRIP, towards the index finger ----
GRIP = {'l': ((4.0, -14.5, -3.0), (.95, -.28, .08)), 'r': ((4.0, -14.5, 3.0), (.95, -.28, -.08))}


def make_hands():
    GROUP[0] = ''
    J = np.array([0, -31.5, 50.5]); c, u = (np.array(x) for x in GRIP['l']); u = norm(u); out = norm(np.cross(u, np.cross([0, 0, 1.], u))); down = np.cross(out, u); down = down if down[1] < 0 else -down
    at = lambda a, o, d: J + c + u * a + out * o + down * d                                                           # along the hilt, to the back of the hand, away from the wrist
    F = [(6.9, 2.35, 0), (2.3, 2.5, .7), (-2.4, 2.4, .3), (-6.8, 2.1, -.6)]                                           # fingers: along, thick, how far their knuckles stand out
    fingers = [[at(a * .85, 6.0, -5.5), at(a, 6.4 + k * .4, 2.5 + k), at(a, 1.2, 6.6 + k * .5), at(a, -4.9, 4.2), at(a * .95, -5.6, -1.6), at(a * .9, -2.6, -3.9)] for a, r, k in F]
    thumb = [at(5.5, 3.5, -10), at(9.6, -1.5, -7.6), at(7.6, -6.4, -3.4), at(4.0, -8.0, .8)]
    def palm(p):
        d = limb(p, [J + (0, 3, 0), J + (0, -3, .3)], [6.3, 6.4]); T = np.stack([u, out, down]); q = (p - at(0, 5.0, -4.6)) @ T.T; q = np.abs(q) - np.array([6.4, .6, 5.0]); box = np.linalg.norm(np.maximum(q, 0), axis=1) + np.minimum(q.max(1), 0) - 3.0
        d = smin(d, box, 3); return smin(d, ball(p, at(5, 2.2, -8.2), (4.6, 4.6, 4.6)), 2.5)
    def hand(p):
        d = palm(p)
        for (a, r, k), f in zip(F, fingers): d = smin(d, limb(p, f, [r + .3, r + .5, r + .1, r, r - .1, r - .4], .5), .7)
        return smin(d, limb(p, thumb, [3.1, 2.8, 2.6, 2.1], 1), .8)
    m = solid(hand, J + (-18, -34, -18), J + (22, 6, 18), .8, soft=1); w = lambda p: {'forearm_l': 1 - ramp(-p[:, 1], 28, 35), 'hand_l': ramp(-p[:, 1], 28, 35)}
    q = m.p - at(0, 0, 0); m.b = -.3 * ramp(-(q @ out), 2, 6) + hollow(hand, m, .7, 4.); add(m, 'skin', w, both=True)
    H = lambda pts, wd, **k: add(stroke(hand, pts, wd, **k), 'ink', w, both=True)
    for (a0, *_), (a1, *_) in zip(F[:-1], F[1:]): a = (a0 + a1) / 2; H([at(a, 8.5, 1), at(a, 6, 7), at(a, 0, 9), at(a, -6, 6.4), at(a, -8, 1)], .95, taper=(.3, .2))
    for a, r, k in F: H([at(a - 1.7, 9.4, .8), at(a, 9.9 + k, 2.2), at(a + 1.7, 9.4, .8)], .7)
    H([at(9.5, 6, -9), at(7.5, 7, -5), at(4.8, 9, -2)], .8); H([at(8, -9.5, -2), at(5.6, -9.8, .6), at(3.4, -9.4, 2.2)], .8)


# ---- the head: after the proportions of the games' artwork (hairline to chin 1: brow .37, eye .43, nose .68, mouth .75) ----
SKULL = [(92.3, 4.6, 14.9, 5), (94.2, 6.5, 13.6, 1), (97.5, 8.4, 14.2, -3.5), (102, 9.9, 15.2, -8), (106, 10.8, 15.7, -11), (110, 11.6, 15.6, -14), (114, 11.8, 16.0, -17), (120, 12.0, 16.2, -19), (126, 11.6, 14.6, -18.5), (131, 9.2, 9.5, -15), (134.5, 3, 1, -8)]


# the victory portrait's face (his other colours): where it lies on the head: height, to his left (round the side), and in the picture
FACEBOX = (232, 52, 366, 284)
MARKS = [(131.5, 0, 290, 56), (127.6, .4, 290, 78), (121, -.4, 286, 112), (116, -.6, 284, 145), (111.6, -.2, 283, 166), (108, 0, 284, 190), (104.6, 0, 285, 212), (103.2, .2, 288, 221), (100.5, .4, 292, 232), (98, .6, 294, 244), (92.5, 1, 300, 273),
         (111.4, 3.2, 309, 168), (111.4, 8.2, 338, 165), (112.6, 1.4, 291, 163), (117, 14.5, 354, 138), (115.6, 6, 322, 145), (127.4, 7, 333, 80), (120, 8.2, 338, 118), (101, 5.2, 326, 228), (100.6, -4.8, 261, 221), (103.6, 2.7, 302, 215), (103.8, -2.4, 279, 214),
         (111.4, -3.3, 262, 170), (111.6, -7.6, 249, 164), (116.6, -9.4, 249, 148), (127, -6.4, 267, 80), (120, -8, 260, 118), (109, -10.4, 247, 186), (103.5, -9.6, 252, 212), (97, -7.4, 262, 247), (92.8, -4.2, 280, 268), (93.4, 6.9, 322, 266), (96.5, 12, 339, 242), (101.5, 15.5, 348, 214), (108, 15.5, 352, 185)]


SIDEBOX = (0, 58, 192, 344)


def on_side(px): return np.clip((px - SIDEBOX[:2]) / (np.array(SIDEBOX[2:]) - SIDEBOX[:2]), .003, .997)


def plain(p): return loft(p, SKULL, n=3.1)               # its big flat planes: what light and shade go by


def head(p, ears=True):
    q = p.copy(); q[:, 2] = np.abs(q[:, 2]); d = plain(p)
    d = smin(d, limb(q, [(12.4, 107.4, 7.8), (5, 109, 10.8)], [2.2, 1.8]), 2.5)                                        # cheekbone
    d = smax(d, -limb(q, [(15, 100.5, 10.6), (6, 103, 14)], [2.4, 2.2]), 3)                                            # hollow under it
    d = smin(d, limb(q, [(15.6, 114.2, 1.6), (15, 114.8, 5.6), (11.2, 115.8, 9.8)], [1.8, 1.9, 1.7]), 1.6)              # brow
    d = smax(d, -ball(q, (17.6, 111.2, 5.2), (3, 1.9, 3.8)), 1.2)
    d = smin(d, limb(p, [(15.1, 114.4, 0), (16.7, 110, 0), (18.6, 104.9, 0)], [1.5, 1.35, 1.2]), .8); d = smin(d, ball(q, (16.6, 104.4, 1.9), (2.1, 1.35, 1.35)), .7)
    d = smin(d, ball(p, (12.6, 95.2, 0), (2.5, 2.8, 4.6)), 1.6)
    if ears:
        c = np.cos(.18); w = np.stack([(q[:, 0] + 4.8) * c + (q[:, 1] - 111.2) * .18, (q[:, 1] - 111.2) * c - (q[:, 0] + 4.8) * .18, q[:, 2] - 11.8 - .12 * (-q[:, 0] - 6)], 1); w[:, 0] /= 1 - .035 * (w[:, 1])
        d = smin(d, smax(ball(w, (0, 0, 0), (3.5, 6.0, 1.5)), -ball(w, (.6, .4, 1.8), (2.5, 4.6, 1.5)), .5), .6)
    return d


def hairline(p):                                        # > 0: hair
    x, y, z = p.T; z = np.abs(z); front = y - (129.2 - .05 * np.maximum(z - 3, 0) ** 2 - .11 * np.maximum(8.5 - x, 0) ** 2)      # over the forehead, down the temple, the sideburn
    side = np.minimum(z - 7, -1.8 - .16 * (y - 113) - x + .05 * np.maximum(y - 116, 0) ** 2); side = np.minimum(side, y - 105.5 - 1.1 * np.maximum(x + 1.5, 0)); back = np.minimum(-9.5 - x + .12 * (y - 100), y - 98.5)
    crown = np.minimum(y - 117.5, 4.5 - x); d = np.maximum(np.maximum(front, side), np.maximum(back, crown)); ear = (np.sqrt(((x + 4.8) / 4.2) ** 2 + ((y - 110.6) / 6.6) ** 2) - 1) * 4.5
    return np.where(z > 9, np.minimum(d, ear), d)


def make_head():
    GROUP[0] = ''
    r = np.random.default_rng(5); m = solid(head, (-23, 88, -20), (26, 138, 20), .85, soft=1); v = hairline(m.p); _, face = cut(m, v); x, y, z = face.p.T; s = np.sign(z); z = np.abs(z)
    flat = norm(slope(plain, face.p, .4)); own = np.maximum(ramp(-z, -3.4, -2) * ramp(x, 14.6, 15.8) * (y < 114) * (y > 102.5), (z > 11.4) * (x < -1.5)); face.n = norm(flat * (1 - .85 * own)[:, None] + face.n * (.12 + .85 * own)[:, None])
    PIC = brush.warp([(b, a) for a, b, *_ in MARKS], [(c, d) for *_, c, d in MARKS]); s = face.p[:, 2] + np.sign(face.p[:, 2]) * .55 * np.maximum(11.5 - face.p[:, 0], 0); y = face.p[:, 1]
    most = curve([91, 93.4, 96.5, 101.5, 108, 117, 119, 132], [3.8, 5, 8.6, 12.2, 13.2, 13.4, 10, 8.6], y); far = curve([91, 95, 104, 112, 132], [3.6, 6, 9.4, 10.4, 7.6], y); keep = np.minimum(np.minimum(most - s, s + far), y - 92.7); aux = Mesh(np.c_[s, y, y], face.n, face.t); art, rest = cut(face, keep); at = cut(aux, keep)[0].p[:, :2]
    uv = (PIC(at) - FACEBOX[:2]) / (np.array(FACEBOX[2:]) - FACEBOX[:2]); add(art, 'skin', 'head', tex=FACE, uv=np.clip(uv, .003, .997), seen=1); whole = face
    # the side of the face as the clash's profile has it: temple, sideburn, cheek, ear (its open mouth left out)
    hs = np.arange(92.5, 131, .5); edge_ = np.array([m.p[np.abs(m.p[:, 1] - h) < .5, 0].max() for h in hs]); drawn_ = [17 - (172 - curve([92.5, 94, 97, 98.6, 100, 101.2, 102.4, 103.6, 105, 107, 110, 112.5, 114, 116, 118, 121, 124, 127, 131], q + [186, 185, 180, 174, 172, 173, 172, 172, 170, 162, 146, 140], hs)) * .165 for q in ([143, 146, 146, 150, 158, 158.5, 164], [140, 141, 144, 145, 149, 160, 166])]          # mouth shut, teeth bared
    def reach(m, k): x, y, z = m.p.T; e = np.interp(y, hs, edge_); d = np.interp(y, hs, drawn_[k]); return Mesh(np.c_[x + (d - .5 - e) * ramp(x, 6, 14), y, z], m.n, m.t)
    def beside(m): x, y, z = m.p.T; return np.stack([172 - (17 - x) / .165, 128 + (126.5 - y) / .163], 1)
    q = beside(rest); ear = np.minimum(np.abs(rest.p[:, 2]) - 10.4, np.minimum(4.6 - np.abs(rest.p[:, 0] + 4.8), 7 - np.abs(rest.p[:, 1] - 111.2))); lobe, rest = cut(rest, ear); _, whole = cut(whole, np.minimum(np.abs(whole.p[:, 2]) - 10.4, np.minimum(4.6 - np.abs(whole.p[:, 0] + 4.8), 7 - np.abs(whole.p[:, 1] - 111.2)))); add(lobe, 'skin', 'head', tex=SIDE, uv=on_side(np.stack([13 + 41 * (lobe.p[:, 0] + 8.7) / 7.4, 172 + 81 * (117.6 - lobe.p[:, 1]) / 12.8], 1)))
    q = beside(rest); cheek = np.minimum(np.minimum(rest.p[:, 0] * 0 + 160 - q[:, 0], q[:, 0] - 8), np.minimum(rest.p[:, 1] - 92.9, np.abs(rest.p[:, 2]) - 3)); part, rest = cut(rest, cheek); add(part, 'skin', 'head', tex=CHEEK, uv=on_side(beside(part)), seen=1); under = np.minimum(whole.p[:, 1] - 92.9, whole.p[:, 0] + 9.5); part, low = cut(whole, under)
    for sgn, code in ((1, 6), (-1, 7)):
        near, off = cut(part, sgn * part.p[:, 2] + .35 + .5 * (part.p[:, 1] < 102)); [add(near, 'skin', 'head', tex=t_, uv=on_side(beside(reach(near, q_))), seen=code + 8 * (q_ + 1)) for q_, t_ in enumerate((CALM, SIDE))]; so = sgn * off.p[:, 2]; so = so - .55 * np.maximum(11.5 - off.p[:, 0], 0); add(off, 'skin', 'head', tex=FACE, uv=np.clip((PIC(np.stack([off.p[:, 1], np.maximum(so, -9.2)], 1)) - FACEBOX[:2]) / (np.array(FACEBOX[2:]) - FACEBOX[:2]), .003, .997), seen=code)
    low.b = low.b * 0 - .8; add(low, 'skin', 'head', seen=2)
    x, y, z = rest.p.T; rest.b = -.42 - .4 * (y < 94.5) * (x < 11); add(rest, 'skin', 'head', seen=1)
    f = lambda p: head(p, False); hair = lambda p: head(p, False) - .3 - 2.6 * ramp(hairline(p), .5, 9)
    h = solid(hair, (-25, 94, -20), (22, 142, 20), 1.0, soft=1); h, _ = cut(h, hairline(h.p) - .2); q = beside(h); q[:, 0] = np.abs(q[:, 0] - 3) + 3; q[:, 0] = np.where(h.p[:, 0] < -9, np.minimum(q[:, 0], 44), q[:, 0]); q[:, 1] = np.where((np.abs(h.p[:, 2]) < 10.2) & (h.p[:, 0] < -2), np.minimum(q[:, 1], 165), q[:, 1]); q[:, 1] = np.where(q[:, 0] < 60, np.minimum(q[:, 1], 165), q[:, 1]); add(h, 'hair', 'head', tex=SIDE, uv=on_side(q))
    add(stroke(f, [(-9, 106, 11), (-5.4, 101, 10), (-.6, 97.2, 8.6), (4, 94.6, 7), (8.4, 93, 5.6), (13, 92.5, 3.4)], 1.9, way=(0, -.5, 1)), 'ink', 'head', both=True)
    # the hair's edge: strokes of a dry brush, out of the hair onto the skin
    B2 = lambda pts, w: add(stroke(f, pts, w * 1.2, lift=.3, way=None, taper=(.02, 1.), n=8), 'ink', 'head')
    for s in (1, -1):
        for y in np.linspace(117, 126, 9): l = r.uniform(1.2, 4) * (.6 + .5 * (y < 114)); e = -1.8 - .16 * (y - 113) + .05 * max(y - 116, 0) ** 2 - .6; B2([(e - 1.2, y + .5, s * 11.6), (e + l * .5, y - .3, s * 11.6), (e + l, y - r.uniform(.4, 1.8), s * 11)], r.uniform(.6, 1.4))
    make_hair(hair)


# ---- hair: masses of black with torn, spiky ends, like strokes of a big brush, gathered at the crown ----
TIE = np.array([-14., 137.5, 0.])


def swept(p, path, rad, wide=1.):
    """A thick stroke through the air"""
    q = p.copy(); q[:, 2] /= wide; c = spline(np.array(path) * [1, 1, 1 / wide], 26); return limb(q, c, curve(np.linspace(0, 1, len(rad)), rad, np.linspace(0, 1, 26)), 1.5)


def blades(pts, wide, face, n=18, root=.4, rise=.3, turns=None):
    n = max(n, 16); q = spline(pts, n); s = np.linspace(0, 1, n); al = norm(np.gradient(q, axis=0)); w = wide / 2 * (root + (1 - root) * np.clip(s / rise, 0, 1) ** .7) * (1 - .86 * np.clip((s - .5) / .5, 0, 1) ** 1.5)      # to a long point
    for t in turns or ((-.45, .45) if wide > 6 else (0,)):
        f = np.asarray(face, float) * np.ones((n, 3)); side = norm(np.cross(al, f)); up = norm(np.cross(side, al)); side = side * np.cos(t) + up * np.sin(t); up = norm(np.cross(side, al)); v = np.linspace(-1, 1, 5); p = (q[:, None] + side[:, None] * (w[:, None] * v)[..., None] + up[:, None] * ((1 - v ** 2) * .12 * w[:, None])[..., None]).reshape(-1, 3)
        i = np.arange(n * 5).reshape(n, 5); T = np.concatenate([np.stack([i[:-1, :-1], i[1:, :-1], i[1:, 1:]], -1).reshape(-1, 3), np.stack([i[:-1, :-1], i[1:, 1:], i[:-1, 1:]], -1).reshape(-1, 3)]); add(Mesh(p, normals(p, T), T), 'hair', 'head', 'hair', tex=BRUSH, uv=strip(np.repeat(s, 5), np.tile(v, n)))


# the drawings of his hair: which part of the picture, and what of it is hair
TAILBOX, TAILAREA = (56, -18, 616, 448), [(56, -18), (560, -18), (600, 20), (616, 60), (612, 158), (560, 188), (500, 192), (425, 214), (392, 236), (376, 252), (342, 318), (318, 390), (296, 448), (56, 448)]
LOCKBOX, LOCKAREA = (94, 0, 464, 448), [(97, 74), (112, 30), (136, 10), (152, 14), (160, 0), (170, 12), (196, 0), (206, 8), (246, 0), (464, 0), (464, 448), (256, 448), (222, 392), (186, 384), (179, 374), (197, 350), (198, 272), (180, 205), (171, 160), (160, 122), (140, 104), (110, 88)]
HAIR = {}


def hairs(name, box, area, k, arch=None):
    from PIL import Image, ImageDraw
    a = brush.picture(name); A = ((a[..., :3].max(-1) < 90) & (a[..., 3] > 128)).astype('f4'); up = max(0, -box[1]); A = np.pad(A, ((up, 0), (0, 0)))[box[1] + up:box[3] + up, box[0]:box[2]]; im = Image.fromarray((A * 255).astype('u1')); P = lambda q, k=1: [((x - box[0]) * k, (y - box[1]) * k) for x, y in q]
    if arch: ImageDraw.Draw(im).polygon(P(arch), fill=255)
    im = im.resize((im.width * k, im.height * k), Image.BICUBIC); m = Image.new('L', im.size, 0); ImageDraw.Draw(m).polygon(P(area, k), fill=255); a = brush.blur(np.asarray(im) / 255., k * .4) * (np.asarray(m) > 0); T = np.zeros(a.shape + (4,), 'u1'); T[..., :3] = [int(PAINT['hair'][0][z:z + 2], 16) for z in (0, 2, 4)]; T[..., 3] = (a * 255).clip(0, 255); return T, None


def make_hair(cap):
    HAIR[TAIL] = hairs('Issen-success-Haohmaru', TAILBOX, TAILAREA, 3, [(262, 12), (300, -4), (360, -14), (420, -17), (480, -10), (520, 8), (400, 40)]); HAIR[LOCK] = hairs('clash-HaohmaruA', LOCKBOX, LOCKAREA, 4)
    r = np.random.default_rng(64); d = norm(np.array([-.72, .69, 0.])); 
    def H(pts, wide, thick, face=(0, 0, 1), n=14, root=.35, tip=1., rise=.12):
        if wide > 5.5: add(lock(pts, wide * .55, thick, face=face, n=n, root=root + .2, tip=tip * .8, rise=rise), 'hair', 'head', 'hair')
        blades(pts, wide * 1.45, face, n, root, rise)
    def knot(p): t = (p - TIE) @ d; q = np.linalg.norm(p - TIE - t[:, None] * d, axis=1); a = np.stack([q - 4.2 - .3 * np.cos(t * 3.2), np.abs(t) - 2.4], 1); return np.linalg.norm(np.maximum(a, 0), axis=1) + np.minimum(a.max(1), 0) - .8
    add(solid(knot, TIE - 9, TIE + 9, .8, soft=0), 'wraps', 'head'); add(solid(lambda p: limb(p, [TIE - d * 9, TIE - d * 2, TIE + d * 5], [8.5, 4, 4.6]), TIE - 18, TIE + 14, 1.5), 'hair', 'head')
    # strands swept back over the skull to the tie: grey where the brush ran dry
    for i in range(0): a = 0; u = r.uniform(.05, .5); p0 = np.array([10 - 4 * abs(a), 128 - 4 * a * a, 12.5 * np.sin(a)]); p1 = np.array([-12, 135, 3.5 * np.sin(a)]); q = [p0 + (p1 - p0) * k + (0, 5 * np.sin(k * 3.1), 0) for k in (u, u + .2, u + .42)]; add(stroke(cap, q, r.uniform(.2, .5), lift=1.3), 'gloss', 'head')
    # ponytail and forelock: the drawings themselves, as sheets that wave across him, so that they have body from every side
    def sheets(tex, box, hub, place, size, waves, n, seen=0, turn=0.):
        for depth, freq, phase in waves:
            U, V = np.linspace(0, 1, n), np.linspace(0, 1, int(n * (box[3] - box[1]) / (box[2] - box[0]))); g = np.stack(np.meshgrid(U, V, indexing='ij'), -1); px = np.array(box[:2]) + g * (np.array(box[2:]) - box[:2]); v = (px - hub) * [1, -1]; rad = np.linalg.norm(v, axis=-1); t = np.arctan2(v[..., 1], v[..., 0] * np.sign(place[3]))
            p = np.stack([place[0] + v[..., 0] / size, place[1] + v[..., 1] / size, place[2] + rad / size * (depth * np.sin(freq * t + phase) + turn)], -1).reshape(-1, 3); i = np.arange(len(p)).reshape(px.shape[:2]); a = HAIR[tex][0][..., 3]; H_, W_ = a.shape; T = []
            for x in range(px.shape[0] - 1):
                for y in range(px.shape[1] - 1):
                    if a[int(V[y] * H_):int(V[y + 1] * H_) + 1, int(U[x] * W_):int(U[x + 1] * W_) + 1].max() > 100: T += [(i[x, y], i[x + 1, y], i[x + 1, y + 1]), (i[x, y], i[x + 1, y + 1], i[x, y + 1])]
            m = Mesh(p, normals(p, np.array(T)), T); use = np.unique(m.t); at_ = np.full(len(p), -1); at_[use] = np.arange(len(use)); add(Mesh(m.p[use], m.n[use], at_[m.t]), 'hair', 'head', 'hair', tex=tex, uv=g.reshape(-1, 2)[use].clip(.002, .998), seen=seen)
    s = TIE + d * 3; sheets(TAIL, TAILBOX, (604, 152), (s[0], s[1], 0, -1), 4.5, ((.12, 1.7, .4),), 48, 0, .15); sheets(TAIL, TAILBOX, (604, 152), (s[0], s[1], 0, -1), 4.5, ((.12, 1.7, 2.6),), 48, 0, -.15)
    root = lambda p: limb(p, [s - d * 4, s + d * 5, s + (-13, 11, 0), s + (-24, 10, 0)], [4.6, 5.4, 6.5, 3.]); add(solid(root, s - 40, s + 30, 1.6), 'hair', 'head', 'hair')
    for seen, turn in ((4, -.34), (5, .34)): sheets(LOCK, LOCKBOX, (158, 104), (14.7, 130.4, 0, 1), 6.06, ((.10, 2.2, .5),), 48, seen, turn)     # (away from whoever looks at his face)
    # strands that hang beside the face (those across it are in the picture)
    blades([(1, 132, 9.6), (4, 120, 13.6), (2, 106, 13.6), (-1, 94, 12.4)], 2.2, (.7, 0, 1), 18, .7)


# ---- clothes ---------------------------------------------------------------------------------------------------------
def top(p):
    """The upper garment, bagging over the sash"""
    q = p.copy(); q[:, 2] = np.abs(q[:, 2]); th = np.arctan2(p[:, 2], p[:, 0])
    d = loft(p, [(-6, 28, 20, -21), (4, 30, 21.5, -22.5), (9, 31.5, 24, -24), (15, 35.5, 30, -28), (25, 38, 33, -31), (40, 40.5, 31, -32), (58, 43.5, 29, -32), (70, 42, 25.5, -30), (79, 33, 17, -25), (87, 21, 11, -19.5), (94, 16.5, 8.5, -16.5)], n=2.5)
    d = smin(d, limb(q, [(-6, 88, 16), (-3.5, 76.5, 35), (-2.5, 63, 54)], [7, 14, 24.5]), 5)
    return d - 1.9 * np.sin(th * 9 + p[:, 1] * .12) * ramp(-p[:, 1], -34, -12) * ramp(p[:, 1], 2, 10)


EDGE = [(94, 13), (84, 16), (72, 19.5), (56, 20.5), (40, 18), (26, 11), (15, 1.5), (0, -12)]


def neckline(p):                                        # > 0: cloth
    x, y, z = p.T; front = np.where(x > -4, np.abs(z) - curve(*zip(*EDGE), y), 40.); return np.where(x > -4, front, np.sqrt((x + 4) ** 2 + z ** 2) - 10.5 - .0 * y)


def armhole(p): return -smin(-(49 + (p[:, 1] - 60) * .16 - np.abs(p[:, 2])), p[:, 1] - 38 - .012 * (p[:, 0] + 4) ** 2, 5)      # > 0: cloth


def ruled(a, b, w=512, h=256):
    """A piece of a picture between two lines, pulled straight: along them to the right, from the first to the second downwards"""
    def edit(c, box, k): p, q = spline(np.array(a, float), w), spline(np.array(b, float), w); v = np.linspace(0, 1, h)[:, None, None]; g = ((p * (1 - v) + q * v - box[:2]) * k).astype(int); return c[g[..., 1].clip(0, c.shape[0] - 1), g[..., 0].clip(0, c.shape[1] - 1)]
    return edit


CLOTH = [('1a0017', 'dark', -1), ('000000', 'dark', -1), ('ffffff', 'light', .38), ('a09e97', 'light', -.25), ('5b574d', 'light', -.75), ('d7bc0b', 'light', .38), ('c79703', 'light', -.25), ('9f6c00', 'light', -.75), ('872320', 'light', -.75), ('4a0f0a', 'dark', -1)]
PANELS = {'COAT': ('Super-HaohmaruA', [(366, 200), (380, 200), (400, 204), (440, 226), (468, 265), (477, 320), (479, 372)], [(362, 289), (374, 293), (392, 298), (422, 314), (446, 338), (460, 362), (470, 386)]),
          'COAT2': ('Super-HaohmaruA', [(204, 338), (172, 338), (140, 330), (110, 319), (64, 320)], [(214, 392), (190, 402), (162, 411), (138, 412), (108, 396)]),
          'LEG': ('Super-HaohmaruA', [(300, 334), (284, 356), (262, 380), (240, 402), (226, 446)], [(346, 330), (354, 348), (357, 368), (344, 402), (328, 446)]),
          'GI': ('victory-Haohmaru-B', [(388, 112), (432, 150), (462, 184), (463, 240), (466, 300), (480, 372)], [(510, 134), (511, 180), (511, 240), (511, 290), (508, 330), (500, 372)])}


PANELS['ARM'] = ('Super-HaohmaruA', [(227, 214), (236, 203), (249, 201), (262, 182), (277, 170), (282, 158), (282, 142), (291, 128)], [(226, 236), (240, 243), (259, 238), (268, 230), (273, 214), (281, 200), (289, 184), (301, 166), (309, 148), (315, 127)])
SKINS = [('1a0017', 'ink', 0), ('ffca86', 'skin', .38), ('bc7c49', 'skin', -.25), ('782e0c', 'skin', -.75)]


def panel(k): n, a, b = PANELS[k]; q = np.array(a + b); box = (int(q[:, 0].min()) - 2, int(q[:, 1].min()) - 2, min(512, int(q[:, 0].max()) + 3), min(448, int(q[:, 1].max()) + 3)); return painted(n, box, 6, ruled(a, b, 768, 384), SKINS if k == 'ARM' else CLOTH)


def pieces(m, v, edges):
    """A mesh cut at values of a field: (piece, the field there), one for each interval"""
    v = np.asarray(v, float); rest, f = m, v
    for a, b in zip(edges[:-1], edges[1:]):
        x = b - f; k = Mesh(np.c_[f, f, f], rest.n, rest.t); p, r_ = cut(rest, x); fp, fr = cut(k, x); yield p, fp.p[:, 0], a, b; rest, f = r_, fr.p[:, 0]


def make_top():
    m = solid(top, (-46, -8, -82), (42, 98, 82), 2.2); m, _ = cut(m, m.p[:, 1] + 3); m, _ = cut(m, armhole(m.p) - .8 * wobble(m.p[:, 0] * .5, 3)); g = neckline(m.p); chest = lambda p: {'hips': 1 - ramp(p[:, 1], 0, 16), 'chest': ramp(p[:, 1], 0, 16) * (1 - (s := .75 * ramp(np.abs(p[:, 2]), 28, 52) * ramp(p[:, 1], 52, 74))), 'shoulder_l': s * (p[:, 2] > 0), 'shoulder_r': s * (p[:, 2] <= 0)}
    y, z = m.p[:, 1], np.abs(m.p[:, 2]); th = np.arctan2(m.p[:, 2], m.p[:, 0]); m.b = .12 - .55 * ramp(-np.sin(th * 9 + y * .12), .45, 1) * ramp(-y, -34, -14) - .35 * ramp(-y, -9, -3) - .3 * ramp(z, 30, 36) * ramp(-y, -62, -46) + hollow(top, m, .5, 9.); GROUP[0] = 'light'
    white, _ = cut(m, g - 7.4 + .5 * wobble(m.p[:, 1] * .4, 8)); TH = np.arctan2(white.p[:, 2], white.p[:, 0] + 2); A = np.abs(TH); half = np.pi / 2 + .35
    for sgn in (1, -1):
        w1, _ = cut(white, sgn * white.p[:, 2]); a1 = np.abs(np.arctan2(w1.p[:, 2], w1.p[:, 0] + 2))
        for p, f, a, b in pieces(w1, a1, (0, half, np.pi + .01)):
            t = np.clip((86 - p.p[:, 1]) / 84, 0, 1); lap = curve([0, 40, 86], [.12, .62, .5], p.p[:, 1]); v = (f - lap) / (half - lap) if a == 0 else (.14 + .86 * (np.pi - f) / (np.pi - half)); p.n = norm(p.n); add(p, 'light', chest, tex=GI, uv=np.stack([t, np.clip(v, 0, 1)], 1).clip(.004, .996))
    add(rim(white, 2.5), 'light', chest); arms, _ = cut(inside(white, 1.6), z.min() * 0 + np.abs((inside(white, 1.6)).p[:, 2]) - 26); add(arms, 'lining', chest)
    band = solid(lambda p: top(p) - 1.5, (-46, -8, -52), (42, 98, 52), 1.8); band, _ = cut(band, band.p[:, 1] + 3); g = neckline(band.p); band, _ = cut(band, g); band, _ = cut(band, 8.6 - neckline(band.p)); band.b = band.b * 0 - .75; add(band, 'dark', chest); add(rim(band, 3.4), 'dark', chest)
    for off, y0, y1, w in ((5.2, 88, 62, 3.6), (3.4, 60, 36, 2.6), (5.4, 38, 20, 2.4)): add(stroke(lambda p: top(p) - 1.5, [(30, y, float(curve(*zip(*EDGE), np.array([float(y)]))[0]) + off) for y in np.linspace(y0, y1, 6)], w, way=(1, 0, 0), lift=.35), 'sheen', chest, both=True)


def about(p, a, b): return ramp(p[:, 2], -14, 14) * ramp(-p[:, 1], a, b), (1 - ramp(p[:, 2], -14, 14)) * ramp(-p[:, 1], a, b)


SKIRT = [(4, 29, 20.5, -21.5), (-12, 39, 29, -32), (-40, 51, 37, -45), (-75, 62, 44, -60), (-120, 77, 54, -78)]


def make_skirt():
    """What hangs of it below the sash: open ahead, the left side over the right; torn, with black flames up from the edge"""
    r = np.array(SKIRT, float)
    def at(u, y):                                                       # u: round him in radians from ahead, to his left
        w, f, b = (curve(r[:, 0], r[:, k], y) for k in (1, 2, 3)); w = w + 1.5 * np.sin(u * 8 + .6) * ramp(-y, 10, 90); c, s = np.cos(u), np.sin(u); n = 2 / 2.3; x = np.sign(c) * np.abs(c) ** n; z = np.sign(s) * np.abs(s) ** n
        k = 1 + .035 * np.sin(u * 11) * ramp(-y, 12, 90); over = np.where(u < 1, 1.9 * (1 - ramp(u, .1, .9)), 0); return np.stack([(f + b) / 2 + (f - b) / 2 * x * k + over, y, w * z * k], 1)
    U = np.linspace(-.16, 2 * np.pi - .02, 230); V = np.linspace(2, -122, 58); m = sheet(at, U, V, out=lambda p: p * [1, 0, 1]); u, y = (g.ravel() for g in np.meshgrid(U, V, indexing='ij'))
    hem = -99 - 9 * np.cos(u) ** 2 * (np.cos(u) > 0) + 4 * np.exp(-((u - np.pi) / .7) ** 2) + 5 * wobble(u * 3, 5); j7 = (u + .17) / (2 * np.pi + .17) * 7; f7 = j7 - np.floor(j7); torn = hem + 10 - 16 * (1 - np.abs(2 * f7 - 1 + .35 * np.sin(np.floor(j7) * 2.4))).clip(0, 1) ** .8 + 5 * teeth(u * 9, 11) ** 2.2; T = 7; k = u * T / (2 * np.pi) + .5; j = k - np.floor(k); tall = np.array([50, 42, 58, 48, 60, 46, 56, 50])[np.clip(np.floor(k).astype(int), 0, 7)]
    fl = hem + 10 + tall * np.clip(1 - np.abs(j - .5 + .06 * np.sin(k * 5)) * 2, 0, 1) ** 1.35 + 5 * wobble(u * 14, 21) * ramp(-y, 40, 80); edge = np.minimum(u + .16, 2 * np.pi - .02 - u) * 34 - 7.5 - 1.2 * wobble(y * .2, 4)
    v = -np.sin(u * 11 + .5 * np.sin(y * .05)); m.b = .12 - .5 * ramp(v, .2, .38) * ramp(-y, 8, 40) - .5 * ramp(v, .72, .86) * ramp(-y, 20, 50) - .5 * ramp(y, -9, -2)
    m, _ = cut(m, y - torn) if False else (m, None); k0 = Mesh(np.c_[u, u, u], m.n, m.t); m, k0 = cut(m, y - torn)[0], cut(k0, y - torn)[0]; u1 = k0.p[:, 0]
    W = lambda p: (lambda l, r: {'hips': 1 - .92 * (l + r), 'thigh_l': .92 * l, 'thigh_r': .92 * r})(*about(p, 8, 60))
    slit = np.where(m.p[:, 0] > 0, np.abs(m.p[:, 2]) - 1 - .2 * np.maximum(-m.p[:, 1] - 8, 0) - 1.2 * wobble(m.p[:, 1] * .2, 4), 50.); u1 = cut(Mesh(np.c_[u1, u1, u1], m.n, m.t), slit)[0].p[:, 0]; m = cut(m, slit)[0]
    edges = np.linspace(-.17, 2 * np.pi, 8)
    for n, (p, f, a, b) in enumerate(pieces(m, u1, edges)):                # panel by panel, as drawn; every other one turned over
        v = (f - a) / (b - a); add(p, 'light', W, 'coat', tex=(COAT, COAT, COAT2, COAT, COAT2, COAT2, COAT)[n], uv=np.stack([np.clip(-p.p[:, 1] / 112, 0, 1), v if n % 2 else 1 - v], 1).clip(.004, .996))
    ins = inside(m, 1.1); ins.b = ins.b * 0 - 1; add(ins, 'dark', W, 'coat')


def trousers(p, folds=True):
    q = p.copy(); q[:, 2] = np.abs(q[:, 2]); y = p[:, 1]; hip = loft(p, [(8, 25, 17, -18), (-6, 31, 22, -24), (-30, 41, 28, -34), (-56, 39, 26, -33), (-66, 28, 18, -25)], n=2.3); zc = curve([-200, -104, -26], [34.5, 30, 22], y); th = np.arctan2(q[:, 2] - zc, q[:, 0] + 3); f = 0
    if folds: f = (np.sin(th * 7 + 1.2) * 1.5 + np.sin(th * 4 + 2 + y * .02) * 1.2) * 1.25 * ramp(-y, 40, 150) * ramp(q[:, 2], 2, 14)
    leg = loft(np.c_[q[:, 0], y, q[:, 2] - zc], [(-10, 15, 22, -26), (-40, 21, 28, -34), (-70, 25, 31, -39), (-104, 29.5, 33, -42), (-150, 32, 36, -44), (-202, 34, 39, -47)], n=2.7) - f; return smin(hip, leg, 7)


def make_trousers():
    m = solid(trousers, (-62, -206, 0), (54, 6, 76), 2.8); m, _ = cut(m, m.p[:, 2] - .02); full = m + m.mirrored(); y = full.p[:, 1]
    q = np.abs(full.p[:, 2]); th = np.arctan2(q - curve([-200, -104, -26], [34.5, 30, 22], y), full.p[:, 0] + 3); side = np.sign(full.p[:, 2]); a = th * 9 + 40 * side; hem = -190 + 1.5 * np.sin(th * 3); lo = hem + 10 * teeth(a * .7, 7) ** 1.3; full.b = .12 - .6 * ramp(-(np.sin(th * 7 + 1.2) + .8 * np.sin(th * 4 + 2 + y * .02)), .85, 1.6) * ramp(-y, 70, 150) - .3 * ramp(-q, -9, -2) * ramp(y, -150, -60) + hollow(trousers, full, .3, 10.)
    v = y - lo; blk = hem + 17 + 40 * (1 - np.abs(2 * ((a * .30 + .5 * np.sin(a * .35)) % 1) - 1)) ** 2.6 + 9 * teeth(a * 1.7, 9) ** 2.4 - y; K = lambda f: Mesh(np.c_[f, f, f], full.n, full.t); m, _ = cut(full, v); b = cut(K(blk), v)[0].p[:, 0]; black, white = cut(m, b); black.b = black.b * 0 - 1
    def W(p):
        s = p[:, 2] > 0; t = ramp(-p[:, 1], 14, 58); k = ramp(-p[:, 1], 88, 122); mid = .5 * (1 - ramp(np.abs(p[:, 2]), 0, 12)) * (1 - ramp(-p[:, 1], 60, 80)); L = np.where(s, 1 - mid, mid); return {'hips': 1 - t, 'thigh_l': t * (1 - k) * L, 'thigh_r': t * (1 - k) * (1 - L), 'shin_l': t * k * L, 'shin_r': t * k * (1 - L)}
    add(black, 'dark', W, 'trouser legs'); white, _ = cut(white, -4 - white.p[:, 1])
    for sgn in (1, -1):
        leg, _ = cut(white, sgn * white.p[:, 2]); q = leg.p * [1, 1, sgn]; a1 = np.arctan2(q[:, 2] - curve([-200, -104, -26], [34.5, 30, 22], q[:, 1]), q[:, 0] + 3); a1 = np.mod(a1 + np.pi / 2, 2 * np.pi)
        t3 = a1[leg.t]; leg.t = leg.t[np.ptp(t3, axis=1) < np.pi] if False else leg.t; over = np.ptp(t3, axis=1) > np.pi; keep_ = Mesh(leg.p, leg.n, leg.t[~over], leg.b)
        for p, f, a, b in pieces(keep_, a1, (0, np.pi, 2 * np.pi)): add(p, 'light', W, 'trouser legs', tex=LEG, uv=np.stack([np.clip((-24 - p.p[:, 1]) / 154, 0, 1) * (1 if a == 0 else .8) + (0 if a == 0 else .06), np.clip((f - a) / np.pi if a == 0 else 1 - (f - a) / np.pi, 0, 1)], 1).clip(.004, .996))
        seam = Mesh(leg.p, leg.n, leg.t[over], leg.b * 0 - .75); add(seam.tidy() if hasattr(seam, 'tidy') and seam.tidy() is not None else seam, 'light', W, 'trouser legs')
    GROUP[0] = 'light'; low, _ = cut(m, -30 - m.p[:, 1]); lin = inside(low, 1.1); lin.b = lin.b * 0 - .75; add(lin, 'light', W, 'trouser legs')


def make_sash():
    GROUP[0] = ''
    def ringed(p): return np.maximum(np.abs(loft(p, [(-9, 34, 25.5, -27), (13, 34, 25.5, -27)], n=2.4)) - 1.6 - .5 * np.cos(p[:, 1] * 1.05 + .5 * np.sin(p[:, 2] * .2)), np.abs(p[:, 1] - 2 - .7 * np.sin(p[:, 2] * .12)) - 6)
    m = solid(ringed, (-33, -8, -41), (33, 12, 41), 1.2, soft=0); m.b = -.6 * ramp(-np.cos(m.p[:, 1] * 1.05 + .5 * np.sin(m.p[:, 2] * .2)), .6, 1); add(m, 'sash', 'hips')
    knot = lambda p_: (lambda p: smin(ball(p, (26.5, 2.5, 1), (5, 6, 6.6)), smin(limb(p, [(26, 3, 3), (28, 6, 10)], [3.4, 3.6]), limb(p, [(26, 3, -1), (28, 5, -8)], [3.4, 3.4]), 1), 1.4))(p_ - [2.5, 0, 0]); k = solid(knot, (20, -8, -14), (39, 14, 16), 1., soft=1); add(k, 'sash', 'hips')
    [add(stroke(knot, q, 1., way=(1, 0, 0)), 'ink', 'hips') for q in ([(34.5, 6.5, 2), (34.5, 2, 4.6), (34.5, -2, 3.4)], [(34.5, 6, -1), (34.5, 2, -3.4), (34.5, -1.5, -2.4)], [(34.5, 5.6, 5), (34.5, 6.6, 9)])]
    for z0, z1, l, w, seed in ((3.5, 13, 66, 11.5, 1), (-2.5, -11, 56, 10.5, 2)):
        def tail(u, v): s = v; c = np.stack([29.5 + 9 * np.sin(np.clip(s * 2.2, 0, 1.57)) + 9 * s, -1 - l * s, z0 + (z1 - z0) * s ** .8], 1); ww = w * (.42 + .58 * ramp(s, 0, .5)); return c + np.stack([1.3 * np.sin(u * 5 + 1) * ramp(s, 0, .3), 0 * u, ww * u / 2], 1)
        U, V = np.linspace(-1, 1, 13), np.linspace(0, 1, 34); m = sheet(tail, U, V, out=lambda p: np.tile([1., 0, 0], (len(p), 1))); u, v = (g.ravel() for g in np.meshgrid(U, V, indexing='ij')); m.b = .1 - .6 * ramp(-np.sin(u * 5 + 1), .4, 1); m, _ = cut(m, 1 - .13 * teeth(u * 2.4, seed + 30) - .1 * (1 + u * np.sign(z1)) - v)
        add(m, 'sash', 'hips', 'sash'); add(inside(m, .9), 'sash', 'hips', 'sash')


# ---- feet ------------------------------------------------------------------------------------------------------------
def make_feet():
    # split-toed socks, straw sandals, red wraps up under the trousers
    def sock(p):
        d = smin(limb(p, [(-6, -207, 21.5), (4, -205, 21.5), (18, -209.5, 23), (31, -213, 24)], [8.2, 8.6, 6.8, 4.6], 3), limb(p, [(-2, -196, 21.5), (0, -180, 22)], [8, 9]), 5); d = smin(d, limb(p, [(20, -212, 18.5), (35, -214, 18)], [4.4, 3.6]), 1.2); d = smin(d, limb(p, [(20, -212, 26), (33, -214, 27)], [4.8, 3.6]), 2.4); return np.maximum(d, -216.8 - p[:, 1])
    def sole(p): q = np.abs(p[:, 1] + 218.2) - .6; a = limb(np.c_[p[:, 0], 0 * p[:, 0], p[:, 2]], [(-8, 0, 21.5), (12, 0, 22), (30, 0, 23)], [9.6, 9.8, 11.2]); return np.linalg.norm(np.maximum(np.stack([q, a + 1], 1), 0), axis=1) + np.minimum(np.maximum(q, a + 1), 0) - 1
    w = lambda p: {'shin_l': ramp(p[:, 1], -200, -186), 'foot_l': 1 - ramp(p[:, 1], -200, -186)}
    m = solid(sock, (-20, -222, 6), (46, -172, 40), 1.3, soft=1); top_, low = cut(m, m.p[:, 1] + 199 + .28 * (m.p[:, 0] - 4)); add(low, 'tabi', w, both=True)
    def wrap(p): s = (p[:, 1] - p[:, 0] * .25) / 5; return sock(p) - .8 - 1. * (s - np.floor(s))
    r = solid(wrap, (-20, -222, 6), (46, -172, 40), 1.1, soft=0); r, _ = cut(r, r.p[:, 1] + 200 + .28 * (r.p[:, 0] - 4)); r, _ = cut(r, -174 - r.p[:, 1]); s = (r.p[:, 1] - r.p[:, 0] * .25) / 5; add(r, 'wraps', w, both=True)
    for i in range(6): t = np.linspace(i * 1.1, i * 1.1 + 1.6, 9) * np.pi; add(stroke(wrap, np.stack([12 * np.cos(t), -178 - 4.6 * t / 2 / np.pi + 2 * np.cos(t), 22 + 12 * np.sin(t)], 1), 1.2, taper=(.4, .4), lift=.3), 'ink', w, both=True)
    add(solid(sole, (-22, -222, 6), (46, -214, 40), 1.1, soft=0), 'straw', 'foot_l', both=True); F = lambda pts, wd, c='wraps', **k: add(stroke(lambda p: sock(p) - .3, pts, wd, **k), c, 'foot_l', both=True)
    flat = dict(taper=(.02, .02)); F([(27, -204, 21.6), (17, -200, 24), (8, -203, 31), (0, -212, 32)], 2.6, lift=.7, **flat); F([(27, -204, 21.6), (17, -200, 20), (8, -203, 13), (0, -212, 12)], 2.6, lift=.7, **flat); F([(38, -210, 21.7), (30, -205, 21.6), (24, -202, 21.8)], 1.3, 'ink', lift=.2)


# ---- what he carries (each in its own frame) ----
def make_gear():
    bend = lambda x: .00062 * x ** 2; n = 40; s = np.linspace(0, 1, n); x = 157 * s; half = 4.4 * (1 - .22 * s); point = ramp(s, .93, 1.0); up = bend(x)       # X to the tip, Y to the back of the blade
    row = [('b', half, 0 * s), ('r', half * .25, 0 * s + .95), ('e', -half, 0 * s)]; bk = np.stack([x - 1.5 * point, up + half * (1 - 1.6 * point), 0 * x], 1); rd = np.stack([x - .7 * point, up + half * .3 * (1 - 3 * point), 0 * x + .95 * (1 - point)], 1); ed = np.stack([x, up - half * (1 - point * .55), 0 * x], 1)
    def side(k):
        f = np.array([1, 1, k]); out = []
        for a, b, nn in ((bk, rd, (0, .45, k)), (rd, ed, (0, -.2, k))): p = np.concatenate([a * f, b * f]); i = np.arange(n - 1); out.append(facing(Mesh(p, np.tile(norm(np.array(nn, float)), (2 * n, 1)), np.concatenate([np.stack([i, i + 1, i + n], 1), np.stack([i + 1, i + n + 1, i + n], 1)]), 1.)))
        return out
    for k in (1, -1): a, b = side(k); a.b[:] = -.1; add(a, 'steel', 'sword'); add(b, 'steel', 'sword')
    collar = lambda p: loft(p[:, [1, 0, 2]], [(-.5, 1.7, 4.3, -4.3), (7, 1.5, 4.1, -4.1)], n=3); add(solid(collar, (-2, -6, -3), (9, 6, 3), .7, soft=0), 'gold', 'sword')
    def guard(p): q = np.stack([np.abs(p[:, 0]) - .5, (np.abs(p[:, 1]) ** 4 + np.abs(p[:, 2]) ** 4) ** .25 - 8.2 + .7 * np.cos(4 * np.arctan2(p[:, 2], p[:, 1]))], 1); return np.linalg.norm(np.maximum(q, 0), axis=1) + np.minimum(q.max(1), 0) - .7
    add(solid(guard, (-3, -11, -11), (3, 11, 11), .8, soft=0), 'gold', 'sword')
    hy = lambda x: .0011 * x ** 2; hilt = lambda p: loft(np.c_[p[:, 1] - hy(p[:, 0]), -p[:, 0], p[:, 2]], [(0, 2.5, 3.5, -3.5), (35, 2.2, 3.1, -3.1), (72, 2.5, 3.5, -3.5)], n=2.3); h = solid(hilt, (-74, -6, -5), (1, 12, 5), .9, soft=0); h, _ = cut(h, h.p[:, 0] + 69); add(h, 'hilt', 'sword'); cap = solid(lambda p: np.maximum(hilt(p) - .7, p[:, 0] + 67.5), (-75, -6, -6), (-66, 14, 6), .7, soft=0); add(cap, 'gold', 'sword')
    for i in range(9):
        a = -4 - i * 7.2
        for k in (1, -1):
            for t in (1, -1): add(stroke(hilt, [(a, hy(a) + 2.3 * t, 3 * k), (a - 3.6, hy(a), 3 * k), (a - 7.2, hy(a) - 2.3 * t, 3 * k)], 1.3, way=(0, 0, k), lift=.3, taper=(.05, .05)), 'ink', 'sword')
    sy = lambda x: .00052 * x ** 2; saya = lambda p: loft(np.c_[p[:, 1] - sy(p[:, 0]), p[:, 0], p[:, 2]], [(0, 3.3, 5.4, -5.4), (90, 3.1, 5.1, -5.1), (172, 2.9, 4.6, -4.6)], n=2.6) - .4; m = solid(saya, (-2, -8, -6), (175, 24, 6), 1.2, soft=0)
    x = m.p[:, 0]; ends = np.minimum(np.minimum(np.abs(x - 6) - 5, np.abs(x - 27) - 2.4), np.abs(x - 168) - 6); red, black = cut(m, -ends); add(black, 'saya', 'scabbard'); add(red, 'cord', 'scabbard')
    for z in (1, -1): add(stroke(saya, [(32, sy(32) + 2.6, 4 * z), (95, sy(95) + 2.6, 4 * z), (160, sy(160) + 2.4, 4 * z)], 1.1, way=(0, 0, z), lift=.2, taper=(.1, .4)), 'gloss', 'scabbard')
    g = lambda p: smin(ball(p, (.80, 0, 0), .2), ball(p, (.50, 0, 0), .125), .06); K = 60.; big = lambda p: smin(g(p / K) * K, limb(p, [(20, 0, 0), (24, 0, 0)], [2.6, 3]), 1); m = solid(big, (14, -14, -14), (62, 14, 14), 1.3); m.p /= K; add(m, 'gourd', 'charm')
    m = solid(lambda p: np.minimum(limb(p, [(0, 0, 0), (18, 0, 0)], [.9, .9]), np.maximum(ball(p, (36.5, 0, 0), (2.2, 7, 7)), -1e3)), (-2, -9, -9), (42, 9, 9), .8, soft=0); m.p /= K; add(m, 'cord', 'charm')


# ---- pictures: from the player's own copy of the games' artwork (brush.py) ----
INSIDE = [(0, 58), (150, 58), (150, 100), (140, 118), (160, 143), (168, 160), (171, 180), (173, 200), (174, 214), (169, 224), (172, 230), (176, 248), (180, 262), (178, 269), (174, 272), (165, 272), (160, 277), (156, 284), (161, 288), (155, 296), (151, 310), (152, 323), (142, 330), (118, 334), (104, 331), (90, 322), (74, 308), (60, 296), (46, 282), (36, 266), (30, 250), (0, 240)]


DRAWN = INSIDE[:9] + [(169, 226), (174, 236), (178, 248), (182, 260), (185, 268), (183, 274), (177, 276), (165, 274), (160, 276), (159, 282), (156, 285), (148, 287), (143, 293), (141, 300), (142, 304), (140, 309), (137, 315), (137, 335), (128, 339), (124, 343), (106, 341), (92, 330), (80, 319), (68, 307), (60, 299), (46, 282), (36, 266), (30, 250), (0, 240)]     # inside its outline, bared teeth and all


def shut(c, box, k):
    """The clash's profile without its mouth: the cheeks beside the victory portrait"""
    from PIL import Image, ImageDraw
    P = lambda pts, dx=0, dy=0: [((x + dx - box[0]) * k, (y + dy - box[1]) * k) for x, y in pts]; old = c.copy(); im = Image.fromarray(c.astype('u1')); d = ImageDraw.Draw(im); LIGHT, MID, DARK, INK = 3, 5, 7, 0
    d.polygon(P([(66, 300), (80, 284), (76, 276), (84, 268), (98, 255), (124, 256), (138, 270), (150, 279), (162, 281), (192, 290), (192, 344), (0, 344), (0, 300), (40, 284), (58, 298)]), fill=LIGHT); d.polygon(P([(40, 270), (72, 292), (92, 300), (112, 324), (100, 344), (0, 344), (0, 270)]), fill=MID)
    d.polygon(P([(169, 238), (192, 238), (192, 273), (177, 270), (170, 260)]), fill=LIGHT); d.polygon(P([(39, 268), (56, 268), (56, 288), (39, 288)]), fill=MID); c = np.asarray(im).copy()
    return within(c, box, k, INSIDE)


def bare_teeth(c, box, k): return within(c, box, k, DRAWN)


def calm(c, box, k):
    """The same with his own closed mouth, out of the victory portrait: how he usually looks"""
    from PIL import Image, ImageDraw
    c = np.asarray(shut(c, box, k)); a = brush.tones('victory-Haohmaru-B', (280, 224, 334, 256), k, ['000000', 'e9b47c', 'de8f4d', 'be6c31', '782f12']); a = np.array([0, 3, 5, 0, 0])[a]; P = lambda pts: [((x - box[0]) * k, (y - box[1]) * k) for x, y in pts]
    A = np.linalg.solve(np.array([[116, 297.5, 1], [158, 293.5, 1], [137, 309, 1.]]), np.array([[326, 229], [286, 232], [300, 245.]])); m = Image.new('L', c.shape[::-1], 0); ImageDraw.Draw(m).polygon(P([(110, 290), (126, 288.5), (150, 287.5), (161, 288), (155, 296), (151, 310), (152, 318), (138, 318), (120, 312), (110, 303)]), fill=1)
    gy, gx = np.mgrid[0:c.shape[0], 0:c.shape[1]]; q = np.stack([gx / k + box[0], gy / k + box[1], np.ones(gx.shape)], -1) @ A; at = ((q - (280, 224)) * k).astype(int); return np.where(np.asarray(m) > 0, a[at[..., 1].clip(0, a.shape[0] - 1), at[..., 0].clip(0, a.shape[1] - 1)], c)


def within(c, box, k, edge):
    from PIL import Image, ImageDraw
    P = lambda pts: [((x - box[0]) * k, (y - box[1]) * k) for x, y in pts]; im = Image.new('L', c.shape[::-1])
    m = Image.new('L', im.size, 0); ImageDraw.Draw(m).polygon(P(edge), fill=1); m = np.asarray(m) > 0; m = m[::k, ::k]; e = c[::k, ::k].copy(); skin = m & (e >= 3) & (e < 9); f = np.where(skin, e, 255).astype(int)                # beyond it: as the skin next to it
    for _ in range(220):
        if not (f == 255).any(): break
        for ax, st in ((0, 1), (0, -1), (1, 1), (1, -1)): g = np.roll(f, st, ax); f = np.where(f == 255, g, f)
    big = np.kron(m, np.ones((k, k), bool)); return np.where(big, c, np.kron(f, np.ones((k, k), int)))


def painted(name, box, scale, edit=None, kinds=None):
    """A piece of a picture as the shader wants it: skin of one colour, how light each place is drawn in alpha, and ink."""
    kinds = kinds or [('000000', 'ink', 0), ('323232', 'gloss', .38), ('373737', 'gloss', .38), ('ffca86', 'skin', .38), ('e9b47c', 'skin', .38), ('f7a15a', 'skin', -.25), ('de8f4d', 'skin', -.25), ('ce6d2c', 'skin', -.75), ('be6c31', 'skin', -.75), ('782f12', 'hatch', 0), ('e9e9e9', 'eye', .34), ('ffffff', 'eye', .34), ('8c8c8c', 'spine', 0)]
    c = brush.tones(name, box, scale, [k for k, *_ in kinds]); c = edit(c, box, scale) if edit else c; T = np.zeros(c.shape + (4,), 'u1'); M = np.zeros(c.shape + (12,), 'u1')
    for i, (_, p, b) in enumerate(kinds):
        h, a = PAINT[p]; T[c == i] = [int(h[z:z + 2], 16) for z in (0, 2, 4)] + [int(b * 120 + 128)]
        if a: M[c == i, AREAS.index(a)] = 255
    return T, M[::2, ::2]


def inks(paint='ink'):
    a = np.concatenate(list(brush.strokes())); T = np.zeros(a.shape + (4,), 'u1'); T[..., :3] = [int(PAINT[paint][0][z:z + 2], 16) for z in (0, 2, 4)]; T[..., 3] = (a * 255).clip(0, 255); return T, None


# ---- the file (models3d.h) ---------------------------------------------------------------------------------------------
def write(out):
    ch = json.load(open(os.path.join(HERE, 'characters.json'), encoding='utf-8'))['haohmaru']; own = json.load(open(os.path.join(HERE, 'haohmaru.json'), encoding='utf-8')); parts, props, sets = [], [], []; order = own.get('faces', []); fc, of = {}, {}
    for game, p in ch['parts'].items():
        if p.get('variant'): continue
        first = len(parts); at = lambda i: int(p['base'], 16) + p['step'] * int(i); [fc.update({(game, at(i)): 1 for i in ids}) for k, ids in p['faces'].items() if k in order]
        for bone, ids in p['bones'].items(): parts += [(game, at(i), int(bone), 0) for i in ids]
        parts += [(game, at(i), 4, 4) for i in p['hands']] + [(game, at(i), 5, 2) for i in p['hidden']]
        for k in CARRIED:
            for i, (o, x, y) in p['carried'].get(k, {}).items():
                props.append((game, at(i), CARRIED[k], np.array([x, y, np.cross(x, y) / max(np.linalg.norm(x), 1e-9), np.array(o) / UNIT])))
                if k == 'charm': parts.append((game, at(i), 0, 2))
        w = {**ch['palette'], **p.get('palette', {})}; sets.append(np.array([int(w[x][n], 16) if x else 1 - n for n in (0, 1) for x in AREAS], 'u1').tobytes() + np.array([[int(p['home'].get(x, 'ffffff')[n:n + 2], 16) / 255 for n in (0, 2, 4)] for x in AREAS], '<f4').tobytes()); of.update({(g, r): len(sets) for g, r, *_ in parts[first:]})
    V, I, loose, n, k = [], [], [], 0, 0; recipes = {x['name']: x for x in own['cloth']}
    secs = {}
    for m, paint, W, cl, tex, uv, seen in sorted(PIECES, key=lambda x: (x[4], x[6], x[3] or '')):
        v = np.zeros(len(m.p), [('p', '<f4', 3), ('n', '<f4', 3), ('uv', '<f4', 2), ('b', 'u1', 4), ('w', 'u1', 4)]); v['p'] = m.p / UNIT; v['n'] = norm(m.n); v['uv'][:, 0] = (np.clip(m.b, -1, 1) * 120 + 128) / WIDE; v['uv'][:, 1] = (ROWS[paint] + .5) * ROW / TALL
        if uv is not None: v['uv'] = uv
        secs.setdefault((tex, seen), [k, 0])[1] += m.t.size
        o = np.argsort(-W, 1)[:, :4]; w = np.take_along_axis(W, o, 1); w = np.floor(255 * w / w.sum(1, keepdims=True)).astype(int); w[:, 0] += 255 - w.sum(1); v['b'], v['w'] = o, w; V.append(v); t = m.t.ravel() + n
        if cl: loose.append((recipes[cl], k, len(t)))
        I.append(t); n += len(v); k += len(t)
    V, I = np.concatenate(V), np.concatenate(I).astype('<u4'); made = nets.make(V, I, loose, UNIT); T = np.zeros((TALL, WIDE, 4), 'u1'); M = np.zeros((TALL // 2, WIDE // 2, 12), 'u1')
    for c, i in ROWS.items():
        h, a = PAINT[c]; T[i * ROW:(i + 1) * ROW, :, :3] = [int(h[z:z + 2], 16) for z in (0, 2, 4)]
        if a: M[i * ROW // 2:(i + 1) * ROW // 2, :, AREAS.index(a)] = 255
    T[..., 3] = np.arange(WIDE)
    pics = [(T, M), painted('victory-Haohmaru-B', FACEBOX, 6), painted('clash-HaohmaruA', SIDEBOX, 6, bare_teeth), inks(), inks('sheen'), painted('victory-Haohmaru-B', CHESTBOX, 6), *(panel(k) for k in ('COAT', 'COAT2', 'LEG', 'GI')), HAIR[TAIL], HAIR[LOCK], panel('ARM'), painted('clash-HaohmaruA', SIDEBOX, 6, shut), painted('clash-HaohmaruA', SIDEBOX, 6, calm)]
    with open(out, 'wb') as f:
        f.write(b'HNM5' + struct.pack('<I', len(parts)) + b''.join(struct.pack('<12sIBBBB', g.encode(), r, b, q, fc.get((g, r), 0), of.get((g, r), 0)) for g, r, b, q in parts)); f.write(struct.pack('<I', len(props)) + b''.join(struct.pack('<12sIB3x', g.encode(), r, b) + m.astype('<f4').tobytes() for g, r, b, m in props))
        f.write(np.array([[np.array(GRIP[s][0]) / UNIT, norm(np.array(GRIP[s][1]))] for s in 'lr'], '<f4').tobytes() + np.array([[0, -.7071, .7071], [0, -.7071, -.7071]], '<f4').tobytes() + (np.array(own['seat'], '<f4') / np.float32(UNIT)).tobytes()); f.write(struct.pack('<I', len(sets)) + b''.join(sets))
        J = np.array(ch['joints'], '<f4'); J[2] += own['seat'][0]; J[6] += own['seat'][1]; f.write((J / np.float32(UNIT)).tobytes()); f.write(struct.pack('<4I', len(V), len(I), len(secs), len(pics)) + V.tobytes() + I.tobytes() + b''.join(struct.pack('<IIiI', a, n, t, (2, 6, 6, 3, 3, 6, 6, 6, 6, 6, 3, 3, 6, 6, 6)[t] | (seen & 7) << 16 | (seen >> 3) << 8) for (t, seen), (a, n) in sorted(secs.items())) + b''.join(struct.pack('<2I', t.shape[1], t.shape[0]) + t.tobytes() for t, _ in pics))
        ms = [(i, m) for i, (_, m) in enumerate(pics) if m is not None]; f.write(struct.pack('<I', len(ms)) + b''.join(struct.pack('<3I', i, m.shape[1], m.shape[0]) + b''.join(m[..., c:c + 4].tobytes() for c in (0, 4, 8)) for i, m in ms)); nets.write(f, made, own['bodies'], BONES, UNIT)
    print(f'{os.path.normpath(out)}: {len(V)} vertices, {len(I) // 3} triangles, {os.path.getsize(out) / 1e6:.1f} MB')


TALL = 1
while TALL < len(PAINT) * ROW: TALL *= 2


def proportions():
    """Every part as broad as the original's (native.py): arms, hands, feet, head"""
    arm_ = lambda W: W[:, [B[k] for k in ('upperarm_l', 'forearm_l', 'shoulder_l', 'upperarm_r', 'forearm_r', 'shoulder_r')]].sum(1)
    skin = [(m, W) for m, paint, W, *_ in PIECES if paint in ('skin', 'wraps') and len(W) and arm_(W).max() > .97 and m.p[:, 1].min() > -60]
    table = native.arms('haohmaru', np.concatenate([m.p for m, _ in skin]), np.concatenate([arm_(W) > .97 for _, W in skin])) if skin else None
    for m, paint, W, *_ in PIECES:
        m.p, m.n = np.array(m.p, float), np.array(m.n, float)
        if table is not None: m.p, m.n = native.fill(m.p, m.n, arm_(W), table)
        m.p, m.n = native.swell(m.p, m.n, W[:, B['head']], np.array([0, 100, 0.]), (1, 1, 1.13))
        for k, s in (('l', 1), ('r', -1)):
            m.p, m.n = native.swell(m.p, m.n, W[:, B['hand_' + k]], np.array([0, -31.5, 50.5 * s]) + GRIP[k][0], (1.17, 1.17, 1.1)); m.p, m.n = native.swell(m.p, m.n, W[:, B['foot_' + k]], np.array([-8, -220, 21.5 * s]), (1.2, 1, 1.28))


def main():
    a = argparse.ArgumentParser(description=__doc__.split('\n')[0]); a.add_argument('--only', default='', help='for trying things: only these pieces (head,hands...)'); a.add_argument('--out', default=os.path.join(HERE, '..', '..', 'recomp', 'models', 'haohmaru.hnm')); o = a.parse_args()
    for f in (make_body, make_hands, make_head, make_top, make_skirt, make_trousers, make_sash, make_feet, make_gear):
        if not o.only or f.__name__[5:] in o.only.split(','): f()
    deepen(); proportions(); os.makedirs(os.path.dirname(os.path.abspath(o.out)), exist_ok=True); write(o.out)


if __name__ == '__main__': main()
