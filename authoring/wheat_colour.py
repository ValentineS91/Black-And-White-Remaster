import math
import numpy as np
def srgb_to_lin(c):
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)

def lin_to_srgb(c):
    c = np.clip(c, 0, 1)
    return np.where(c <= 0.0031308, c * 12.92, 1.055 * c ** (1 / 2.4) - 0.055)

class Canvas:
    """Supersampled RGBA painter (numpy only)."""

    def __init__(self, w, h, ss=2):
        self.ss = ss
        self.c = np.zeros((h * ss, w * ss, 3), np.float32)
        self.a = np.zeros((h * ss, w * ss), np.float32)

    def poly(self, pts, col):
        """Convex polygon (pts in output pixels, any winding)."""
        p = np.asarray(pts, np.float64) * self.ss
        H, W = self.a.shape
        x0, y0 = np.floor(p.min(0)).astype(int)
        x1, y1 = np.ceil(p.max(0)).astype(int) + 1
        x0, y0, x1, y1 = max(x0, 0), max(y0, 0), min(x1, W), min(y1, H)
        if x1 <= x0 or y1 <= y0:
            return
        xs, ys = np.meshgrid(np.arange(x0, x1) + 0.5, np.arange(y0, y1) + 0.5)
        inside = np.ones(xs.shape, bool)
        area = 0.0
        for i in range(len(p)):
            a, b = p[i], p[(i + 1) % len(p)]
            area += a[0] * b[1] - b[0] * a[1]
        s = 1 if area > 0 else -1
        for i in range(len(p)):
            a, b = p[i], p[(i + 1) % len(p)]
            inside &= s * ((b[0] - a[0]) * (ys - a[1]) - (b[1] - a[1]) * (xs - a[0])) >= 0
        self.c[y0:y1, x0:x1][inside] = col
        self.a[y0:y1, x0:x1][inside] = 1.0

    def line(self, a, b, w0, w1, col):
        a, b = np.asarray(a, float), np.asarray(b, float)
        d = b - a
        L = np.linalg.norm(d)
        if L < 1e-6:
            return
        n = np.array([-d[1], d[0]]) / L
        self.poly([a + n * w0 / 2, b + n * w1 / 2, b - n * w1 / 2, a - n * w0 / 2], col)

    def leaf(self, base, ang, length, width, col, rib=None):
        d = np.array([math.cos(ang), math.sin(ang)])
        n = np.array([-d[1], d[0]])
        k = 7
        pts_l, pts_r = [], []
        for i in range(k + 1):
            t = i / k
            wv = width / 2 * math.sin(math.pi * min(1.0, t * 1.05)) ** 0.8
            c = np.asarray(base) + d * length * t
            pts_l.append(c + n * wv)
            pts_r.append(c - n * wv)
        # convex halves as quads along the leaf
        for i in range(k):
            self.poly([pts_l[i], pts_l[i + 1], pts_r[i + 1], pts_r[i]], col * (0.9 + 0.2 * i / k))
        if rib is not None:
            self.line(base, np.asarray(base) + d * length * 0.85, max(1.0, width * 0.08), 0.5, rib)

    def result(self):
        s = self.ss
        H, W = self.a.shape[0] // s, self.a.shape[1] // s
        a = self.a.reshape(H, s, W, s).mean((1, 3))
        c = (self.c * self.a[..., None]).reshape(H, s, W, s, 3).sum((1, 3)) / np.maximum(self.a.reshape(H, s, W, s).sum((1, 3)), 1e-6)[..., None]
        return np.concatenate([c, a[..., None]], -1)

def mipmaps(a):
    out = [a]
    while a.shape[0] > 4:
        h, w = a.shape[0] // 2, a.shape[1] // 2
        a = a[:h * 2, :w * 2].reshape(h, 2, w, 2, -1).mean((1, 3))
        out.append(a)
    return out

def octa(n):
    p = n[..., :2] / (np.abs(n[..., 0:1]) + np.abs(n[..., 1:2]) + np.abs(n[..., 2:3]))
    return np.stack([p[..., 0] + p[..., 1], p[..., 0] - p[..., 1]], -1) * 0.5 + 0.5
