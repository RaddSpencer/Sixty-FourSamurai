"""The games' own proportions: how thick a fighter's arms are at each height, measured on the original's parts standing upright, and a
way to give a replacement model the same. Heights and places in the game's units, his left side."""
import numpy as np

# height: back, front, inner side, outer side (Haohmaru, Warriors Rage; shoulder to wrist)
ARMS = {'haohmaru': [(77, -16, 16, 34, 66), (70, -19, 19, 33, 68), (63, -17, 17, 35, 68), (56, -17, 17, 37, 65), (49, -19, 18, 36, 65), (42, -19, 20, 35, 66), (35, -16, 18, 36, 65), (28, -14, 15, 39, 62),
                     (21, -13, 12, 41, 61), (17, -15, 12, 40, 63), (10, -15, 15, 38, 66), (3, -15, 17, 38, 66), (-4, -15, 16, 40, 65), (-11, -13, 12, 43, 63), (-18, -11, 10, 45, 62), (-25, -10, 9, 46, 61)]}


def arms(who, P, probe):
    """What it takes to bring the arms (probe: the places on their skin) to the original's girth: height, middle, scale and new middle for x and z"""
    q = P[probe] * [1, 1, 1]; q[:, 2] = np.abs(q[:, 2]); rows = []
    for y, x0, x1, z0, z1 in ARMS[who]:
        k = q[np.abs(q[:, 1] - y) < 2.5]
        if len(k) < 8: continue
        a, b = np.percentile(k[:, [0, 2]], [1, 99], axis=0); s = np.clip(np.array([x1 - x0, z1 - z0]) / np.maximum(b - a, 1), 1, 1.6); rows.append((y, *(a + b) / 2, *s, (x0 + x1) / 2, (z0 + z1) / 2))
    r = np.array(rows[::-1]); top = r[:, 0] > 60; r[top, 3:5] = np.minimum(r[top, 3:5], r[top][0, 3:5])          # (round the shoulder's cap no more than just below it)
    r[:, 1:] = (np.vstack([r[:1], r[:-1]])[:, 1:] + 2 * r[:, 1:] + np.vstack([r[1:], r[-1:]])[:, 1:]) / 4; return r


def fill(P, N, much, r, follow=1.):
    """much: how far each place belongs to an arm; follow: how far the arm's middle moves to where the original's is"""
    c = [np.interp(P[:, 1], r[:, 0], r[:, i]) for i in range(1, 7)]; side = np.where(P[:, 2] < 0, -1., 1.); z = P[:, 2] * side; Q, M = P.copy(), N.copy()
    Q[:, 0] += much * (c[0] + (c[4] - c[0]) * follow + (P[:, 0] - c[0]) * c[2] - P[:, 0]); Q[:, 2] = side * (z + much * (c[1] + (c[5] - c[1]) * follow + (z - c[1]) * c[3] - z))
    M[:, 0] /= 1 + much * (c[2] - 1); M[:, 2] /= 1 + much * (c[3] - 1); return Q, M / np.maximum(np.linalg.norm(M, axis=1, keepdims=True), 1e-9)


def swell(P, N, much, about, by):
    """Larger about a place, along each axis"""
    k = 1 + much[:, None] * (np.array(by, float) - 1); M = N / k; return about + (P - about) * k, M / np.maximum(np.linalg.norm(M, axis=1, keepdims=True), 1e-9)
