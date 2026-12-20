"""Opaque crowns, layered boughs and procedurally painted leaves."""
import math

import numpy as np

import trees as T

# ------------------------------------------------------------------ helpers

_ICO = {}


def ico(sub):
    if sub not in _ICO:
        _ICO[sub] = T.icosphere(sub)
    return _ICO[sub]


def vertex_normals(P, F):
    fn = np.cross(P[F[:, 1]] - P[F[:, 0]], P[F[:, 2]] - P[F[:, 0]])
    N = np.zeros_like(P)
    for k in range(3):
        np.add.at(N, F[:, k], fn)
    return T.unit_rows(N)


def kmeans(x, k, rng, it=20):
    k = min(k, len(x))
    c = x[rng.choice(len(x), k, replace=False)].copy()
    for _ in range(it):
        lab = ((x[:, None] - c[None]) ** 2).sum(-1).argmin(1)
        for j in range(k):
            if (lab == j).any():
                c[j] = x[lab == j].mean(0)
    lab = ((x[:, None] - c[None]) ** 2).sum(-1).argmin(1)
    return c, lab


def box_uv_soup(g, P, N, F, ts, off):
    """Add a closed mesh as a triangle soup with box-projected uv (each face
    projected along its dominant axis; ts model units per texture repeat)."""
    tri = P[F]
    fn = np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0])
    ax = np.abs(fn).argmax(1)
    Pv = tri.reshape(-1, 3)
    Nv = N[F].reshape(-1, 3)
    axv = np.repeat(ax, 3)
    u = np.where(axv == 0, Pv[:, 2], Pv[:, 0])
    v = np.where(axv == 1, Pv[:, 2], -Pv[:, 1])
    UV = np.stack([u / ts + off[0] + 0.37 * axv, v / ts + off[1] + 0.61 * axv], 1)
    T_ = np.arange(len(Pv)).reshape(-1, 3)
    g.add(Pv, Nv, UV, T_)


def lump(g, c, radii, rng, sub, centre, ts, flat=0.72, amp=1.0, out_w=0.3):
    """A lumpy closed leaf mass: icosphere displaced by a few broad lobes and
    many small leaf-cluster bumps, its underside flattened."""
    V, F = ico(sub)
    r = np.ones(len(V))
    for i in range(3):
        d = T.rand_unit(rng)
        r += 0.11 * amp * np.sin(1.7 * (V @ d) * math.pi + rng.uniform(0, 6.3))
    for i in range(7):
        d = T.rand_unit(rng)
        r += 0.055 * amp * np.sin(4.6 * (V @ d) * math.pi + rng.uniform(0, 6.3))
    P = c + V * r[:, None] * np.asarray(radii)[None]
    below = P[:, 1] < c[1]
    P[below, 1] = c[1] + (P[below, 1] - c[1]) * flat
    N = vertex_normals(P, F)
    N = T.unit_rows((1 - out_w) * N + out_w * T.unit_rows(P - centre))
    box_uv_soup(g, P, N, F, ts, rng.uniform(0, 1, 2))
    return P


def bezier(a, b, c, n):
    s = np.linspace(0, 1, n)[:, None]
    return (1 - s) ** 2 * a + 2 * (1 - s) * s * b + s ** 2 * c


# ------------------------------------------------------------------ layout from the card

def leafy_points(meas, rng, n=5000, base=None):
    H, cb = meas["height"], meas["crown_base"] if base is None else base
    pts = []
    tries = 0
    while len(pts) < n and tries < n * 6:
        tries += 1
        p, _ = T.envelope_point(meas, rng, cb, H, f_min=0.0, power=0.5)
        if T.leafy(meas, p):
            pts.append(p)
    if len(pts) < 50:                 # no usable mask: the whole envelope
        pts = [T.envelope_point(meas, rng, cb, H, f_min=0.0, power=0.5)[0] for _ in range(n)]
    return np.array(pts)


def card_area(meas, ax, ymin):
    """Leafy (crown) area of one original view in model units^2, above ymin."""
    lm = T.leaf_masks(meas)
    if not lm or ax not in lm:
        return None
    m, lo, hi = lm[ax]
    ys = hi[1] - (np.arange(m.shape[0]) + 0.5) / T.PX
    a = meas["views"][ax][..., 3] > 0.5
    return float((a & (ys[:, None] > ymin)).sum()) / T.PX ** 2


def masses_area(cs, rs, ax, lo, hi):
    W = int((hi[ax] - lo[ax]) * 10) + 1
    Hh = int((hi[1] - lo[1]) * 10) + 1
    xs = lo[ax] + (np.arange(W) + 0.5) / 10
    ys = lo[1] + (np.arange(Hh) + 0.5) / 10
    X, Y = np.meshgrid(xs, ys)
    m = np.zeros(X.shape, bool)
    for c, r in zip(cs, rs):
        m |= ((X - c[ax]) / r[ax]) ** 2 + ((Y - c[1]) / r[1]) ** 2 < 1
    return m.sum() / 100.0


def mass_layout(meas, rng, M, stretch=(1, 1, 1), base=None, area_frac=0.92):
    """M leaf masses where the card shows leaves; radii from each cluster's
    spread, then scaled together so the silhouette covers about the card's
    leafy area (front and side views)."""
    pts = leafy_points(meas, rng, base=base)
    cs, lab = kmeans(pts, M, rng)
    rs = []
    for j in range(len(cs)):
        q = pts[lab == j]
        sd = q.std(0) if len(q) > 4 else np.full(3, 0.5)
        r = np.clip(sd * 1.55, 0.25, None) * np.asarray(stretch)
        m = r.max()
        r = np.maximum(r, m / 1.8)
        rs.append(r)
    rs = np.array(rs)
    lo, hi = meas["bounds"]
    lo = np.minimum(lo, (cs - rs).min(0)) - 0.5
    hi = np.maximum(hi, (cs + rs).max(0)) + 0.5
    ymin = meas["crown_base"] if base is None else base
    tgt = [card_area(meas, ax, ymin) for ax in (0, 2)]
    if all(t for t in tgt):
        s = 1.0
        for _ in range(6):
            # x1.2: the clumps on each mass and its lobes reach about a fifth further (g3)
            a = np.mean([masses_area(cs, rs * s * 1.2, ax, lo, hi) for ax in (0, 2)])
            want = area_frac * np.mean(tgt)
            s *= float(np.clip((want / max(a, 1e-3)) ** 0.5, 0.8, 1.25))
        rs = rs * float(np.clip(s, 0.55, 1.6))
    return cs, rs


# ------------------------------------------------------------------ broadleaf family

