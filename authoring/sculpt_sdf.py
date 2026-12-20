"""Signed-distance sculpting for the living-things resculpt (numpy only; used inside Blender by villager_sculpt.py).

A shape is a list of operations applied in order to a distance array over sample points:
    d = Field(base).add(op).add(op)...;   d(points) -> (distances, part ids)
Each operation knows its bounding box, so a feature only costs where it can change the result
(fine grids of tens of millions of points are evaluated in a narrow band round the surface).

Distances are in model units; negative inside. Smooth union / subtraction are the polynomial
smin/smax (k = blend radius). The base is a sampled grid (the 2001 model's signed distance,
blurred: its flat planes stay flat, its facet edges round), read trilinearly.

surface_nets() turns a sampled grid into a quad mesh (one vertex per sign-changing cell).
"""
import numpy as np


# ---------------------------------------------------------------- blending

def smin(a, b, k):
    if k <= 0:
        return np.minimum(a, b)
    h = np.clip(0.5 + 0.5 * (b - a) / k, 0, 1)
    return b + (a - b) * h - k * h * (1 - h)


def smax(a, b, k):
    return -smin(-a, -b, k)


# ---------------------------------------------------------------- primitives (points (N,3) -> (N,))

def sphere(p, c, r):
    return np.linalg.norm(p - c, axis=1) - r


def ellipsoid(p, c, radii, R=None):
    """Bound-corrected ellipsoid (iq). R: 3x3 rows = local axes in model space."""
    q = p - c
    if R is not None:
        q = q @ np.asarray(R).T
    r = np.asarray(radii, float)
    k0 = np.linalg.norm(q / r, axis=1)
    k1 = np.linalg.norm(q / (r * r), axis=1)
    return k0 * (k0 - 1.0) / np.maximum(k1, 1e-9)


def capsule(p, a, b, ra, rb=None):
    """Round cone between a (radius ra) and b (radius rb), linear radius (good for ra ~ rb)."""
    rb = ra if rb is None else rb
    a = np.asarray(a, float); b = np.asarray(b, float)
    ba = b - a
    L2 = max(float(ba @ ba), 1e-12)
    t = np.clip(((p - a) @ ba) / L2, 0, 1)
    return np.linalg.norm(p - (a + t[:, None] * ba), axis=1) - (ra + (rb - ra) * t)


def rbox(p, c, half, R=None, r=0.0):
    q = p - c
    if R is not None:
        q = q @ np.asarray(R).T
    q = np.abs(q) - (np.asarray(half, float) - r)
    return np.linalg.norm(np.maximum(q, 0), axis=1) + np.minimum(q.max(1), 0) - r


def polyline(p, pts, radii):
    """Union of round cones along a polyline (pts (M,3), radii (M,)), hard min."""
    d = np.full(len(p), 1e9)
    for i in range(len(pts) - 1):
        d = np.minimum(d, capsule(p, pts[i], pts[i + 1], radii[i], radii[i + 1]))
    return d


def frame(z, up=(0, 1, 0)):
    """Rows: x, y, z axes with z along the given direction."""
    z = np.asarray(z, float); z = z / np.linalg.norm(z)
    x = np.cross(np.asarray(up, float), z)
    if np.linalg.norm(x) < 1e-6:
        x = np.cross((1, 0, 0), z)
    x /= np.linalg.norm(x)
    y = np.cross(z, x)
    return np.array([x, y, z])


