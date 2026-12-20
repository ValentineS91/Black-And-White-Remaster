import math
import wheat_colour as T
import numpy as np
class HCanvas(T.Canvas):
    """Canvas with a height layer (for the normal map) and wrapping strokes."""

    def __init__(self, w, h, ss=1):
        super().__init__(w, h, ss)
        self.h = np.zeros(self.a.shape, np.float32)
        self.W, self.H = w, h

    def poly_h(self, pts, col, hgt, wrap=True):
        pts = np.asarray(pts, float)
        offs = [(0, 0)]
        if wrap:
            lo, hi = pts.min(0), pts.max(0)
            for ox in (-self.W, 0, self.W):
                for oy in (-self.H, 0, self.H):
                    if (ox, oy) == (0, 0):
                        continue
                    if hi[0] + ox >= 0 and lo[0] + ox < self.W and hi[1] + oy >= 0 and lo[1] + oy < self.H:
                        offs.append((ox, oy))
        for ox, oy in offs:
            p = (pts + np.array([ox, oy])) * self.ss
            Hh, Ww = self.a.shape
            x0, y0 = np.floor(p.min(0)).astype(int)
            x1, y1 = np.ceil(p.max(0)).astype(int) + 1
            x0, y0, x1, y1 = max(x0, 0), max(y0, 0), min(x1, Ww), min(y1, Hh)
            if x1 <= x0 or y1 <= y0:
                continue
            xs, ys = np.meshgrid(np.arange(x0, x1) + 0.5, np.arange(y0, y1) + 0.5)
            ins = np.ones(xs.shape, bool)
            area = sum(p[i][0] * p[(i + 1) % len(p)][1] - p[(i + 1) % len(p)][0] * p[i][1] for i in range(len(p)))
            sg = 1 if area > 0 else -1
            for i in range(len(p)):
                a, b = p[i], p[(i + 1) % len(p)]
                ins &= sg * ((b[0] - a[0]) * (ys - a[1]) - (b[1] - a[1]) * (xs - a[0])) >= 0
            self.c[y0:y1, x0:x1][ins] = col
            self.a[y0:y1, x0:x1][ins] = 1.0
            self.h[y0:y1, x0:x1][ins] = hgt

    def stroke(self, a, b, w0, w1, col, hgt, wrap=True):
        a, b = np.asarray(a, float), np.asarray(b, float)
        d = b - a
        L = np.linalg.norm(d)
        if L < 1e-6:
            return
        n = np.array([-d[1], d[0]]) / L
        self.poly_h([a + n * w0 / 2, b + n * w1 / 2, b - n * w1 / 2, a - n * w0 / 2], col, hgt, wrap)

    def leaf_h(self, base, ang, length, width, col, hgt, k=5):
        d = np.array([math.cos(ang), math.sin(ang)])
        n = np.array([-d[1], d[0]])
        pts_l, pts_r = [], []
        for i in range(k + 1):
            t = i / k
            wv = width / 2 * math.sin(math.pi * min(1.0, 0.04 + t)) ** 0.7
            c = np.asarray(base) + d * length * t
            pts_l.append(c + n * wv)
            pts_r.append(c - n * wv)
        self.poly_h(pts_l + pts_r[::-1], col, hgt)

def blur(x, r):
    if r < 1:
        return x
    for ax in (0, 1):
        c = np.cumsum(np.concatenate([x.take(range(-r - 1, 0), ax), x, x.take(range(0, r), ax)], ax), ax)
        n = x.shape[ax]
        x = (c.take(range(2 * r + 1, 2 * r + 1 + n), ax) - c.take(range(0, n), ax)) / (2 * r + 1)
    return x

def height_to_normal(h, strength):
    hb = blur(h, 1)
    dx = (np.roll(hb, -1, 1) - np.roll(hb, 1, 1)) * 0.5
    dy = (np.roll(hb, -1, 0) - np.roll(hb, 1, 0)) * 0.5
    n = np.stack([-dx * strength, -dy * strength, np.ones_like(h)], -1)
    return n / np.linalg.norm(n, axis=-1, keepdims=True)          # x right, y down the image
