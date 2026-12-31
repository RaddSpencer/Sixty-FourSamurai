"""Senri Kita's ink for models made by code: tones, lines and brush strokes taken from the games' own pictures, which the
player's copy of the game holds (work/refs_tools/tmexport.py writes them). None of it comes with the project."""
import os
import numpy as np
from PIL import Image, ImageFilter, ImageDraw
from sculpt import spline, norm, curve

ART = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'work', 'refs')


def picture(name): return np.asarray(Image.open(os.path.join(ART, name + '.png')).convert('RGBA')).astype(np.float32)


def blur(a, r): return np.asarray(Image.fromarray(np.clip(a * 255, 0, 255).astype('u1')).filter(ImageFilter.GaussianBlur(r))).astype(np.float32) / 255


def tones(name, box, scale, kinds):
    """Part of a picture, enlarged, as flat classes with a brush's edges. kinds: [colour, ...] -> the class of each texel"""
    a = picture(name)[box[1]:box[3], box[0]:box[2]]; d = np.stack([((a[..., :3] - np.array([int(k[i:i + 2], 16) for i in (0, 2, 4)], 'f4')) ** 2).sum(-1) for k in kinds]); d[:, a[..., 3] < 128] = 1e9; d[0, a[..., 3] < 128] = 0; c = d.argmin(0); size = (c.shape[1] * scale, c.shape[0] * scale)
    return np.stack([np.asarray(Image.fromarray((c == k).astype('f4')).resize(size, Image.BICUBIC).filter(ImageFilter.GaussianBlur(0)) if 0 else blur(np.asarray(Image.fromarray(((c == k) * 255).astype('u1')).resize(size, Image.BICUBIC)) / 255., scale * .45)) for k in range(len(kinds))]).argmax(0)


def warp(src, dst):
    """The smooth map (thin plate) that takes the points src to dst"""
    s, t = np.array(src, float), np.array(dst, float); n = len(s); U = lambda a, b: (lambda r: r * np.log(r + 1e-9) / 2)(((a[:, None] - b[None]) ** 2).sum(-1)); K = U(s, s) + np.eye(n) * 2.; P = np.c_[np.ones(n), s]; W = np.linalg.solve(np.block([[K, P], [P.T, np.zeros((3, 3))]]), np.r_[t, np.zeros((3, 2))])
    return lambda p: U(np.asarray(p, float), s) @ W[:n] + np.c_[np.ones(len(p)), p] @ W[n:]


# strokes: picture, a line along each, half its width
STROKES = [('clash-HaohmaruA', [(250, 45), (300, 36), (350, 40), (400, 60), (436, 95)], 26), ('clash-HaohmaruA', [(330, 130), (370, 185), (405, 270), (438, 420)], 26), ('clash-HaohmaruA', [(240, 140), (280, 195), (312, 270), (332, 340), (340, 395)], 28),
           ('Issen-success-Haohmaru', [(560, 120), (430, 100), (290, 130), (180, 220), (85, 345)], 95), ('Issen-success-Haohmaru', [(450, 190), (370, 235), (270, 330), (205, 440)], 40), ('Issen-gethit-Haohmaru', [(300, 75), (380, 62), (440, 100), (480, 170)], 42)]
W, H = 1024, 128


def strokes():
    """Each stroke pulled straight, from its root to its tip: (n, H, W), 1 = ink"""
    out = []
    for name, path, half in STROKES:
        a = picture(name); A = ((a[..., :3].max(-1) < 75) & (a[..., 3] > 128)).astype('f4'); A = blur(A, .7); c = spline(np.array(path, float), W)
        def pull(c, hw):
            t = norm(np.gradient(c, axis=0)); k = np.ones(81) / 81; t = norm(np.stack([np.convolve(np.pad(t[:, i], 40, 'edge'), k, 'valid') for i in (0, 1)], 1)); n = np.stack([-t[:, 1], t[:, 0]], 1); v = np.linspace(-1, 1, H); q = c[None] + n[None] * (hw[None, :, None] * v[:, None, None]) - .5
            x0 = np.floor(q).astype(int); f = q - x0; g = lambda i, j: np.where((i >= 0) & (j >= 0) & (i < A.shape[1]) & (j < A.shape[0]), A[np.clip(j, 0, A.shape[0] - 1), np.clip(i, 0, A.shape[1] - 1)], 0); x, y = x0[..., 0], x0[..., 1]; fx, fy = f[..., 0], f[..., 1]
            return (g(x, y) * (1 - fx) + g(x + 1, y) * fx) * (1 - fy) + (g(x, y + 1) * (1 - fx) + g(x + 1, y + 1) * fx) * fy, n
        hw = np.full(W, float(half)); v = np.linspace(-1, 1, H)
        for z in range(5):                                              # onto the middle of the ink, as wide as it is there
            s, n = pull(c, hw); near = s * np.exp(-(v[:, None] / .55) ** 2); m = near.sum(0) + 1e-3; mid = (near * v[:, None]).sum(0) / m * np.minimum(m / 6, 1); k = np.ones(121) / 121; mid = np.convolve(np.pad(mid * hw, 60, 'edge'), k, 'valid'); c = c + n * mid[:, None] * .8
        s, _ = pull(c, hw)
        if os.environ.get("DBG"): print(name, s.mean(), c[::200].round(), hw[:2])
        g = Image.fromarray((blur(s, 5) > .30).astype('u1') * 255).copy()     # only what hangs together with it
        for x in range(100, 900, 100):
            if g.getpixel((x, H // 2)) == 255: ImageDraw.floodfill(g, (x, H // 2), 128)
        s = s * (np.asarray(g) == 128); u = np.arange(W) / W; e = blur(np.random.default_rng(len(out)).random((H, 1)) * np.ones((1, 8)), 1.2)[:, :1]; e = (e - e.min()) / np.ptp(e); out.append(s * np.clip((.86 + .13 * e - u) / .01, 0, 1))
    return np.stack(out)


if __name__ == '__main__': Image.fromarray((255 - 255 * np.concatenate(list(strokes()))).clip(0, 255).astype('u1')).save('q3.png')