def skeleton(g, meas, rng, cs, rs, far, stems=1, groups=1, fork=None, cedar=False):
    """Trunk(s) and one limb to each mass (ending inside it)."""
    H, cb = meas["height"], meas["crown_base"]
    tr = max(meas["trunk_r"], 0.1)
    cx0, cz0 = T.centre_at(meas, cb + 0.4 * (H - cb))
    sides = 6 if far else 12
    fork_y = fork if fork is not None else cb + 0.12 * (H - cb)
    k = max(groups, stems)
    if k > 1 and len(cs) >= k:
        gc, glab = kmeans(cs[:, [0, 2]], k, rng)
    else:
        gc, glab = np.array([[cx0, cz0]]), np.zeros(len(cs), int)
    for gi in range(len(gc)):
        if groups > 1:              # separate trees (copse): root under each group
            root = np.array([gc[gi][0], 0, gc[gi][1]])
            top = np.array([gc[gi][0], fork_y, gc[gi][1]])
            rad = tr * 0.9
        else:                       # one root; stems splay toward their groups (birch)
            root = np.array([cx0, 0, cz0])
            lean = (np.array([gc[gi][0], 0, gc[gi][1]]) - root) * (0.55 if stems > 1 else 0.0)
            top = root + lean + np.array([0, fork_y * (1.25 if stems > 1 else 1.0), 0])
            rad = tr / (len(gc) ** 0.5)
        mid = 0.5 * (root + top) + rng.normal(0, 0.05, 3) * np.array([1, 0, 1])
        path = bezier(root, mid, top, 6 if far else 10)
        ys = path[:, 1]
        radii = rad * (1 - 0.3 * ys / max(ys[-1], 1e-3)) * (1 + 0.55 * np.exp(-ys / 0.4))
        T.tube(g, path, radii, sides, (0, 0, 1, 1), u_rep=2, v_per_unit=0.3)
        for j in np.nonzero(glab == gi)[0]:
            c, r = cs[j], rs[j]
            st = path[int(rng.integers(len(path) // 2, len(path)))] if stems == 1 else top
            st = st.copy()
            if st[1] > c[1] - 0.3:
                st[1] = max(0.5, c[1] - 0.6 * r[1])
            end = c - (c - st) * (0.42 if cedar else 0.25)
            mid = 0.5 * (st + end) + np.array([0, 0.25 * abs(end[1] - st[1]), 0]) + rng.normal(0, 0.15, 3)
            lp = bezier(st, mid, end, 5 if far else 8)
            r0 = float(np.clip(rad * 0.5 * (r.mean() / 1.5) ** 0.5, 0.06, rad * 0.7)) * (0.65 if cedar else 1.0)
            lr = r0 * (1 - 0.7 * np.linspace(0, 1, len(lp)))
            if far:
                lr = np.maximum(lr, 0.07)
            T.tube(g, lp, lr, 5 if far else 8, (0, 0, 1, 1), u_rep=1, v_per_unit=0.35)
            if not far and not cedar:              # two twigs into the mass
                for _ in range(2):
                    a = lp[int(rng.integers(len(lp) // 2, len(lp)))]
                    b = c + rng.normal(0, 0.45, 3) * r
                    T.tube(g, bezier(a, 0.5 * (a + b) + rng.normal(0, 0.1, 3), b, 4),
                           np.linspace(lr[-2], 0.02, 4), 4, (0, 0, 1, 1), u_rep=1, v_per_unit=0.5)


MASS_N = {  # (near, far) number of leaf masses
    "broadleaf": (30, 15), "copse": (30, 16), "bush": (8, 5), "hedge": (20, 10), "column": (14, 8),
}


# leafy area the masses cover, of the card's (23 Nov: broadleaf read
# denser than the airy cards on Land 3/5 at 0.75: more of the card's gaps kept,
# more, smaller masses so the openings fall between them; hedges at 0.72 broke
# into separate floating clumps in the Blender sheet, so 0.88)
AREA_FRAC = {"broadleaf": 0.64, "copse": 0.66, "bush": 0.74, "hedge": 0.88}


def build_masses(meas, level, rng, st):
    kind = meas["kind"]
    far = level == "far"
    column = st.get("column", False)
    key = "column" if column else kind
    M = st.get("masses", MASS_N[key])[1 if far else 0]
    H, cb = meas["height"], meas["crown_base"]
    leaf, bark, core = T.Geo(), T.Geo(), T.Geo()
    base = 0.05 * H if kind in ("bush", "hedge") else (0.25 * H if column else None)
    stretch = (0.9, 1.25, 0.9) if column else (1.05, 0.9, 1.05) if kind in ("broadleaf", "copse") else (1.25, 0.8, 1.0) if kind == "hedge" else (1, 1, 1)
    stretch = st.get("flat", stretch)
    if far and not column:
        # far level: the far card's alpha is a soft, low-resolution cut-out, so
        # its leafy area overstates the crown (20 Nov, g7: far bushes and
        # broadleaf about 1.4x the cards at the Egyptian high camera)
        af = st.get("far_area_frac", st.get("area_frac", AREA_FRAC.get(kind, 0.9)) * 0.6)
        st = dict(st, area_frac=af)
    cs, rs = mass_layout(meas, rng, M, stretch=stretch, base=base,
                         area_frac=st.get("area_frac", AREA_FRAC.get(kind, 0.9)))
    centre = np.array([*T.centre_at(meas, (cb + H) / 2)[:1], (cb + H) / 2, T.centre_at(meas, (cb + H) / 2)[1]])
    ts = st.get("ts", 3.2 if kind in ("broadleaf", "copse", "hedge") else 2.0)
    up = np.array([0.0, 1.0, 0.0])
    for c, r in zip(cs, rs):
        lump(leaf, c, r, rng, 2 if far else 3, centre, ts, amp=1.0 if not column else 0.6)
        # smaller clumps on the mass's upper, outer side: leaf clusters, not clouds
        n_sub = (2 if st.get("far_open") else 1) if far else 3
        for _ in range(n_sub):
            dv = T.unit(T.rand_unit(rng) + T.unit(c - centre) * 0.9 + up * 0.6)
            rr = r * rng.uniform(0.38, 0.52)
            lump(leaf, c + dv * r * 0.78, rr, rng, 1 if far else 2, centre, ts, amp=1.2)
    if kind in ("bush", "hedge"):
        cx0, cz0 = T.centre_at(meas, 0.5 * H)
        for c in cs[: (3 if far else len(cs))]:
            a = np.array([cx0, 0, cz0]) + rng.normal(0, 0.1, 3) * np.array([1, 0, 1])
            T.tube(bark, bezier(a, 0.5 * (a + c), c, 4), np.linspace(0.06, 0.02, 4) * max(1, H / 2), 4, (0, 0, 1, 1), v_per_unit=0.6)
    elif column:
        cx0, cz0 = T.centre_at(meas, cb + 0.3 * (H - cb))
        ys = np.linspace(0, H * 0.8, 6)
        T.tube(bark, np.stack([np.full_like(ys, cx0), ys, np.full_like(ys, cz0)], 1),
               max(meas["trunk_r"], 0.12) * (1 - 0.6 * ys / H), 6 if far else 10, (0, 0, 1, 1), u_rep=2, v_per_unit=0.3)
        # a closed core so the column never shows sky between its masses
        cr = np.array([np.median(rs[:, 0]), 0, np.median(rs[:, 2])]) * 0.9
        for y in np.linspace(cb + 0.4, H * 0.8, 4):
            cxy, czy = T.centre_at(meas, y)
            rr = max(0.3, 0.6 * T.radius_at(meas, y))
            lump(core, np.array([cxy, y, czy]), (rr, (H - cb) / 7, rr), rng, 1, centre, ts, amp=0.3)
    else:
        groups = 4 if kind == "copse" else 1
        skeleton(bark, meas, rng, cs, rs, far, stems=st.get("stems", 1), groups=groups,
                 fork=(0.35 * H if kind == "copse" else None))
    out = {"bark": bark, "leaf": leaf}
    if core.P:
        out["core"] = core
    return out


# ------------------------------------------------------------------ broadleaf crowns (26 Nov)
#
# 26 Nov (trees agent): the broadleaf kinds (oak, beech, birch, olive, copse,
# bush, hedge) read as cloud-pruned bonsai with the masses above: bare limbs
# fanning up, each ending in a separate pad of leaves with air between, and
# darker and greyer than the cards because the pads shadowed each other
# (a23-t2: brightness and saturation knobs did not move them). Real trees of
# that build carry one continuous crown. Each is now:
# - an envelope from the card's own outline (profile per height, front and
#   side, closed over the gaps between the card's sprays and smoothed,
#   underside rounded), the same at all three detail levels (no pop);
# - a lumpy, closed, opaque inner volume inside it (depth, and a stable
#   surface behind every gap: no flicker);
# - many small overlapping leaf clusters on that volume at varied angles,
#   reaching the envelope, so the surface reads as foliage with a soft broken
#   edge and sky only through small holes near the rim; their shading
#   normals lean toward the crown's outward direction, so the lit side reads
#   lighter than the shaded underside as one form;
# - trunk and a few limbs that end inside the crown (seen where the trunk
#   enters from below and through small gaps).

CROWN = {  # per kind: inner volume (of the envelope), cluster size (of the crown radius), clusters (near, far),
           # underside rounding, cluster flattening, raggedness (cluster offset beyond the surface), limbs
    "broadleaf": dict(inner=0.8, csize=0.11, n=(1000, 140), under=0.45, flat=0.55, rag=0.45, limbs=5, scale=0.9),
    "copse": dict(inner=0.8, csize=0.1, n=(1100, 150), under=0.5, flat=0.55, rag=0.45, limbs=4, scale=0.9),
    "bush": dict(inner=0.78, csize=0.15, n=(420, 80), under=0.7, flat=0.6, rag=0.4, limbs=4, scale=0.92),
    "hedge": dict(inner=0.7, csize=0.2, n=(600, 160), under=0.2, dome=0.0, flat=0.6, rag=0.75, limbs=0, scale=0.95),
}
# per model, on top of the kind
CROWN_MODEL = {
    "T_OAK": dict(dome=0.35),                                       # broad dome
    "T_OAK_A": dict(dome=0.35),
    "T_BEECH": dict(dome=0.1, oval=1.0),                            # taller oval
    "T_BIRCH": dict(weep=0.2, csize=0.1, inner=0.76, rag=0.6),    # light, slightly weeping
    "T_OLIVE": dict(dome=0.25, inner=0.84, rag=0.35, under=0.35),   # dense low dome
}


def crown_kind(meas, st, level="near"):
    if meas["kind"] not in CROWN or st.get("column"):
        return False
    if level == "far" and st.get("far_open"):
        return False
    return True


def smooth1(x, sig):
    if sig < 0.5:
        return x
    k = np.arange(-int(3 * sig), int(3 * sig) + 1)
    w = np.exp(-0.5 * (k / sig) ** 2)
    w /= w.sum()
    xp = np.pad(x, len(k) // 2, mode="edge")
    return np.convolve(xp, w, mode="valid")


def max1(x, r):
    if r < 1:
        return x
    xp = np.pad(x, r, mode="edge")
    return np.max(np.stack([xp[i:i + len(x)] for i in range(2 * r + 1)]), 0)


class Envelope:
    """The crown's outline from the card: per height a half-width front and
    side and a centre, closed (max filter) and smoothed, the underside
    rounded; inside test and ray distance from the crown centre."""

    def __init__(self, meas, cfg):
        p = meas["profile"]
        H = meas["height"]
        cb = meas["crown_base"]
        kind = meas["kind"]
        if kind in ("bush", "hedge"):
            cb = min(cb, 0.08 * H)
        ys = np.linspace(cb, H, 96)
        rx = np.interp(ys, p[:, 0], p[:, 1])
        rz = np.interp(ys, p[:, 0], p[:, 2])
        ok = p[:, 1] > 0
        cx = np.interp(ys, p[ok, 0], p[ok, 3]) if ok.any() else np.zeros_like(ys)
        cz = np.interp(ys, p[ok, 0], p[ok, 4]) if ok.any() else np.zeros_like(ys)
        # close the notches between sprays, then smooth
        rx, rz = smooth1(max1(rx, 5), 4), smooth1(max1(rz, 5), 4)
        cx, cz = smooth1(cx, 8), smooth1(cz, 8)
        # front and side alike enough for a tree that is round from above
        if kind != "hedge":                      # a hedge stays long and narrow
            m = 0.5 * (rx + rz)
            rx, rz = 0.65 * rx + 0.35 * m, 0.65 * rz + 0.35 * m
        h = H - cb
        f = (ys - cb) / max(h, 1e-3)
        # underside rounded: the width falls toward the crown base
        u = cfg.get("under", 0.45)
        if u > 0:
            low = np.clip(f / u, 0, 1)
            rnd = np.sqrt(1 - (1 - low) ** 2)
            rx, rz = rx * (0.35 + 0.65 * rnd), rz * (0.35 + 0.65 * rnd)
        # top: a rounded dome rather than the card's spiky tip
        top = np.clip((1 - f) / 0.3, 0, 1)
        dome = np.sqrt(1 - (1 - top) ** 2)
        rmax = max(rx.max(), rz.max())
        d = cfg.get("dome", 0.2)
        cap = rmax * (0.25 + 0.75 * dome)
        rx = np.where(f > 0.7, (1 - d) * rx + d * np.minimum(cap, rmax), rx)
        rz = np.where(f > 0.7, (1 - d) * rz + d * np.minimum(cap, rmax), rz)
        rx = np.minimum(rx, cap * (1 + 0.3 * (1 - d)))
        rz = np.minimum(rz, cap * (1 + 0.3 * (1 - d)))
        if cfg.get("oval"):
            # taller oval: widest at mid-height, narrowing smoothly both ways
            ov = np.sin(np.pi * np.clip(f, 0, 1)) ** 0.6
            rx = np.minimum(rx, rmax * (0.3 + 0.75 * ov))
            rz = np.minimum(rz, rmax * (0.3 + 0.75 * ov))
        sc = cfg.get("scale", 1.0)
        self.ys, self.rx, self.rz, self.cx, self.cz = ys, np.maximum(rx * sc, 0.05), np.maximum(rz * sc, 0.05), cx, cz
        self.y0, self.y1 = cb, H
        self.R = float(np.mean([np.percentile(self.rx, 80), np.percentile(self.rz, 80)]))
        yc = cb + 0.5 * h
        self.c = np.array([np.interp(yc, ys, cx), yc, np.interp(yc, ys, cz)])

    def at(self, y):
        return (np.interp(y, self.ys, self.rx), np.interp(y, self.ys, self.rz),
                np.interp(y, self.ys, self.cx), np.interp(y, self.ys, self.cz))

    def inside(self, P):
        y = P[..., 1]
        rx, rz, cx, cz = self.at(y)
        q = ((P[..., 0] - cx) / rx) ** 2 + ((P[..., 2] - cz) / rz) ** 2
        return (q <= 1) & (y >= self.y0) & (y <= self.y1)

    def ray(self, D, steps=160):
        """Distance from the centre to the envelope along each unit direction."""
        tmax = 1.6 * max(self.R, 0.5 * (self.y1 - self.y0)) + 1.0
        t = np.linspace(0, tmax, steps)
        P = self.c[None, None] + D[:, None] * t[None, :, None]
        ins = self.inside(P)
        ins[:, 0] = True
        out = ~ins
        first = np.where(out.any(1), out.argmax(1), steps - 1)
        return t[np.maximum(first - 1, 0)] + 0.5 * (t[1] - t[0])


def surface_samples(P, F, n, rng):
    tri = P[F]
    area = 0.5 * np.linalg.norm(np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0]), axis=1)
    idx = rng.choice(len(F), n, p=area / area.sum())
    r1, r2 = rng.uniform(size=(2, n))
    s = np.sqrt(r1)
    w = np.stack([1 - s, s * (1 - r2), s * r2], 1)
    return (tri[idx] * w[:, :, None]).sum(1), idx


def blob(g, c, axes, radii, rng, sub, crown_c, ts, out_w, amp=1.0):
    """A small leaf cluster: an icosphere in its own frame (axes rows),
    bumped, with shading normals leaning toward the crown's outward
    direction (out_w)."""
    V, F = ico(sub)
    r = np.ones(len(V))
    for _ in range(4):
        d = T.rand_unit(rng)
        r += 0.09 * amp * np.sin(3.3 * (V @ d) * math.pi + rng.uniform(0, 6.3))
    L = (V * r[:, None] * np.asarray(radii)[None]) @ axes
    P = c + L
    N = vertex_normals(P, F)
    N = T.unit_rows((1 - out_w) * N + out_w * T.unit_rows(P - crown_c))
    box_uv_soup(g, P, N, F, ts, rng.uniform(0, 1, 2))


def lumpy_dirs(V, rs, n_lobe, amp=1.0):
    lobes = np.ones(len(V))
    for _ in range(n_lobe):
        d = T.rand_unit(rs)
        lobes += 0.15 * amp * np.maximum(0, V @ d) ** 6
    for _ in range(6):
        d = T.rand_unit(rs)
        lobes += 0.035 * amp * np.sin(5.0 * (V @ d) * math.pi + rs.uniform(0, 6.3))
    return lobes


def copse_crowns(meas, rs, k=4):
    """A copse: k trees side by side, each with its own crown (ellipsoid
    centre, radii) from k-means of the card's leafy volume."""
    pts = leafy_points(meas, rs, n=3000)
    c, lab = kmeans(pts[:, [0, 2]], k, rs)
    out = []
    for j in range(len(c)):
        q = pts[lab == j]
        if len(q) < 20:
            continue
        y0, y1 = np.percentile(q[:, 1], 4), np.percentile(q[:, 1], 98)
        r = np.maximum(q[:, [0, 2]].std(0) * 2.0, 0.6)
        out.append((np.array([c[j][0], 0.5 * (y0 + y1), c[j][1]]), np.array([r[0], 0.5 * (y1 - y0), r[1]])))
    return out


def build_crown(meas, level, rng, st):
    kind = meas["kind"]
    far = level == "far"
    cfg = dict(CROWN[kind])
    cfg.update(CROWN_MODEL.get(meas["name"], {}))
    cfg.update(st.get("crown", {}))
    H = meas["height"]
    seed = sum(map(ord, meas["name"]))
    # the same envelope and inner volume at every level (same seed), finer near
    rs = np.random.default_rng(seed + 17)
    leaf, bark, core = T.Geo(), T.Geo(), T.Geo()
    ts = st.get("ts", 3.2 if kind in ("broadleaf", "copse", "hedge") else 2.0)
    V, F = ico(3 if far else 4)
    bodies = []                     # (inner points, centre, crown radius, base y, top y, ellipsoid or None)
    if kind == "copse":
        for c, r in copse_crowns(meas, np.random.default_rng(seed + 41)):
            r = r * cfg.get("scale", 1.0)
            dist = 1.0 / np.sqrt(((V / r[None]) ** 2).sum(1))
            P = c + V * (cfg["inner"] * dist * lumpy_dirs(V, rs, 5))[:, None]
            bodies.append((P, c, float(np.mean(r[[0, 2]])), c[1] - r[1], c[1] + r[1], (c, r)))
    else:
        env = Envelope(meas, cfg)
        dist = env.ray(V)
        P = env.c + V * (cfg["inner"] * dist * lumpy_dirs(V, rs, 10 if kind == "hedge" else 7))[:, None]
        P[:, 1] = np.maximum(P[:, 1], env.y0 + 0.02 * (H - env.y0))
        bodies.append((P, env.c, env.R, env.y0, env.y1, None))
    for P, c, R, y0, y1, _ in bodies:
        N = vertex_normals(P, F)
        N = T.unit_rows(0.6 * N + 0.4 * T.unit_rows(P - c))
        box_uv_soup(core, P, N, F, ts, rs.uniform(0, 1, 2))
    # leaf clusters on the inner surfaces
    rng_c = np.random.default_rng(seed + (5 if far else 3))
    up = np.array([0.0, 1.0, 0.0])
    weep = cfg.get("weep", 0.0)
    n_all = cfg["n"][1 if far else 0]
    areas = []
    for P, *_ in bodies:
        tri = P[F]
        areas.append(0.5 * np.linalg.norm(np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0]), axis=1).sum())
    for bi, (P, cc, R, y0, y1, _) in enumerate(bodies):
        n = int(round(n_all * areas[bi] / sum(areas)))
        if n < 1:
            continue
        S, _ = surface_samples(P, F, n, rng_c)
        size = R if kind != "hedge" else min(R, 0.7 * (y1 - y0))
        base_r = cfg["csize"] * size * ((1.2 if kind == "hedge" else 1.4) if far else 1.0)
        for i in range(n):
            p = S[i]
            # buried in a neighbouring crown (copse): no cluster
            if any(e is not None and oi != bi and (((p - e[0]) / e[1]) ** 2).sum() < 0.8 ** 2
                   for oi, (*_, e) in enumerate(bodies)):
                continue
            nr = T.unit(p - cc)
            h = (p[1] - y0) / max(y1 - y0, 1e-3)
            rc = base_r * rng_c.uniform(0.7, 1.3)
            if nr[1] < -0.55 and rng_c.uniform() < 0.35:
                continue                             # thinner underneath: trunk and limbs show from below
            c = p + nr * rc * rng_c.uniform(-0.1, cfg["rag"])
            # a cluster's plane: facing outward and up, tilted at random
            a_n = T.unit(nr * 0.6 + up * 0.5 + T.rand_unit(rng_c) * 0.7)
            if st.get("layered"):
                a_n = T.unit(up + T.rand_unit(rng_c) * 0.35)
            t1 = T.unit(np.cross(a_n, T.rand_unit(rng_c)))
            t2 = np.cross(a_n, t1)
            axes = np.stack([t1, a_n, t2])
            rad = (rc * rng_c.uniform(0.9, 1.25), rc * cfg["flat"] * rng_c.uniform(0.8, 1.2), rc * rng_c.uniform(0.75, 1.1))
            if weep > 0 and h < 0.55 and nr[1] < 0.5:
                # hanging sprays along the lower rim
                hang = weep * (0.55 - h) / 0.55
                c = c - up * rc * 1.2 * hang * rng_c.uniform(0.5, 1.2)
                axes = np.stack([t1, T.unit(up * 2 + nr * 0.4), t2])
                rad = (rc * 0.85, rc * (1 + 1.0 * hang), rc * 0.7)
            blob(leaf, c, axes, rad, rng_c, 1, cc, ts, out_w=0.45)
    if kind == "hedge":
        return {"bark": bark, "leaf": leaf, "core": core}
    # trunk(s) and limbs ending inside the crown
    tr = max(meas["trunk_r"], 0.1)
    if kind == "bush":
        tr = min(tr, 0.08 * max(1, H / 2))
    sides = 6 if far else 12
    rb = np.random.default_rng(seed + 29)
    nl = cfg.get("limbs", 5)
    for bi, (P, cc, R, y0, y1, e) in enumerate(bodies):
        stems = st.get("stems", 1) if kind == "broadleaf" else 1
        ent = y0 + 0.12 * (y1 - y0)
        rad0 = tr if e is None else tr * 0.75
        for k in range(stems):
            if stems > 1:
                th = 2 * math.pi * k / stems + rb.uniform(-0.4, 0.4)
                dx = np.array([math.cos(th), 0, math.sin(th)])
                root = np.array([cc[0], 0, cc[2]]) + dx * 0.08 * R
                top = np.array([cc[0], ent + 0.1 * (y1 - y0), cc[2]]) + dx * 0.3 * R
                rad = rad0 / stems ** 0.5
            else:
                root = np.array([cc[0], 0, cc[2]])
                top = np.array([cc[0], ent, cc[2]])
                rad = rad0
            mid = 0.5 * (root + top) + rb.normal(0, 0.04, 3) * np.array([1, 0, 1])
            path = bezier(root, mid, top, 6 if far else 10)
            ysn = path[:, 1] / max(path[-1, 1], 1e-3)
            radii = rad * (1 - 0.25 * ysn) * (1 + 0.5 * np.exp(-path[:, 1] / 0.4))
            T.tube(bark, path, radii, sides, (0, 0, 1, 1), u_rep=2, v_per_unit=0.3)
            for j in range(max(2, nl // stems + (1 if k == 0 else 0))):
                th = rb.uniform(0, 2 * math.pi)
                d = T.unit(np.array([math.cos(th), rb.uniform(0.6, 1.4), math.sin(th)]))
                # end well inside the inner volume (its distance along d, measured on the mesh)
                vi = int(np.argmax(V @ d))
                end = cc + (P[vi] - cc) * 0.6
                st_ = path[-1] - np.array([0, rb.uniform(0, 0.25) * (top[1] - root[1]), 0])
                m2 = 0.5 * (st_ + end) + rb.normal(0, 0.1, 3) * R * 0.2
                lp = bezier(st_, m2, end, 5 if far else 8)
                r0 = rad * rb.uniform(0.45, 0.65)
                T.tube(bark, lp, r0 * (1 - 0.6 * np.linspace(0, 1, len(lp))), 5 if far else 8, (0, 0, 1, 1), u_rep=1, v_per_unit=0.35)
    return {"bark": bark, "leaf": leaf, "core": core}


# ------------------------------------------------------------------ conifers

def rounded_bough(P, N, UV, side, segs):
    """Replace broad zigzags on near boughs with smaller rolled sprays.

    Redistribute samples from the central ridge to the silhouette. Both flanks
    meet at one ridge tip, avoiding the old pair of zero-area triangles.
    """
    k = segs + 1
    ridge = np.append(np.arange(0, segs - 1, 2), [segs - 1, segs])
    data = np.column_stack((P, N, UV))
    verts = [data[k + ridge]]
    faces = []
    count = segs + segs // 2
    s = np.arange(k) / segs
    for base, sign in ((0, 1), (2 * k, -1)):
        strip = data[base:base + k]
        v = strip[:, :3] - P[k:2 * k]
        half_width = np.maximum(1e-7, np.abs(v @ side).max())

        # Small fixed variations along the blade. Keep the tree's random
        # sequence intact so its branching pattern and trunk stay identical.
        x = np.linspace(0, 1, count + 1)[:-1]
        point = np.arange(count) % 2 == 1
        jitter = np.sin(np.arange(count) * 4.7 + P[0].sum() * 8 + sign * 4)
        x += (0.11 * point + 0.03 * jitter) / segs
        x[0] = 0.0
        wave = (0.95 + 0.06 * jitter) * np.where(point, 1.02, 0.78)

        def interp(a):
            return np.stack([np.interp(x, s, field) for field in a.T], axis=-1)

        mid = interp(data[k:2 * k])
        edge = interp(strip)
        width = half_width * np.sin(np.pi * (0.12 + 0.88 * x)) ** 0.88
        lift = interp(v - (v @ side)[:, None] * side)
        edge[:, :3] = mid[:, :3] + lift + sign * side * (width * wave)[:, None]
        edge[:, :3] += mid[:, 3:6] * ((0.04 * jitter - 0.065 * point) * width)[:, None]
        edge[:, 3:6] = T.unit_rows(mid[:, 3:6] + sign * (0.44 + 0.10 * jitter)[:, None] * side)
        edge[:, 7] = mid[:, 7] + (strip[0, 7] - mid[:, 7]) * wave.clip(0.64, 1)
        offset = sum(map(len, verts))
        verts.append(edge)

        # Join each edge segment to its nearest ridge sample in atlas U.
        i = 0
        u = np.append(edge[:, 6], strip[-1, 6])
        for j, midpoint in enumerate((u[:-1] + u[1:]) / 2):
            while i + 1 < len(ridge) - 1 and (strip[ridge[i], 6] + strip[ridge[i + 1], 6]) / 2 <= midpoint:
                faces.append((offset + j, i, i + 1) if sign > 0 else (offset + j, i + 1, i))
                i += 1
            nxt = offset + j + 1 if j + 1 < len(edge) else len(ridge) - 1
            faces.append((offset + j, i, nxt) if sign > 0 else (offset + j, nxt, i))
    a = np.concatenate(verts)
    return a[:, :3], T.unit_rows(a[:, 3:6]), a[:, 6:], np.array(faces)


def bough(g, start, d, L, W, droop, rng, segs, row, side_sprays, far, roll=0.0, rise=0.10, fold=0.22):
    """One drooping, folded, serrated bough blade from 'start' outward along
    the horizontal direction d. uv: u along the bough, v across the atlas row."""
    up = np.array([0.0, 1.0, 0.0])
    side0 = T.unit(np.cross(up, d))
    side = T.unit(side0 * math.cos(roll) + up * math.sin(roll))
    s = np.linspace(0, 1, segs + 1)
    spine = start[None] + d[None] * (L * s)[:, None] + up[None] * (L * (rise * s - droop * s ** 2))[:, None]
    w = W * np.sin(np.pi * np.clip(0.12 + 0.88 * s, 0, 1)) ** 0.75
    serr = np.where(np.arange(segs + 1) % 2 == 0, 1.0, 0.62)
    serr[0] = serr[-1] = 1.0
    t = T.unit_rows(np.gradient(spine, axis=0))
    nrm = T.unit_rows(np.cross(t, side[None].repeat(len(s), 0)) * -1)     # blade's up side
    if (nrm[:, 1] < 0).mean() > 0.5:
        nrm = -nrm
    left = spine + side[None] * (w * serr)[:, None] - nrm * (fold * w)[:, None]
    serr2 = np.roll(serr, 1)
    serr2[0] = serr2[-1] = 1.0
    right = spine - side[None] * (w * serr2)[:, None] - nrm * (fold * w)[:, None]
    ridge = spine + nrm * (0.08 * w)[:, None]
    P = np.concatenate([left, ridge, right])
    v0, v1 = row / 4 + 0.006, (row + 1) / 4 - 0.006
    vm = 0.5 * (v0 + v1)
    U = 0.01 + 0.98 * s
    UV = np.concatenate([np.stack([U, np.full_like(U, v0 + (vm - v0) * (1 - serr) * 0.8)], 1),
                         np.stack([U, np.full_like(U, vm)], 1),
                         np.stack([U, np.full_like(U, v1 - (v1 - vm) * (1 - serr2) * 0.8)], 1)])
    outward = T.unit_rows(np.repeat(d[None], len(s), 0) + 0.3 * up)
    shade = T.unit_rows(0.55 * nrm + 0.45 * outward)
    N = np.concatenate([shade, shade, shade])
    k = segs + 1
    Tr = []
    for j in range(segs):
        for a0, b0 in ((0, k), (k, 2 * k)):
            a, b, c, e = a0 + j, a0 + j + 1, b0 + j + 1, b0 + j
            Tr += [(a, b, c), (a, c, e)]
    Tr = np.array(Tr)
    if not far:
        P, N, UV, Tr = rounded_bough(P, N, UV, side, segs)
    tri = P[Tr]
    gn = np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0]).sum(0)
    if gn[1] < 0:
        Tr = Tr[:, ::-1]
    g.add(P, N, UV, Tr)
    if side_sprays:
        for f in (0.42, 0.68):
            j = int(f * segs)
            for sg in (-1, 1):
                d2 = T.unit(d * 0.55 + side0 * sg * 0.83)
                d2 = T.unit(np.array([d2[0], 0, d2[2]]))
                bough(g, spine[j] - up * 0.02, d2, L * 0.36 * rng.uniform(0.8, 1.1), W * 0.42, droop * 1.6, rng,
                      max(4, segs // 2), (row + 1) % 4, False, far, roll=roll * 0.5 + rng.uniform(-0.22, 0.22),
                      rise=0.05, fold=fold)


# 27 Nov (user: "the tree models are black cones at the top with leaves
# sticking out, should the cones not have a wood texture?"): the bough
# conifers' core was one near-black cone (core_colour, 0.005 linear) from
# the crown base to 0.97 H, wider than the trunk, so the trunk's bark was
# hidden inside it, the gaps between the tiers showed a black cone and its
# tip stood bare above the top whorl. Now (CONIFER_BARK_CORE): the bark
# trunk ends in the top whorl and a needled leader carries on to the
# original's height; the core is a short dark-needle skirt under each whorl
# (the needle atlas darkened, crown_core), so between the tiers the gaps open
# onto shaded needles and, just above each whorl, the brown trunk and the
# bark of each bough's base. False: the old black core.
CONIFER_BARK_CORE = True


def conifer_bark_core(meas, far, st, tiers, spacing, whorl_boughs, cxz, tr, bark, leaf, core):
    rng = np.random.default_rng(97)          # own stream: the boughs' layout stays as before
    H, cb = meas["height"], meas["crown_base"]
    cx0, cz0 = cxz
    slim = st.get("slim", 0.85)
    y_top = float(tiers[-1])

    def trunk_r(y):
        y = np.asarray(y, float)
        return np.maximum(tr * (1 - 0.85 * y / H) * (1 + 0.5 * np.exp(-y / 0.35)), 0.035)

    # trunk: bark from the ground into the top whorl, a little sway
    ys = np.linspace(0, y_top, 7 if far else 18)
    sway = np.stack([np.sin(ys * 0.9 + 1.3), np.zeros_like(ys), np.cos(ys * 0.7 + 0.4)], 1) * 0.025 * (ys / H)[:, None]
    path = np.stack([np.full_like(ys, cx0), ys, np.full_like(ys, cz0)], 1) + sway
    T.tube(bark, path, trunk_r(ys), 6 if far else 12, (0, 0, 1, 1), u_rep=2, v_per_unit=0.3)
    # leader: a thin bark shoot from the top whorl to the original's height,
    # carrying two short upswept whorls and a tip tuft of needles
    lead_len = H - y_top
    lp = bezier(np.array([cx0, y_top - 0.05, cz0]), np.array([cx0, y_top + 0.5 * lead_len, cz0]),
                np.array([cx0 + 0.02, H - 0.02, cz0]), 4 if far else 6)
    T.tube(bark, lp, np.linspace(float(trunk_r(y_top)), 0.012, len(lp)), 5 if far else 8, (0, 0, 1, 1), u_rep=1, v_per_unit=0.3)
    # the leader's needles: a tapering sheath of needles round the shoot, to a point
    sp = bezier(np.array([cx0, y_top - 0.1, cz0]), np.array([cx0, y_top + 0.5 * lead_len, cz0]),
                np.array([cx0 + 0.02, H, cz0]), 4 if far else 7)
    T.tube(leaf, sp, np.linspace(0.11, 0.008, len(sp)) * (1 - 0.25 * np.linspace(0, 1, len(sp)) ** 2),
           5 if far else 9, (0.1, 0.02, 0.9, 0.24), u_rep=1, v_per_unit=0.2)
    # short, gently upswept shoots on the leader and, between the top whorls
    # (no lighter in-between whorl there), an extra whorl each, so the top is
    # a dense spire of needles, not a bare pole
    golden = math.pi * (3 - math.sqrt(5))
    extra = [(0.5 * (tiers[-3] + tiers[-2]), 6, None), (0.5 * (tiers[-2] + tiers[-1]), 5, None)]
    extra += [(y_top + f * lead_len, n, L) for f, n, L in ((0.22, 4, 0.42), (0.48, 4, 0.3), (0.72, 3, 0.18))]
    for i, (y, n, L0) in enumerate(extra):
        R = max(T.radius_at(meas, y), T.radius_at(meas, y, True)) * slim
        rel = (y - cb) / max(H - cb, 1e-3)
        for b in range(n):
            th = (i + 7) * golden + 2 * math.pi * b / n + rng.normal(0, 0.25)
            d = np.array([math.cos(th), 0, math.sin(th)])
            if L0 is None:
                L = max(0.72 * R, 0.4) * rng.uniform(0.75, 1.05)
                droop = st.get("droop", 0.5) * (1.25 - 0.30 * rel) * rng.uniform(0.75, 1.35)
                yj = y + rng.normal(0, 0.26 * spacing)
                rise_e, roll_e, fold_e = rng.uniform(0.04, 0.22), rng.uniform(-0.45, 0.45), 0.35
            else:
                L = L0 * rng.uniform(0.8, 1.15)
                droop = rng.uniform(-0.10, 0.14)
                yj = y + rng.normal(0, 0.10 * lead_len)
                rise_e, roll_e, fold_e = rng.uniform(0.22, 0.44), rng.uniform(-0.48, 0.48), 0.36
            W = max(0.1, 2 * math.pi * 0.55 * L / n)
            bough(leaf, np.array([cx0, yj, cz0]) + d * 0.02, d, L, W, droop, rng,
                  4 if far else 8, int(rng.integers(0, 4)), False, far,
                  roll=roll_e, rise=rise_e, fold=fold_e)
    # inner skirts of shaded needles under each whorl (tucked in at the top so upper whorls don't read as plates)
    sides, rings = (6, 2) if far else (12, 3)
    skirt_ys = list(tiers) + [e[0] for e in extra[:2]]
    for k, y in enumerate(skirt_ys):
        top = k >= len(tiers) - 2
        R = max(T.radius_at(meas, y), T.radius_at(meas, y, True)) * slim
        r0 = float(trunk_r(y)) + 0.015
        r1 = max(r0 + 0.06, (0.22 if top else 0.42) * R)
        y0, y1 = y + 0.04 * spacing, y - (0.45 if top else 0.74) * spacing
        P, N, UV = [], [], []
        ph = rng.uniform(0, 2 * math.pi)
        for i in range(rings + 1):
            t = i / rings
            rr = r0 + (r1 - r0) * t ** 0.7
            yy = y0 + (y1 - y0) * t
            for j in range(sides + 1):
                a = ph + 2 * math.pi * j / sides
                P.append((cx0 + rr * math.cos(a), yy, cz0 + rr * math.sin(a)))
                N.append(T.unit(np.array([math.cos(a), 0.6, math.sin(a)])))
                UV.append((0.03 + 0.94 * j / sides, 0.01 + 0.23 * t + 0.25 * (k % 4)))
        Tr = []
        for i in range(rings):
            for j in range(sides):
                a0, b0, c0, d0 = i * (sides + 1) + j, i * (sides + 1) + j + 1, (i + 1) * (sides + 1) + j + 1, (i + 1) * (sides + 1) + j
                Tr += [(a0, c0, b0), (a0, d0, c0)]
        P, Tr = np.array(P), np.array(Tr)
        tri = P[Tr]
        gn = np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0])
        out = tri.mean(1) - np.array([cx0, 0, cz0])
        out[:, 1] = 0
        if np.einsum("ij,ij->i", gn, out).sum() < 0:
            Tr = Tr[:, ::-1]
        core.add(P, np.array(N), np.array(UV), Tr)
    # bark at the base of each whorl bough (near and mid level): a short
    # tapering stub along the bough's spine, under the needles
    if not far:
        up = np.array([0.0, 1.0, 0.0])
        for k, start, d, L, droop in whorl_boughs:
            if k >= len(tiers) - 1:
                continue
            s = np.linspace(0, 0.42, 3)
            sp = start[None] - d[None] * 0.5 * tr + d[None] * (L * s)[:, None] + up[None] * (L * (0.10 * s - droop * s ** 2) - 0.035)[:, None]
            r_b = min(0.06, 0.32 * float(trunk_r(start[1])) + 0.02)
            T.tube(bark, sp, np.linspace(r_b, 0.018, 3), 4, (0, 0, 1, 1), u_rep=1, v_per_unit=0.5)


def build_conifer_boughs(meas, level, rng, st):
    far = level == "far"
    H, cb = meas["height"], meas["crown_base"]
    tr = max(meas["trunk_r"], 0.08)
    leaf, bark, core = T.Geo(), T.Geo(), T.Geo()
    cx0, cz0 = T.centre_at(meas, cb + 0.3 * (H - cb))
    if not CONIFER_BARK_CORE:
        ys = np.linspace(0, H * 0.97, 6 if far else 12)
        path = np.stack([np.full_like(ys, cx0), ys, np.full_like(ys, cz0)], 1)
        T.tube(bark, path, tr * (1 - 0.85 * ys / H) * (1 + 0.5 * np.exp(-ys / 0.35)), 6 if far else 10, (0, 0, 1, 1), u_rep=2, v_per_unit=0.3)
    n_t = int(np.clip(round((H - cb) / (1.0 if far else 0.62)), 8 if far else 12, 12 if far else 20))
    tiers = cb + (H * 0.94 - cb) * (np.linspace(0, 1, n_t) ** 1.12)
    spacing = (H * 0.94 - cb) / max(n_t - 1, 1)
    nb = st.get("boughs", 9) - (2 if far else 0)
    golden = math.pi * (3 - math.sqrt(5))
    slim = st.get("slim", 0.85)
    tiers = tiers + rng.normal(0, 0.12 * spacing, len(tiers)) * (np.arange(len(tiers)) > 0)
    whorl_boughs = []
    for k, y0 in enumerate(tiers):
        # a whorl, and (below the top) a lighter whorl of short boughs between
        # whorls, so the tiers are ragged and the core shows only in gaps
        for inter in ((False, True) if k < len(tiers) - 2 and not far else (False,)):
            y = y0 - 0.5 * spacing if inter else y0
            if y < cb:
                continue
            rel = (y - cb) / max(H - cb, 1e-3)
            droop0 = st.get("droop", 0.5) * (1.25 - 0.30 * rel)
            nbw = max(3, nb // 2 + 1) if inter else nb
            for b in range(nbw):
                if rng.uniform() < 0.08:
                    continue                                     # a missing bough: ragged tiers
                th = k * golden + (0.5 if inter else 0.0) * 2 * math.pi / nbw + 2 * math.pi * b / nbw + rng.normal(0, 0.15)
                d = np.array([math.cos(th), 0, math.sin(th)])
                yr = y - 0.25 * spacing
                rx, rz = T.radius_at(meas, yr), T.radius_at(meas, yr, True)
                R = math.hypot(rx * math.cos(th), rz * math.sin(th)) * slim
                L = max(R, 0.25) * rng.uniform(0.66, 0.9) * (0.62 if inter else 1.0)
                W = max(0.12, 2 * math.pi * 0.55 * L / nbw * (1.25 if not inter else 1.0))
                top_w = max(0.0, (rel - 0.45) / 0.55)
                y_jit = (0.08 + 0.22 * top_w) * spacing
                start = np.array([cx0, y + rng.normal(0, y_jit), cz0]) + d * tr * 0.5
                droop = droop0 * rng.uniform(0.70 if top_w > 0 else 0.8, 1.40 if top_w > 0 else 1.25) * (1.15 if inter else 1.0)
                rise_b = 0.10 + top_w * rng.uniform(-0.04, 0.20)
                roll_b = rng.uniform(-0.46, 0.46) * (0.25 + 0.75 * top_w)
                fold_b = 0.22 + 0.16 * top_w
                bough(leaf, start, d, L, W, droop, rng, (5 if inter else 6) if far else (9 if inter else 12),
                      int(rng.integers(0, 4)), not far and not inter, far, roll=roll_b, rise=rise_b, fold=fold_b)
                if not inter:
                    whorl_boughs.append((k, start, d, L, droop))
        # dark core segment: the gaps between boughs open onto shade, not sky
    if CONIFER_BARK_CORE:
        conifer_bark_core(meas, far, st, tiers, spacing, whorl_boughs, (cx0, cz0), tr, bark, leaf, core)
        return {"bark": bark, "leaf": leaf, "core": core}
    cy = np.linspace(cb - 0.2, H * 0.97, 8)
    cr = np.array([max(0.12, 0.3 * slim * T.radius_at(meas, y)) for y in cy])
    cr[-1] = 0.05
    cpath = np.stack([np.full_like(cy, cx0), cy, np.full_like(cy, cz0)], 1)
    T.tube(core, cpath, cr, 8 if far else 12, (0, 0, 1, 1), u_rep=2, v_per_unit=0.5, cap=False)
    # leader
    top = np.array([cx0, tiers[-1], cz0])
    T.tube(leaf, bezier(top, top + np.array([0, 0.5, 0]), np.array([cx0, H, cz0]), 4), np.linspace(0.18, 0.02, 4),
           5, (0.01, 0.01, 0.2, 0.24), u_rep=1, v_per_unit=0.1)
    return {"bark": bark, "leaf": leaf, "core": core}


def build_cedar_plates(meas, level, rng, st):
    """Cedar habit (the original's cards: a red trunk carrying a few layers of
    broad, flat, clumpy sprays): 4-5 irregular layers, each a few flattened
    spray masses on near-horizontal limbs, not a full ring."""
    far = level == "far"
    H, cb = meas["height"], meas["crown_base"]
    tr = max(meas["trunk_r"], 0.1)
    leaf, bark = T.Geo(), T.Geo()
    cx0, cz0 = T.centre_at(meas, cb + 0.4 * (H - cb))
    ys = np.linspace(0, H * 0.95, 6 if far else 12)
    path = np.stack([np.full_like(ys, cx0), ys, np.full_like(ys, cz0)], 1) + rng.normal(0, 0.06, (len(ys), 3)) * np.array([1, 0, 1])
    T.tube(bark, path, tr * (1 - 0.75 * ys / H) * (1 + 0.5 * np.exp(-ys / 0.4)), 6 if far else 12, (0, 0, 1, 1), u_rep=2, v_per_unit=0.3)
    n_t = 6
    tiers = cb + 0.12 * (H - cb) + (0.8 * (H - cb)) * np.linspace(0, 1, n_t) ** 0.9 + rng.normal(0, 0.2, n_t)
    centre = np.array([cx0, 0.5 * (cb + H), cz0])
    for k, y in enumerate(tiers):
        R = max(T.radius_at(meas, y), T.radius_at(meas, y, True), 0.8)
        n_p = int(rng.integers(4, 6)) if k < n_t - 1 else 3
        th0 = rng.uniform(0, 2 * math.pi)
        for p in range(n_p):
            th = th0 + 2 * math.pi * p / n_p + rng.normal(0, 0.35)
            d = np.array([math.cos(th), 0, math.sin(th)])
            rr = R * rng.uniform(0.38, 0.58)
            c = np.array([cx0, y + rng.normal(0, 0.2), cz0]) + d * rr
            pr = R * rng.uniform(0.34, 0.46)
            # a spray: two or three overlapping flattened clumps along the limb
            for q in range(2 if far else 3):
                cq = c + d * pr * (q - 0.8) * 0.55 + T.rand_unit(rng) * np.array([0.25, 0.08, 0.25]) * pr
                rq = pr * rng.uniform(0.55, 0.75)
                lump(leaf, cq, (rq, max(0.3, 0.45 * rq), rq), rng, 1 if far else 2, centre, 1.8, flat=0.6, amp=1.3, out_w=0.2)
            st_ = np.array([cx0, y - 0.3 * pr, cz0])
            lp = bezier(st_, st_ + d * rr * 0.5 + np.array([0, 0.15, 0]), c - d * pr * 0.2 - np.array([0, 0.1, 0]), 4 if far else 7)
            T.tube(bark, lp, np.linspace(tr * 0.4, 0.07, len(lp)), 5 if far else 7, (0, 0, 1, 1), u_rep=1, v_per_unit=0.35)
    lump(leaf, np.array([cx0, H * 0.93, cz0]), (0.7, 0.45, 0.7), rng, 2, centre, 1.8)
    return {"bark": bark, "leaf": leaf}


def build_cedar(meas, level, rng, st):
    """Full, lush tiered cedar: wide overlapping horizontal bough shelves sized to 2001's card."""
    far = level == "far"
    m = dict(meas, kind="broadleaf")
    H, cb = m["height"], m["crown_base"]
    leaf, bark = T.Geo(), T.Geo()
    M = 22 if far else 48
    af = 0.80 if far else 0.94
    stretch = (1.24, 0.82, 1.24) if far else (1.18, 0.90, 1.18)
    cs, rs = mass_layout(m, rng, M, stretch=stretch, area_frac=af)
    cx0, cz0 = T.centre_at(m, (cb + H) / 2)
    centre = np.array([cx0, (cb + H) / 2, cz0])
    ts = 2.4
    for c, r in zip(cs, rs):
        lump(leaf, c, r, rng, 2 if far else 3, centre, ts, flat=0.62, amp=1.05, out_w=0.25)
        horiz = T.unit(np.array([c[0] - centre[0], 0.0, c[2] - centre[2]]))
        a0 = rng.uniform(0, 2 * math.pi)
        n_ext = 2 if far else 3
        for q in range(n_ext):
            th = a0 + 2 * math.pi * q / n_ext + rng.normal(0, 0.35)
            dv = T.unit(np.array([math.cos(th), rng.uniform(-0.22, 0.35), math.sin(th)]) + 0.35 * horiz)
            rr = r * np.array([rng.uniform(0.55, 0.74), rng.uniform(0.52, 0.68), rng.uniform(0.55, 0.74)])
            lump(leaf, c + dv * r * 0.66, rr, rng, 1 if far else 2, centre, ts, flat=0.56, amp=1.15, out_w=0.25)
    skeleton(bark, m, rng, cs, rs, far, stems=1, groups=1, fork=cb + 0.14 * (H - cb), cedar=True)
    return {"bark": bark, "leaf": leaf}


def build(meas, level, rng, st):
    kind = meas["kind"]
    if crown_kind(meas, st, level):
        if level == "mid":
            # the shared beech/cedar mid level: the beech's crown with its leaf
            # clusters lying flat in layers (reads as either at mid distance;
            # both cards are full oval crowns; t26: stacked tiers read as topiary)
            st = dict(st, layered=True)
        return build_crown(meas, level, rng, st)
    if level == "mid":
        # the shared beech/cedar mid level: a neutral open tree, its leaf masses
        # flattened into layers (a cedar's plates, a beech's clumps), more open
        st = dict(st, flat=(1.12, 0.62, 1.12), area_frac=0.62, masses=(26, 13))
        return build_masses(meas, "near", rng, st)
    if kind == "conifer" and meas["name"] == "T_CEDAR":
        return build_cedar(meas, level, rng, st)
    if kind == "conifer" and not st.get("column"):
        return build_conifer_boughs(meas, level, rng, st)
    return build_masses(meas, level, rng, st)


# ------------------------------------------------------------------ textures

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


def pal_col(pal, q):
    q = float(np.clip(q, 0, len(pal) - 1))
    i = min(int(q), len(pal) - 2)
    return pal[i] * (1 - (q - i)) + pal[i + 1] * (q - i)


STYLE_LEAF = {  # leaf length (px at 2048), width/length, layers, q range (palette index) dark..light
    "ovate": (64, 0.55, 6, (0.4, 2.5)),
    "small": (44, 0.6, 6, (0.5, 2.6)),
    "narrow": (60, 0.26, 7, (0.6, 2.7)),
    "needle": (40, 0.14, 7, (0.3, 2.8)),
    "cedar": (44, 0.17, 8, (0.5, 3.6)),
}


def leaf_style(meas, st):
    if st.get("leaf_style"):
        return st["leaf_style"]
    n = meas["name"]
    if n in ("T_OLIVE",):
        return "narrow"
    if n in ("T_BIRCH", "T_BUSH", "T_BUSH_A", "T_BUSH_B"):
        return "small"
    if n == "T_CEDAR":
        return "cedar"
    if n.startswith("T_CYPRESS"):
        return "needle"
    return "ovate"


def paint_masses(meas, rng, style, W=2048):
    """Tileable, opaque leaf-mass texture: layers of leaves from dark (deep)
    to light (outer), every gap showing the darker layer below."""
    pal = meas["palette"]
    L, ratio, layers, (q0, q1) = STYLE_LEAF[style]
    cv = HCanvas(W, W)
    cv.c[:] = pal[0] * 0.55
    cv.a[:] = 1
    for layer in range(layers):
        f = layer / max(layers - 1, 1)
        area = L * L * 1.3 if style in ("needle", "cedar") else L * L * ratio * 0.7
        n = int((W * W) / area * (0.55 if layer else 0.9))
        for _ in range(n):
            p = rng.uniform(0, W, 2)
            if style in ("needle", "cedar"):
                # a small fan spray of needles
                ang = rng.uniform(0, 2 * math.pi)
                q = q0 + (q1 - q0) * f + rng.normal(0, 0.35)
                col = pal_col(pal, q)
                for kk in range(5):
                    a2 = ang + (kk - 2) * 0.32
                    cv.leaf_h(p, a2, L * rng.uniform(0.8, 1.2), L * ratio, col * rng.uniform(0.9, 1.1), layer + 0.5 * kk / 5, k=2)
                continue
            ang = rng.uniform(0, 2 * math.pi)
            q = q0 + (q1 - q0) * f + rng.normal(0, 0.35)
            col = pal_col(pal, q)
            if style == "narrow" and rng.uniform() < 0.2:
                g = col.mean()
                col = col * 0.6 + np.array([g, g * 1.04, g * 0.98]) * 0.55        # olive: silvery undersides
            cv.leaf_h(p, ang, L * rng.uniform(0.75, 1.2), L * ratio * rng.uniform(0.8, 1.15), col, layer + rng.uniform(0, 0.6))
    img = cv.result()
    return img[..., :3], cv.h


def paint_boughs(meas, rng, Wd=2048):
    """Four bough sprays, one per row (u along the bough, v across): an under
    layer of darker needles, then a twig with side twigs angled toward the
    tip, fine needles on all of them, light at the twig ends (new growth,
    a little bluer); shade between."""
    pal = meas["palette"]
    Hr = Wd // 4                      # row height: four rows, a square atlas
    cv = HCanvas(Wd, Hr * 4)
    cv.c[:] = pal[1] * 0.6               # shade between needles (pal[0] * 0.7 was too contrasty: close-up flicker 1.3-1.7x the cards, g5)
    cv.a[:] = 1
    tint = np.array([0.93, 1.0, 1.08])
    top = len(pal) - 2.0               # tips below the lightest card colours (20 Nov, g3: frosty pale tips from above)
    for row in range(4):
        y0 = row * Hr
        yc = y0 + Hr / 2
        # under layer: loose dark needles everywhere in the row
        for _ in range(int(Wd * Hr / 260)):
            p = np.array([rng.uniform(0, Wd), rng.uniform(y0 + 2, y0 + Hr - 2)])
            ang = rng.uniform(0, 2 * math.pi)
            ln = Hr * 0.06 * rng.uniform(0.7, 1.3)
            e = p + ln * np.array([math.cos(ang), math.sin(ang)])
            e[1] = np.clip(e[1], y0 + 1, y0 + Hr - 1)
            cv.stroke(p, e, Hr * 0.012, Hr * 0.005, pal_col(pal, rng.uniform(0.8, 1.7)), rng.uniform(0, 0.6), wrap=False)
        twigs = [(np.array([0.0, yc]), np.array([Wd - 4.0, yc + rng.normal(0, 3)]), 1.0, 0.0)]
        x = 20.0
        sgn = 1
        while x < Wd * 0.95:
            t = x / Wd
            ang = math.radians(rng.uniform(34, 52))
            L = (Hr * 0.5 - 6) / math.sin(ang) * (1 - 0.35 * t) * rng.uniform(0.85, 1.05)
            a = np.array([x, yc])
            b = a + L * np.array([math.cos(ang), math.sin(ang) * sgn])
            b[1] = np.clip(b[1], y0 + 4, y0 + Hr - 4)
            twigs.append((a, b, 0.6, t))
            x += Wd / 40 * rng.uniform(0.7, 1.2)
            sgn = -sgn
        for a, b, wt, t in twigs:
            cv.stroke(a, b, Hr * 0.03 * wt, Hr * 0.012, pal_col(pal, 0.6) * np.array([1.3, 1.0, 0.7]), 1.0, wrap=False)
        nl = Hr * 0.075
        for a, b, wt, t0 in twigs:
            d = b - a
            Ld = np.linalg.norm(d)
            u = d / Ld
            nrm = np.array([-u[1], u[0]])
            for s_ in np.arange(0.02, 1.0, 3.0 / Ld):
                p = a + d * s_
                for side in (-1, 1):
                    ln = nl * (1 - 0.3 * s_) * rng.uniform(0.75, 1.25)
                    sa = math.radians(rng.uniform(45, 70))
                    dv = u * math.cos(sa) + nrm * side * math.sin(sa)
                    q = 1.1 + (1.9 * s_ if wt < 1 else 0.8 * s_) + 0.4 * t0 + rng.normal(0, 0.4)
                    q = min(q, top)
                    col = pal_col(pal, q) * rng.uniform(0.9, 1.1)
                    if q > 2.2:
                        col = col * (1 + 0.5 * (tint - 1))
                    e = p + dv * ln
                    e[1] = np.clip(e[1], y0 + 1, y0 + Hr - 1)
                    cv.stroke(p, e, Hr * 0.011, Hr * 0.004, col, 1.2 + 0.6 * s_ + rng.uniform(0, 0.5), wrap=False)
    img = cv.result()
    return img[..., :3], cv.h


def card_mean(meas):
    """Mean linear colour of the original card's leaves (both near views)."""
    lm = T.leaf_masks(meas)
    px = []
    for ax, img in meas["views"].items():
        m = img[..., 3] > 0.5
        if lm and ax in lm:
            m = m & lm[ax][0]
        px.append(T.srgb_to_lin(img[..., :3][m]))
    px = np.concatenate(px) if px else np.zeros((1, 3))
    return px.mean(0)


def foliage(meas, st):
    """-> (albedo linear rgb (h, w, 3), tangent normal (h, w, 3), style).
    The painted texture's mean colour is set to the card leaves' mean colour
    (hue and saturation of the original; brightness is calibrated later)."""
    rng = np.random.default_rng(5)
    kind = meas["kind"]
    if kind == "conifer" and not st.get("column") and meas["name"] != "T_CEDAR":
        rgb, h = paint_boughs(meas, rng)
        nrm, style = height_to_normal(h, 1.3), "bough"
    else:
        style = leaf_style(meas, st)
        rgb, h = paint_masses(meas, rng, style)
        nrm = height_to_normal(h, 1.1)
    tgt = card_mean(meas)
    if style != "bough":
        # the cards read greener in game than their mean colour: lit flat they
        # take sky light, while the masses' sunlit tops went yellow-olive
        # (20 Nov, launch g2, Land 3)
        lum = float(tgt @ np.array([0.2126, 0.7152, 0.0722]))
        # crowns (26 Nov): their gain is higher, which carried the olive cards' mean
        # to yellow-olive in Blender; greener still
        if meas["name"] == "T_CEDAR":
            tgt = tgt * np.array([1.06, 1.02, 0.88])
        else:
            tgt = tgt * (np.array([0.8, 1.0, 1.1]) if crown_kind(meas, st) else np.array([0.9, 1.0, 1.06]))
        tgt = tgt * lum / float(tgt @ np.array([0.2126, 0.7152, 0.0722]))
    cur = rgb.reshape(-1, 3).mean(0)
    rgb = np.clip(rgb * (tgt / np.maximum(cur, 1e-4))[None, None], 0, 1)
    return rgb.astype(np.float32), nrm, style