def tri_dist(p, a, b, c):
    """Unsigned distance from points p (N,3) to triangle abc (Ericson's closest point, vectorised)."""
    a, b, c = (np.asarray(x, float) for x in (a, b, c))
    ab, ac = b - a, c - a
    ap = p - a
    d1, d2 = ap @ ab, ap @ ac
    bp = p - b
    d3, d4 = bp @ ab, bp @ ac
    cp = p - c
    d5, d6 = cp @ ab, cp @ ac
    va = d3 * d6 - d5 * d4
    vb = d5 * d2 - d1 * d6
    vc = d1 * d4 - d3 * d2
    den = np.where(np.abs(va + vb + vc) < 1e-18, 1e-18, va + vb + vc)
    v = vb / den
    w = vc / den
    q = a + v[:, None] * ab + w[:, None] * ac                     # interior
    # edges and vertices
    m = (d1 <= 0) & (d2 <= 0); q[m] = a
    m = (d3 >= 0) & (d4 <= d3); q[m] = b
    m = (d6 >= 0) & (d5 <= d6); q[m] = c
    m = (vc <= 0) & (d1 >= 0) & (d3 <= 0)
    t = d1 / np.where(np.abs(d1 - d3) < 1e-18, 1e-18, d1 - d3); q[m] = (a + t[:, None] * ab)[m]
    m = (vb <= 0) & (d2 >= 0) & (d6 <= 0)
    t = d2 / np.where(np.abs(d2 - d6) < 1e-18, 1e-18, d2 - d6); q[m] = (a + t[:, None] * ac)[m]
    m = (va <= 0) & ((d4 - d3) >= 0) & ((d5 - d6) >= 0)
    t = (d4 - d3) / np.where(np.abs((d4 - d3) + (d5 - d6)) < 1e-18, 1e-18, (d4 - d3) + (d5 - d6))
    q[m] = (b + t[:, None] * (c - b))[m]
    return np.linalg.norm(p - q, axis=1)


# ---------------------------------------------------------------- noise (for lock / fold variation)

def _hash3(i, j, k, seed):
    h = (i * 73856093) ^ (j * 19349663) ^ (k * 83492791) ^ (seed * 2654435761)
    h = h & 0xFFFFFFFF
    h = ((h ^ (h >> 13)) * 1274126177) & 0xFFFFFFFF
    return (h & 0xFFFF) / 65535.0 - 0.5


def vnoise3(p, cell, seed=0):
    f = p / cell
    i = np.floor(f).astype(np.int64)
    t = f - i
    t = t * t * (3 - 2 * t)
    out = 0
    for dx in (0, 1):
        for dy in (0, 1):
            for dz in (0, 1):
                w = (t[:, 0] if dx else 1 - t[:, 0]) * (t[:, 1] if dy else 1 - t[:, 1]) * (t[:, 2] if dz else 1 - t[:, 2])
                out = out + w * _hash3(i[:, 0] + dx, i[:, 1] + dy, i[:, 2] + dz, seed)
    return out


# ---------------------------------------------------------------- grid helpers

class Grid:
    def __init__(self, lo, hi, h):
        self.lo = np.asarray(lo, float)
        self.h = float(h)
        self.n = np.ceil((np.asarray(hi, float) - self.lo) / h).astype(int) + 1

    def points(self, idx=None):
        if idx is None:
            ii = np.indices(self.n).reshape(3, -1).T
        else:
            ii = idx
        return self.lo + ii * self.h

    def sample(self, vals, p, fill=None):
        """Trilinear read of vals (n) at points p."""
        f = (p - self.lo) / self.h
        i = np.floor(f).astype(np.int64)
        out_of = np.any((i < 0) | (i >= self.n - 1), axis=1)
        i = np.clip(i, 0, self.n - 2)
        t = np.clip(f - i, 0, 1)
        acc = 0
        for dx in (0, 1):
            for dy in (0, 1):
                for dz in (0, 1):
                    w = (t[:, 0] if dx else 1 - t[:, 0]) * (t[:, 1] if dy else 1 - t[:, 1]) * (t[:, 2] if dz else 1 - t[:, 2])
                    acc = acc + w * vals[i[:, 0] + dx, i[:, 1] + dy, i[:, 2] + dz]
        if fill is not None:
            acc = np.where(out_of, fill, acc)
        return acc


def gblur3(a, sigma):
    if sigma <= 0:
        return a
    r = int(np.ceil(3 * sigma))
    k = np.exp(-0.5 * (np.arange(-r, r + 1) / sigma) ** 2)
    k /= k.sum()
    out = a.astype(np.float32)
    for ax in range(3):
        pad = [(0, 0)] * 3
        pad[ax] = (r, r)
        p = np.pad(out, pad, mode="edge")
        acc = np.zeros_like(out)
        for i, w in enumerate(k):
            sl = [slice(None)] * 3
            sl[ax] = slice(i, i + out.shape[ax])
            acc += w * p[tuple(sl)]
        out = acc
    return out


def winding(points, V, T, chunk=400000):
    """Generalised winding number of triangle mesh (V, T) at points (robust to small holes)."""
    out = np.zeros(len(points))
    for s in range(0, len(points), chunk):
        p = points[s:s + chunk]
        w = np.zeros(len(p))
        for t in T:
            a = V[t[0]] - p; b = V[t[1]] - p; c = V[t[2]] - p
            la, lb, lc = np.linalg.norm(a, axis=1), np.linalg.norm(b, axis=1), np.linalg.norm(c, axis=1)
            det = np.einsum("ij,ij->i", a, np.cross(b, c))
            den = la * lb * lc + np.einsum("ij,ij->i", a, b) * lc + np.einsum("ij,ij->i", b, c) * la + np.einsum("ij,ij->i", c, a) * lb
            w += np.arctan2(det, den)
        out[s:s + chunk] = w / (2 * np.pi)
    return out


# ---------------------------------------------------------------- meshing

def surface_nets(F, lo, h):
    """F (nx, ny, nz) samples (negative inside). -> V (M,3), quads (Q,4) wound outward."""
    F = np.asarray(F, np.float32)
    nx, ny, nz = F.shape
    inside = F < 0
    c = np.zeros((nx - 1, ny - 1, nz - 1), np.uint8)
    for dx in (0, 1):
        for dy in (0, 1):
            for dz in (0, 1):
                c += inside[dx:nx - 1 + dx, dy:ny - 1 + dy, dz:nz - 1 + dz]
    active = (c > 0) & (c < 8)
    cid = -np.ones(active.shape, np.int64)
    ai = np.argwhere(active)
    cid[active] = np.arange(len(ai))
    # vertex = mean of edge crossings of the cell
    acc = np.zeros((len(ai), 3)); cnt = np.zeros(len(ai))
    corners = [(0, 0, 0), (1, 0, 0), (0, 1, 0), (1, 1, 0), (0, 0, 1), (1, 0, 1), (0, 1, 1), (1, 1, 1)]
    edges = [(a, b) for a in range(8) for b in range(a + 1, 8) if sum(abs(np.subtract(corners[a], corners[b]))) == 1]
    vals = [F[ai[:, 0] + o[0], ai[:, 1] + o[1], ai[:, 2] + o[2]] for o in corners]
    for a, b in edges:
        va, vb = vals[a], vals[b]
        x = (va < 0) != (vb < 0)
        t = np.where(x, va / np.where(x, va - vb, 1), 0)
        pa, pb = np.array(corners[a], float), np.array(corners[b], float)
        acc[x] += pa + t[x, None] * (pb - pa)
        cnt[x] += 1
    V = lo + (ai + acc / np.maximum(cnt, 1)[:, None]) * h
    quads = []
    for ax in range(3):
        # grid edges along ax between point g and g + e_ax, with the 4 cells around them
        sl0 = [slice(0, n) for n in F.shape]
        sl1 = [slice(0, n) for n in F.shape]
        sl0[ax] = slice(0, F.shape[ax] - 1)
        sl1[ax] = slice(1, F.shape[ax])
        a_in = inside[tuple(sl0)]
        b_in = inside[tuple(sl1)]
        x = a_in != b_in
        o1, o2 = [i for i in range(3) if i != ax]
        g = np.argwhere(x)
        ok = (g[:, o1] > 0) & (g[:, o2] > 0) & (g[:, o1] < F.shape[o1] - 1) & (g[:, o2] < F.shape[o2] - 1)
        g = g[ok]
        flip = a_in[tuple(g.T)]   # inside -> outside along +ax
        if ax == 1:               # (o1, o2) = (x, z): x cross z = -y
            flip = ~flip
        def cell(d1, d2):
            q = g.copy()
            q[:, o1] -= d1; q[:, o2] -= d2
            return cid[q[:, 0], q[:, 1], q[:, 2]]
        c00, c10, c11, c01 = cell(1, 1), cell(0, 1), cell(0, 0), cell(1, 0)
        Q = np.stack([c00, c10, c11, c01], 1)
        Q[~flip] = Q[~flip][:, ::-1]
        quads.append(Q)
    Q = np.concatenate(quads)
    Q = Q[(Q >= 0).all(1)]
    return V, Q
