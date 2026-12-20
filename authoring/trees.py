"""Generate tree meshes from measurements or synthetic crown profiles."""
import math
import numpy as np


PX = 40.0                      # measurement raster, pixels per model unit

# kind per model; models not listed keep their original cards
KIND = {
    "T_CONIFER": "conifer", "T_CONIFER_A": "conifer", "T_PINE": "conifer",
    "T_CYPRESS": "conifer", "T_CYPRESS_A": "conifer",
    "T_OAK": "broadleaf", "T_OAK_A": "broadleaf", "T_BEECH": "broadleaf", "T_BIRCH": "broadleaf",
    "T_OLIVE": "broadleaf", "T_CEDAR": "conifer",
    "T_COPSE": "copse", "T_COPSE_A": "copse",
    "T_PALM": "palm", "T_PALM_A": "palm", "T_PALM_B": "palm", "T_PALM_C": "palm",
    "T_BUSH": "bush", "T_BUSH_A": "bush", "T_BUSH_B": "bush",
    "T_HEDGE": "hedge", "T_HEDGE_A": "hedge",
}
# hand-set style knobs per kind (shape and colour come from the measurement)
STYLE = {
    "conifer": dict(tier=0.85, branches=8, spray=0.9, droop_deg=26, slim=0.85, leaf_gain=1.0),
    "broadleaf": dict(clusters=1900, card=1.15, limbs=6, clumps=16, leaf_gain=1.0),
    "copse": dict(clusters=900, card=1.2, limbs=4, clumps=8, leaf_gain=1.0),
    "palm": dict(fronds=28, frond_w=0.65, leaf_gain=1.0),
    "bush": dict(clusters=260, card=0.55, leaf_gain=1.0),
    "hedge": dict(clusters=1400, card=0.8, leaf_gain=1.0),
}
# In-game brightness factor on top of the Blender calibration (17 Nov,
# launches 3-4): Remix lights the original cards much more evenly than
# Blender does (they read as flat, bright paper), so matching the cards under
# Blender's sun left the 3D trees too dark in game. Measured medians of
# foliage pixels, original vs first build, at the same poses: palms 1.8x in
# linear luminance, conifers 15x (that also had black-fringed needles and a
# crown too dense to let light in, both fixed separately).
# Second build (launches 5-6): palms then 1.27x too bright and too lime
# (saturation 0.77 vs 0.60), conifers bright on their lit side but yellower
# than the original's cool green; the far conifers pale and thin from the
# high camera.
# Round two (18 Nov), matched at the game's high camera (village-high, the
# camera the game is mostly played from): build 3's conifer crowns measured
# 0.279 linear luminance against the original cards' 0.092 (3.0x too
# bright, mint from above) with the factor at 3.0, i.e. the plain Blender
# calibration was right at that camera; the close-up darkness that drove the
# factor up came from black-fringed needles and a crown too dense, both
# fixed. Palms: brightness right, saturation 0.49 vs 0.60 at 0.85.
# Round two first try (launches 11-14, renderer 5af04ec): conifer crowns at
# village-high 0.60x the original's luminance at factor 1.1, still a little
# fuller than the originals; palms about 0.7x (mixed mask), colour right.
# Round three (18 Nov, assets launches 2-6, renderer 545c94f, same-run pairs:
# rtx.enableReplacementMeshes switched off mid-run, so terrain, sky and
# exposure are identical): broadleaf crowns (olive/birch far level) at the
# Land 5 high camera 1.29x the original cards' luminance (median of 6), bushes
# close up on Land 3 1.28x and a little paler (saturation 0.43 vs 0.48);
# broadleaf, copse, bush and hedge share the correction (hedges: not on screen
# in any launch). Conifers: see CONIFER_NOTE below.
# 19 Nov (assets launch 2, village-high, crown pixels only, same-run halves):
# conifers 1.23x the cards' median luminance with the solid far level and
# cored mid level at 1.8 -> 1.5 for both.
# 20 Nov (assets launch g1, village-high, sculpted boughs): conifer crowns
# 1.53x the cards' median luminance at 1.5 -> 1.0 (near and far).
# 20 Nov (launch g3, Land 3 Egyptian high): broadleaf/bush crowns (leaf masses)
# 1.44x the cards' median luminance at 1.1 -> 0.77.
# 20 Nov (launches g4/g5): Land 1 conifers 1.19x the cards (median, tutorial
# bar excluded) at 1.0 -> 0.85; Land 5 broadleaf read darker and denser than
# the cards at 0.77 (not measured: no tree-less shot at that pose) -> 0.82.
# 20 Nov (g9, Land 3 Egyptian high, far masses at 0.6 of the far card's
# area): broadleaf/bush crowns 1.28x median, saturation 0.38 vs 0.49 -> 0.66,
# saturation 1.08 -> 1.3.
# 23 Nov (a23-t1, Land 3 Japanese mid -> Egyptian high, same-run halves, mixed
# tree/ground pixels): broadleaf crowns 0.89x the cards close up, 0.62x (median) /
# 0.95x (mean) for the far stands, saturation 0.45-0.53 vs 0.54-0.62 -> 0.66 -> 0.78,
# far 0.66 -> 0.8, saturation 1.45 -> 1.7.
# 26 Nov: broadleaf kinds rebuilt as continuous crowns (tree_shapes.build_crown): factors restarted at 1.0;
# t26-new-l3 (Land 3 close): crowns 0.94x median / 1.46x mean of the cards, lit tops light lime -> 0.9
GAME_FACTOR = {"conifer": 0.85, "palm": 1.3, "broadleaf": 0.9, "copse": 0.9, "bush": 0.9, "hedge": 0.9}
# Far level (solid crowns, FAR_SOLID): the Blender far calibration matches the
# solid crown to the original far card under one sun; this is the in-game
# factor on top of it (19 Nov: starts at the leafy far level's factors).
# (g10: Land 3 far conifer stands 1.32x median / 1.69x mean at 0.85, Land 1
# 1.13x / 0.94x -> far conifers 0.72; broadleaf on Land 3 0.87x / 1.14x)
FAR_GAME_FACTOR = {"conifer": 0.72, "palm": 1.3, "broadleaf": 1.0, "copse": 1.0, "bush": 1.0, "hedge": 1.0}
# 23 Nov: broadleaf/hedge masses still read greyer than the cards (g10: 0.52 vs 0.59) -> 1.45
SATURATION = {"conifer": 1.0, "palm": 1.05, "broadleaf": 1.0, "copse": 1.0, "bush": 1.0, "hedge": 1.0}
# per-model adjustments of the kind's knobs (shape still from the measurement)
def eff_kind(meas):
    return "broadleaf" if meas["name"] == "T_CEDAR" else meas["kind"]


SPECIES = {
    # full, denser, warm-olive tiered cedar (near/mid/far) matching 2001's full tiered cedar crown
    "T_CEDAR": dict(tier=1.35, branches=5, spray=1.25, droop_deg=10, slim=1.0, core=False, gain_mul=1.16, far_gain_mul=1.05),
    # birch and beech (19 Nov): the round dense crowns did not match the
    # originals' open, slim cards; leaves now only where the original's cards
    # show leaves (front and side), birch from four splaying stems
    "T_BIRCH": dict(clusters=900, clumps=0, card=0.85, limbs=8, stems=4, follow=True, core=False, area_frac=0.7, masses=(32, 16)),
    # open, gappy (19 Nov, launch 9, Land 5: the olives read as round dense
    # balls next to the open original cards: leaves follow the cards, no core; far uses open clumps instead of round ball)
    "T_OLIVE": dict(clusters=850, clumps=0, card=0.9, limbs=6, follow=True, core=False, area_frac=0.75, masses=(28, 15), far_open=True, far_area_frac=0.60),
    "T_BEECH": dict(clusters=950, clumps=0, card=0.9, limbs=10, follow=True, core=False, area_frac=0.72, masses=(30, 15)),
    # oaks: the outline of the original's cards as well (19 Nov)
    "T_OAK": dict(follow=True),
    "T_OAK_A": dict(follow=True),
    # Mediterranean cypress: a closed column of upswept sprays, no tiers or
    # skirts (18 Nov, Land 5 Greek town: the tiered spruce read as another tree)
    # 11 Dec (Land 5 Greek village, rl-land5 village-greek-close, same pose as 2001): the cypress crowns drew
    # near-black grey. The column is a closed leaf mass but is calibrated as an open bough conifer: Blender's
    # ratio fell to the 0.7 floor, x0.85 -> leaf gain 0.59, on the darkest card of all (leaf mean 0.023 linear),
    # so the crown albedo was 0.012 linear (other crowns 0.04-0.23), below the leaves' own ~4% specular, which
    # then made the colour (grey sheen, no green). In game the crowns were 0.046x the ground's luminance
    # against 0.23x in 2001 -> x4.5 on both levels (albedo ~0.06, as the hedges and copses).
    "T_CYPRESS": dict(column=True, tier=0.3, branches=9, spray=1.05, droop_deg=-45, slim=1.15, gain_mul=4.5, far_gain_mul=4.5),
    "T_CYPRESS_A": dict(column=True, tier=0.3, branches=9, spray=1.05, droop_deg=-45, slim=1.15, gain_mul=4.5, far_gain_mul=4.5),
}


def kmeans(x, k, rng, it=12):
    c = x[rng.choice(len(x), k, replace=False)]
    for _ in range(it):
        lab = ((x[:, None] - c[None]) ** 2).sum(-1).argmin(1)
        c = np.array([x[lab == j].mean(0) if (lab == j).any() else c[j] for j in range(k)])
    lum = c @ np.array([0.2126, 0.7152, 0.0722])
    o = np.argsort(lum)
    return c[o], np.bincount(lab, minlength=k)[o] / len(x)


def srgb_to_lin(c):
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def lin_to_srgb(c):
    c = np.clip(c, 0, 1)
    return np.where(c <= 0.0031308, c * 12.92, 1.055 * c ** (1 / 2.4) - 0.055)


def radius_at(meas, y, side=False):
    p = meas["profile"]
    return float(np.interp(y, p[:, 0], p[:, 2 if side else 1]))


def centre_at(meas, y):
    p = meas["profile"]
    ok = p[:, 1] > 0
    if not ok.any():
        return 0.0, 0.0
    return float(np.interp(y, p[ok, 0], p[ok, 3])), float(np.interp(y, p[ok, 0], p[ok, 4]))


# ---------------------------------------------------------------- geometry

class Geo:
    """Triangle soup builder: positions, shading normals, uv (image space,
    v down), triangles with cross(b-a, c-a) along the outward normal."""

    def __init__(self):
        self.P, self.N, self.UV, self.T = [], [], [], []
        self.n = 0

    def add(self, P, N, UV, T):
        self.P.append(np.asarray(P, np.float32))
        self.N.append(np.asarray(N, np.float32))
        self.UV.append(np.asarray(UV, np.float32))
        self.T.append(np.asarray(T, np.int64) + self.n)
        self.n += len(P)

    def arrays(self):
        if not self.P:
            return None
        N = np.concatenate(self.N)
        N /= np.maximum(np.linalg.norm(N, axis=1, keepdims=True), 1e-9)
        return np.concatenate(self.P), N, np.concatenate(self.UV), np.concatenate(self.T)

    def tris(self):
        return sum(len(t) for t in self.T)


def frames(path):
    """Parallel-transport frames along a polyline -> tangents, normals, binormals."""
    t = np.gradient(path, axis=0)
    t /= np.maximum(np.linalg.norm(t, axis=1, keepdims=True), 1e-9)
    ref = np.array([1.0, 0, 0]) if abs(t[0][1]) > 0.9 or abs(t[0][0]) < 0.9 else np.array([0, 0, 1.0])
    n = np.cross(t[0], ref)
    n /= np.linalg.norm(n)
    ns = [n]
    for i in range(1, len(t)):
        v = np.cross(t[i - 1], t[i])
        s = np.linalg.norm(v)
        if s > 1e-8:
            ang = math.atan2(s, float(np.dot(t[i - 1], t[i])))
            v /= s
            n = n * math.cos(ang) + np.cross(v, n) * math.sin(ang) + v * np.dot(v, n) * (1 - math.cos(ang))
        ns.append(n / np.linalg.norm(n))
    ns = np.array(ns)
    return t, ns, np.cross(t, ns)


def tube(g, path, radii, sides, uv_rect, u_rep=1.0, v_per_unit=0.5, cap=False):
    """Tapered tube along path; uv: u around (u_rep repeats) inside uv_rect
    columns, v along the length (wrapping is avoided by the caller choosing a
    rect; bark textures tile, so uv may exceed the rect for v)."""
    path = np.asarray(path, np.float64)
    t, n, b = frames(path)
    k = len(path)
    ang = np.linspace(0, 2 * np.pi, sides + 1)
    ring = np.cos(ang)[None, :, None] * n[:, None] + np.sin(ang)[None, :, None] * b[:, None]   # (k, s+1, 3)
    P = path[:, None] + ring * np.asarray(radii)[:, None, None]
    seg = np.r_[0, np.cumsum(np.linalg.norm(np.diff(path, axis=0), axis=1))]
    u0, v0, u1, v1 = uv_rect
    U = u0 + (u1 - u0) * np.broadcast_to(ang[None] / (2 * np.pi) * u_rep, (k, sides + 1))
    V = v0 + np.broadcast_to(seg[:, None] * v_per_unit, (k, sides + 1))
    idx = np.arange(k * (sides + 1)).reshape(k, sides + 1)
    a, b_, c, d = idx[:-1, :-1], idx[:-1, 1:], idx[1:, 1:], idx[1:, :-1]
    # ring goes n -> b (counter-clockwise about t): outward winding a, b, c
    T = np.concatenate([np.stack([a, b_, c], -1).reshape(-1, 3), np.stack([a, c, d], -1).reshape(-1, 3)])
    g.add(P.reshape(-1, 3), ring.reshape(-1, 3), np.stack([U, V], -1).reshape(-1, 2), T)


def card(g, centre, ua, va, w, h, rect, nrm_dir, bend=0.0, segs=1, flip_v=False):
    """Alpha card: width w along ua, height h along va (centre at its base
    middle when va is the growth direction). rect = (u0, v0, u1, v1) in the
    atlas, v down. Geometric normal = ua x va; the caller orients it outward.
    bend: the tip droops along -normal by bend * h (segs rows)."""
    ua = ua / np.linalg.norm(ua)
    va = va / np.linalg.norm(va)
    nn = np.cross(ua, va)
    rows = segs + 1
    s = np.linspace(0, 1, rows)
    P, UV = [], []
    for i, f in enumerate(s):
        base = centre + va * h * f - nn * bend * h * f * f
        for side in (-0.5, 0.5):
            P.append(base + ua * w * side)
            UV.append((rect[0] + (side + 0.5) * (rect[2] - rect[0]), rect[3] - f * (rect[3] - rect[1]) if not flip_v else rect[1] + f * (rect[3] - rect[1])))
    T = []
    for i in range(segs):
        a, b, c, d = 2 * i, 2 * i + 1, 2 * i + 3, 2 * i + 2
        T += [(a, b, c), (a, c, d)]
    N = np.repeat(np.asarray(nrm_dir, np.float64)[None], len(P), 0)
    g.add(P, N, UV, T)


def oriented(ua, va, out):
    """Swap the card's side so its geometric normal faces 'out'."""
    if np.dot(np.cross(ua, va), out) < 0:
        return -ua, va
    return ua, va


def unit(v):
    v = np.asarray(v, np.float64)
    return v / max(np.linalg.norm(v), 1e-9)


def rand_unit(rng):
    v = rng.normal(size=3)
    return v / np.linalg.norm(v)


# atlas layout: foliage atlas 4 x 4 tiles of 256 px; tile (col, row) -> rect
def tile(col, row, n=4):
    return (col / n + 0.004, row / n + 0.004, (col + 1) / n - 0.004, (row + 1) / n - 0.004)


# ---------------------------------------------------------------- species builders

def shade_dir(p, centre, card_n, w_out=0.7, lift=0.25):
    out = unit(p - centre)
    return unit(out * w_out + unit(card_n) * (1 - w_out) + np.array([0, lift, 0]))


def bright_col(frac, rng):
    """Atlas column 0..3 (dark .. light) from a 0..1 'exposure' with noise."""
    return int(np.clip(round(frac * 3 + rng.normal(0, 0.6)), 0, 3))


def unit_rows(v):
    return v / np.maximum(np.linalg.norm(v, axis=1, keepdims=True), 1e-9)


def build_conifer(meas, level, rng, st):
    """Tiered conifer (round two, 18 Nov): whorls of drooping branches whose
    sprays sit on the outer part of each branch and hang as a skirt, with a
    gap below every tier so the dark interior shows between tiers, as on the
    original cards seen from the game's high camera. Branch tips stay inside
    the measured crown outline (r at the tip's height). Branches are evenly
    spread round the trunk, so the far level, which the game turns to face
    the camera, looks the same from every side."""
    H, cb, tr = meas["height"], meas["crown_base"], max(meas["trunk_r"], 0.08)
    far = level == "far"
    leaf, bark = Geo(), Geo()
    cx0, cz0 = centre_at(meas, cb + 0.3 * (H - cb))
    ys = np.linspace(0, H * 0.985, 8 if far else 16)
    path = np.stack([np.full_like(ys, cx0), ys, np.full_like(ys, cz0)], 1)
    radii = tr * (1 - 0.9 * ys / H) * (1 + 0.5 * np.exp(-ys / 0.35))
    tube(bark, path, radii, 6 if far else 10, (0, 0, 1, 1), u_rep=2, v_per_unit=0.3)
    n_t = int(np.clip(round((H - cb) / st["tier"]), 6, 18))
    n_t = max(5, int(n_t * (0.75 if far else 1.0)))
    tiers = cb + (H * 0.93 - cb) * (np.linspace(0, 1, n_t) ** 1.08)
    spacing = (H * 0.93 - cb) / max(n_t - 1, 1)
    nb = st["branches"] - (1 if far else 0)
    golden = math.pi * (3 - math.sqrt(5))
    up = np.array([0, 1.0, 0])
    for k, y in enumerate(tiers):
        rel = (y - cb) / max(H - cb, 1e-3)
        droop = math.radians(st["droop_deg"] * (1.25 - 0.6 * rel))
        for b in range(nb):
            th = k * golden + 2 * math.pi * b / nb + rng.normal(0, 0.08)
            d = np.array([math.cos(th), 0, math.sin(th)])
            dirv = d * math.cos(droop) - up * math.sin(droop)
            # longest branch whose tip (plus its spray) stays inside the measured outline
            spray0 = st["spray"] * (1.5 if far else 1.0)
            L = 0.0
            for f in np.linspace(0.3, 1.6, 27):
                Lt = f * max(radius_at(meas, y), 0.3)
                tip = np.array([cx0, y, cz0]) + dirv * Lt
                rx, rz = radius_at(meas, tip[1]), radius_at(meas, tip[1], True)
                if math.hypot(rx * math.cos(th), rz * math.sin(th)) * st["slim"] >= Lt * math.cos(droop) + 0.15 * spray0:
                    L = Lt
            L *= rng.uniform(0.88, 1.0)
            if L < 0.2:
                continue
            start = np.array([cx0, y, cz0])
            s = np.linspace(0, 1, 4)
            bp = start[None] + dirv[None] * L * s[:, None]
            if not far and not st.get("column"):
                tube(bark, bp, np.array([0.05, 0.035, 0.022, 0.01]) * (0.6 + tr * 2.5), 4, (0, 0, 1, 1), u_rep=1, v_per_unit=0.6)
            side = unit(np.cross(up, d))
            spray = min(st["spray"] * (1.5 if far else 1.0), 0.55 * L + 0.3)
            n_s = max(2, int(round(0.7 * L / (spray * (0.45 if far else 0.3)))))
            column = st.get("column", False)
            for j in range(n_s):
                f = (0.15 if column else 0.35) + (0.85 if column else 0.6) * (j + rng.uniform(-0.2, 0.2)) / max(n_s - 1, 1)
                p = start + dirv * L * min(f, 1.0)
                # spray along the branch, drooping: its far end hangs down
                # (a column's sprays sweep up along the trunk instead)
                va = unit((up * 1.2 + d * 0.35 if column else dirv - up * 0.35) + side * rng.normal(0, 0.15))
                ua = side * math.cos(rng.normal(0, 0.25)) + up * math.sin(rng.normal(0, 0.25))
                ua, va = oriented(ua, va, up + 0.5 * d)
                ln = spray * rng.uniform(0.85, 1.15)
                ln = min(ln, max(0.25, (1.0 - min(f, 1.0)) * L + 0.35 * ln))
                col = bright_col(0.15 + 0.45 * f + 0.15 * rel, rng)
                card(leaf, p - va * ln * 0.2, ua, va, ln * 0.95, ln, tile(col, rng.integers(0, 4)),
                     shade_dir(p, np.array([cx0, y, cz0]), np.cross(ua, va), 0.8, lift=0.0), bend=0.2, segs=1 if far else 2)
            if column:
                continue
            # skirt: one spray hanging from the tip, closing the tier's edge
            tipp = start + dirv * L
            va = unit(-up * 0.8 + d * 0.6)
            ua = side
            ua, va = oriented(ua, va, d)
            ln = min(spray * 1.0, spacing * 0.6)
            card(leaf, tipp - va * ln * 0.15, ua, va, ln * 1.0, ln, tile(int(np.clip(1 + rng.integers(0, 2), 0, 3)), rng.integers(0, 4)),
                 shade_dir(tipp, np.array([cx0, y, cz0]), np.cross(ua, va), 0.85, lift=0.0), bend=0.1, segs=1)
    # leader
    top = np.array([cx0, H * 0.92, cz0])
    for a in range(2 if far else 3):
        th = a * math.pi / (2 if far else 3)
        ua = np.array([math.cos(th), 0, math.sin(th)])
        card(leaf, top - np.array([0, 0.2, 0]), ua, up, 0.35, H * 0.07 + 0.35,
             tile(2, rng.integers(0, 4)), up, segs=1)
    return {"bark": bark, "leaf": leaf}


def envelope_point(meas, rng, cb, H, f_min=0.25, power=0.35, sq=2.0):
    """A point inside the measured crown (elliptic, or squarer with sq > 2)."""
    for _ in range(50):
        y = rng.uniform(cb, H)
        rx, rz = radius_at(meas, y), radius_at(meas, y, True)
        if rx < 0.05 or rz < 0.05:
            continue
        if rng.uniform() > (rx * rz) / max(meas["rx"] * meas["rz"], 1e-6):
            continue                                     # area-weighted acceptance
        th = rng.uniform(0, 2 * math.pi)
        c, s = math.cos(th), math.sin(th)
        if sq > 2:
            k = (abs(c) ** sq + abs(s) ** sq) ** (-1 / sq)
            c, s = c * k, s * k
        f = max(f_min, rng.uniform() ** power)
        cx, cz = centre_at(meas, y)
        return np.array([cx + rx * f * c, y, cz + rz * f * s]), f
    cx, cz = centre_at(meas, H * 0.7)
    return np.array([cx, H * 0.7, cz]), 0.5


def inside(meas, p, sq=2.0):
    rx, rz = radius_at(meas, p[1]), radius_at(meas, p[1], True)
    if rx < 0.05 or rz < 0.05:
        return 9.0
    cx, cz = centre_at(meas, p[1])
    return (abs(p[0] - cx) / rx) ** sq + (abs(p[2] - cz) / rz) ** sq


def leaf_masks(meas):
    """Per near view (front, side): where the original card shows leaves
    (opaque and as green as its leaves, not its bark), grown a little."""
    if "_leafmask" in meas:
        return meas["_leafmask"]
    out = {}
    for ax, img in meas["views"].items():
        a = img[..., 3] > 0.5
        g = img[..., 1] - np.maximum(img[..., 0], img[..., 2])
        if not a.any():
            return None
        g_leaf, g_lo = np.percentile(g[a], 60), np.percentile(g[a], 5)
        m = a & (g > g_lo + 0.35 * (g_leaf - g_lo))
        for _ in range(3):
            m = m | np.roll(m, 1, 0) | np.roll(m, -1, 0) | np.roll(m, 1, 1) | np.roll(m, -1, 1)
        lo, hi = meas["view_box"][ax]
        out[ax] = (m, lo, hi)
    meas["_leafmask"] = out
    return out


def leafy(meas, p):
    """True where both original near views show leaves at p (model space)."""
    lm = leaf_masks(meas)
    if not lm:
        return True
    for ax, (m, lo, hi) in lm.items():
        ix = int((p[ax] - lo[ax]) * PX)
        iy = int((hi[1] - p[1]) * PX)
        if not (0 <= iy < m.shape[0] and 0 <= ix < m.shape[1]) or not m[iy, ix]:
            return False
    return True


def leaf_cards(meas, leaf, rng, n, size, cb, H, centre, sq=2.0, segs=1, clumps=0, follow=False):
    """Leaf cards in the crown; with clumps > 0 they gather round that many
    centres near the crown surface, so the crown is lumpy like the painted
    original instead of a smooth ball."""
    R = 0.5 * (meas["rx"] + meas["rz"])
    cs = [envelope_point(meas, rng, cb + 0.1 * (H - cb), H * 0.97, f_min=0.5, power=0.5, sq=sq)[0] for _ in range(clumps)]
    for _ in range(n):
        if cs:
            c = cs[rng.integers(0, len(cs))]
            p = c + rng.normal(0, 0.24 * R, 3) * np.array([1, 0.7, 1])
            if p[1] < cb or p[1] > H or inside(meas, p, sq) > 1.0:
                p, _ = envelope_point(meas, rng, cb, H, sq=sq)
            cx, cz = centre_at(meas, p[1])
            rx, rz = radius_at(meas, p[1]), radius_at(meas, p[1], True)
            f = min(1.0, math.hypot((p[0] - cx) / max(rx, 0.05), (p[2] - cz) / max(rz, 0.05)))
        else:
            p, f = envelope_point(meas, rng, cb, H, sq=sq)
        if follow and not leafy(meas, p):
            # keep the original's openness: leaves only where its cards have leaves
            for _ in range(30):
                p, f = envelope_point(meas, rng, cb, H, sq=sq, f_min=0.2)
                if leafy(meas, p):
                    break
            else:
                continue
        out = unit(p - centre + np.array([0, 0.3, 0]))
        nrm = unit(out + rng.normal(0, 0.55, 3))
        va = unit(np.cross(nrm, rand_unit(rng)))
        ua = np.cross(va, nrm)
        sz = size * rng.uniform(0.8, 1.2)
        rel = (p[1] - cb) / max(H - cb, 1e-3)
        col = bright_col(0.45 * f + 0.55 * rel, rng)
        card(leaf, p - va * sz * 0.5, ua, va, sz, sz, tile(col, rng.integers(0, 4)),
             shade_dir(p, centre, nrm, 0.75), bend=0.08 if segs > 1 else 0.0, segs=segs)


def limbs(meas, bark, rng, n, base, top_y, cb, H, tr, twigs=3, sides=7, sq=2.0):
    for i in range(n):
        tgt, _ = envelope_point(meas, rng, cb + 0.25 * (H - cb), H * 0.95, f_min=0.55, power=0.6, sq=sq)
        st_y = rng.uniform(min(cb, top_y) * 0.85, top_y)
        start = base + np.array([0, st_y, 0])
        mid = start + (tgt - start) * 0.5 + np.array([0, 0.15 * (tgt[1] - start[1]), 0]) + rng.normal(0, 0.3, 3)
        s = np.linspace(0, 1, 7)[:, None]
        path = (1 - s) ** 2 * start + 2 * (1 - s) * s * mid + s ** 2 * tgt
        r = tr * 0.55 * (1 - 0.85 * s[:, 0])
        tube(bark, path, r, sides, (0, 0, 1, 1), u_rep=1, v_per_unit=0.35)
        for _ in range(twigs):
            a = rng.uniform(0.35, 0.85)
            j = int(a * 6)
            p0 = path[j]
            t2, _ = envelope_point(meas, rng, max(cb, p0[1] - 1.0), H * 0.98, f_min=0.7, power=0.5, sq=sq)
            s2 = np.linspace(0, 1, 4)[:, None]
            m2 = p0 + (t2 - p0) * 0.5 + rng.normal(0, 0.2, 3)
            path2 = (1 - s2) ** 2 * p0 + 2 * (1 - s2) * s2 * m2 + s2 ** 2 * t2
            tube(bark, path2, r[j] * 0.5 * (1 - 0.8 * s2[:, 0]) + 0.01, max(3, sides - 3), (0, 0, 1, 1), u_rep=1, v_per_unit=0.5)


def build_broadleaf(meas, level, rng, st, sq=2.0):
    H, cb = meas["height"], meas["crown_base"]
    tr = max(meas["trunk_r"], 0.1)
    far = level == "far"
    leaf, bark = Geo(), Geo()
    cx0, cz0 = centre_at(meas, cb + 0.5 * (H - cb))
    trunk_top = cb + 0.3 * (H - cb)
    stems = st.get("stems", 1)
    for s_ in range(stems):
        ys = np.linspace(0, trunk_top * (1.0 if stems == 1 else 1.6), 6 if far else 10)
        path = np.stack([np.full_like(ys, cx0), ys, np.full_like(ys, cz0)], 1) + rng.normal(0, 0.04, (len(ys), 3)) * (ys[:, None] > 0)
        if stems > 1:                                  # a clump of stems splaying from one root (birch)
            th = 2 * math.pi * s_ / stems + rng.normal(0, 0.25)
            lean = np.array([math.cos(th), 0, math.sin(th)]) * meas["rx"] * rng.uniform(0.45, 0.6)
            path = path + lean[None] * (ys / ys[-1])[:, None] ** 1.1
        radii = tr * (1 - 0.35 * ys / ys[-1]) * (1 + 0.6 * np.exp(-ys / 0.4)) / (stems ** 0.6)
        tube(bark, path, radii, 6 if far else 12, (0, 0, 1, 1), u_rep=2, v_per_unit=0.3)
    centre = np.array([cx0, cb + 0.45 * (H - cb), cz0])
    limbs(meas, bark, rng, st["limbs"] - (2 if far else 0), np.array([cx0, 0, cz0]), trunk_top, cb, H, tr,
          twigs=0 if far else 3, sides=5 if far else 7, sq=sq)
    n = int(st["clusters"] * (0.3 if far else 1.0))
    leaf_cards(meas, leaf, rng, n, st["card"] * (1.7 if far else 1.0), cb, H, centre, sq=sq, segs=1 if far else 2,
               clumps=st.get("clumps", 0), follow=st.get("follow", False))
    return {"bark": bark, "leaf": leaf}


def build_bush(meas, level, rng, st, sq=2.0):
    H = meas["height"]
    far = level == "far"
    leaf, bark = Geo(), Geo()
    cx0, cz0 = centre_at(meas, 0.5 * H)
    centre = np.array([cx0, 0.4 * H, cz0])
    for i in range(3 if far else 6):
        tgt, _ = envelope_point(meas, rng, 0.3 * H, H * 0.9, f_min=0.5, sq=sq)
        s = np.linspace(0, 1, 4)[:, None]
        start = np.array([cx0, 0, cz0]) + rng.normal(0, 0.1, 3) * np.array([1, 0, 1])
        path = start + (tgt - start) * s
        tube(bark, path, 0.05 * (1 - 0.7 * s[:, 0]) * max(1.0, H / 2), 4, (0, 0, 1, 1), v_per_unit=0.6)
    n = int(st["clusters"] * (0.35 if far else 1.0))
    leaf_cards(meas, leaf, rng, n, st["card"] * (1.6 if far else 1.0), 0.05 * H, H, centre, sq=sq, segs=1)
    return {"bark": bark, "leaf": leaf}


def build_palm(meas, level, rng, st):
    H, cb = meas["height"], meas["crown_base"]
    far = level == "far"
    leaf, bark = Geo(), Geo()
    tr = max(meas["trunk_r"], 0.08)
    p = meas["profile"]
    # trunk centre line from the trunk rows (below the crown), extended upward
    trows = p[(p[:, 0] < cb) & (p[:, 1] > 0)]
    if len(trows) >= 3 and cb > 0.3 * H:
        cxs = np.polyfit(trows[:, 0], trows[:, 3], 2)
        czs = np.polyfit(trows[:, 0], trows[:, 4], 2)
    else:
        cx0, cz0 = centre_at(meas, H * 0.5)
        cxs, czs = np.array([0, 0, cx0]), np.array([0, 0, cz0])
    head_y = max(cb + 0.55 * (H - cb), 0.5 * H)
    ys = np.linspace(0, head_y, 8 if far else 18)
    yc = max(cb, 0.1)

    def line(c, y):
        return np.polyval(c, np.minimum(y, yc)) + (y > yc) * (y - yc) * np.polyval(np.polyder(c), yc)
    path = np.stack([line(cxs, ys), ys, line(czs, ys)], 1)
    radii = tr * (0.75 + 0.25 * (1 - ys / max(head_y, 1e-3))) * (1 + 0.7 * np.exp(-ys / 0.3))
    tube(bark, path, radii, 6 if far else 14, (0, 0, 1, 1), u_rep=2, v_per_unit=0.25)
    head = path[-1]
    R = max(meas["rx"], meas["rz"]) * 0.98
    nf = st["fronds"] - (12 if far else 0)
    golden = math.pi * (3 - math.sqrt(5))
    segs = 6 if far else 16
    for i in range(nf):
        age = i / max(nf - 1, 1)                       # 0 young (up) .. 1 old (down)
        th = i * golden + rng.normal(0, 0.1)
        elev = math.radians(65 - 120 * age + rng.normal(0, 6))
        Lf = R * rng.uniform(0.95, 1.12) * (0.8 + 0.25 * (1 - abs(age - 0.45)))
        d = np.array([math.cos(th) * math.cos(elev), math.sin(elev), math.sin(th) * math.cos(elev)])
        hd = unit(np.array([d[0], 0, d[2]]))
        s = np.linspace(0, 1, segs + 1)
        droop = 0.4 + 0.35 * age
        spine = head[None] + d[None] * Lf * s[:, None] - np.array([0, 1, 0])[None] * (droop * Lf * s ** 2)[:, None]
        t = unit_rows(np.gradient(spine, axis=0))
        side = unit(np.cross(np.array([0, 1.0, 0]), hd))
        up = unit_rows(np.cross(t, side))
        width = st["frond_w"] * Lf / 4.0 * np.sin(np.pi * np.clip(0.08 + s * 0.95, 0, 1)) ** 0.7
        fold = math.radians(28)
        row = 3 if (age > 0.92 and i % 2) else (2 if age > 0.8 else int(rng.integers(0, 2)))
        v0, v1 = row / 4 + 0.004, (row + 1) / 4 - 0.004
        vm = (v0 + v1) / 2
        for sgn, vb_ in ((1, v0), (-1, v1)):
            edge = spine + (side * sgn * math.cos(fold))[None] * width[:, None] + up * (math.sin(fold) * width)[:, None]
            P = np.concatenate([spine, edge])
            n_ = unit_rows(up + np.array([0, 0.4, 0]))
            N = np.concatenate([n_, n_])
            U = 0.004 + 0.992 * s
            UV = np.concatenate([np.stack([U, np.full_like(U, vm)], 1), np.stack([U, np.full_like(U, vb_)], 1)])
            k = segs + 1
            T = []
            for j in range(segs):
                a, b, c, dd = j, j + 1, k + j + 1, k + j
                T += [(a, b, c), (a, c, dd)]
            T = np.array(T)
            tri = P[T]
            g_n = np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0]).sum(0)
            if np.dot(g_n, up.sum(0)) < 0:               # geometric normal up / outward
                T = T[:, ::-1]
            leaf.add(P, N, UV, T)
    return {"bark": bark, "leaf": leaf}


def synthetic_meas(meas, h, r, cb, c):
    """A rounded crown of height h, radius r, base cb, centred at c (copse trees)."""
    ys = np.linspace(0, h, 40)
    t = np.clip((ys - cb) / max(h - cb, 1e-3), 0, 1)
    rr = np.where(ys < cb, 0.0, r * np.sqrt(np.clip(np.sin(np.pi * (0.15 + 0.85 * t)), 0, 1)))
    prof = np.stack([ys, rr, rr, np.full_like(ys, c[0]), np.full_like(ys, c[2])], 1).astype(np.float32)
    d = dict(meas)
    d.update(height=h, crown_base=cb, trunk_r=max(0.12, r * 0.08), rx=r, rz=r, profile=prof)
    return d


def build_copse(meas, level, rng, st):
    """Several broadleaf trees inside the copse's measured footprint."""
    H = meas["height"]
    out = {"bark": Geo(), "leaf": Geo()}
    lo, hi = meas["bounds"]
    n = 5
    for i in range(n):
        th = 2 * math.pi * i / n + rng.normal(0, 0.3)
        f = 0.55 if i else 0.0
        c = np.array([(lo[0] + hi[0]) / 2 + 0.5 * (hi[0] - lo[0]) * f * math.cos(th), 0,
                      (lo[2] + hi[2]) / 2 + 0.5 * (hi[2] - lo[2]) * f * math.sin(th)])
        h = H * rng.uniform(0.75, 1.0)
        r = 0.22 * (hi[0] - lo[0]) * rng.uniform(0.85, 1.1)
        g = build_broadleaf(synthetic_meas(meas, h, r, h * 0.32, c), level, rng, st)
        for k in out:
            a = g[k].arrays()
            if a is not None:
                out[k].add(*a)
    return out


def build(meas, level, seed=7):
    rng = np.random.default_rng(seed + sum(map(ord, meas["name"])))
    kind = meas["kind"]
    st = dict(STYLE[kind])
    st.update(SPECIES.get(meas["name"], {}))
    if SHAPES and kind != "palm":
        import tree_shapes
        # the far card, except for columns (the cypress far card carries a stray fragment)
        # broadleaf crowns (26 Nov): the near card's envelope at every level, so the levels match
        crown = tree_shapes.crown_kind(meas, st, level)
        m = meas.get("far_meas", meas) if level == "far" and not st.get("column") and not crown else meas
        return tree_shapes.build(m, level, rng, st)
    if level == "far" and FAR_SOLID:
        return build_far_solid(meas.get("far_meas", meas), rng, st)
    if NEAR_CORE and kind != "palm" and st.get("core", True):
        g = build_leafy(meas, level, rng, st, kind)
        g["core"] = leaf_core(meas, np.random.default_rng(11), st)
        return g
    return build_leafy(meas, level, rng, st, kind)


def leaf_core(meas, rng, st):
    """Opaque core inside the leafy tree (the game's mid level, i.e. every
    tree near the camera): the deeper layers the leaf cards' gaps open onto
    are one stable, leaf-coloured surface instead of other cards, trunk and
    ground, so a gap that DLSS jitter opens or closes changes the pixel much
    less (19 Nov, launch 1: the leafy mid-level trees flickered ~1.9x the
    cards at village-high)."""
    core = Geo()
    kind = meas["kind"]
    fm = meas.get("far_meas")
    if kind == "conifer" and not st.get("column"):
        g = build_conifer_solid(meas, rng, st, scale=0.55, trunk=False)
        return g["leaf"]
    if fm is not None and fm.get("card") is not None:
        cell = 0.8 if kind not in ("bush",) else max(0.3, 0.12 * fm["height"])
        card_clumps(fm, core, rng, cell=cell, depth=0.6, rscale=0.7)
        # well inside the leaves: shrink toward the crown centre
        H, cb = fm["height"], fm["crown_base"]
        c = np.array([0.0, cb + 0.55 * (H - cb), 0.0])
        for i in range(len(core.P)):
            core.P[i] = (c + (core.P[i] - c) * 0.75).astype(np.float32)
        return core
    return core


def build_leafy(meas, level, rng, st, kind):
    if kind == "conifer":
        return build_conifer(meas, level, rng, st)
    if kind == "broadleaf":
        return build_broadleaf(meas, level, rng, st)
    if kind == "copse":
        return build_copse(meas, level, rng, st)
    if kind == "palm":
        return build_palm(meas, level, rng, st)
    if kind == "bush":
        return build_bush(meas, level, rng, st)
    if kind == "hedge":
        return build_bush(meas, level, rng, st, sq=5.0)
    raise ValueError(kind)


# ---------------------------------------------------------------- far level: solid crowns

# 19 Nov (assets): the far level (the one card the game draws for every tree
# beyond a short distance, i.e. almost every tree from the high camera) is
# built from closed, opaque crown surfaces instead of alpha-tested leaf cards.
# At that distance every leaf card is under a pixel, so which leaf or gap a
# pixel sees changed with DLSS jitter and path-tracing noise every frame: the
# 3D trees flickered 2-5x more than the flat original cards (round three,
# 18 Nov), and closing the gaps inside the far leaf atlas did not cure it.
# A solid surface gives every pixel one stable hit; leaf colour variation
# (the painted atlas, gaps filled) is baked into its texture, the outline
# stays lumpy from the clumps, and shadows become solid too.
FAR_SOLID = True
NEAR_CORE = True
# 20 Nov (assets): every kind but the palms built by tree_shapes.py: opaque
# sculpted boughs / leaf masses with albedo + normal maps at all levels
# (the solid far crowns read as toys: pale stacked cones, speckled balls).
SHAPES = True
FAR_CLUMPS = {"broadleaf": 18, "copse": 9, "bush": 9, "hedge": 14}


def icosphere(sub=2):
    t = (1 + 5 ** 0.5) / 2
    V = [(-1, t, 0), (1, t, 0), (-1, -t, 0), (1, -t, 0), (0, -1, t), (0, 1, t), (0, -1, -t), (0, 1, -t),
         (t, 0, -1), (t, 0, 1), (-t, 0, -1), (-t, 0, 1)]
    F = [(0, 11, 5), (0, 5, 1), (0, 1, 7), (0, 7, 10), (0, 10, 11), (1, 5, 9), (5, 11, 4), (11, 10, 2), (10, 7, 6),
         (7, 1, 8), (3, 9, 4), (3, 4, 2), (3, 2, 6), (3, 6, 8), (3, 8, 9), (4, 9, 5), (2, 4, 11), (6, 2, 10),
         (8, 6, 7), (9, 8, 1)]
    V = [np.array(v, float) / np.linalg.norm(v) for v in V]
    for _ in range(sub):
        cache, F2 = {}, []

        def mid(a, b):
            k = (min(a, b), max(a, b))
            if k not in cache:
                m = V[a] + V[b]
                V.append(m / np.linalg.norm(m))
                cache[k] = len(V) - 1
            return cache[k]
        for a, b, c in F:
            ab, bc, ca = mid(a, b), mid(b, c), mid(c, a)
            F2 += [(a, ab, ca), (b, bc, ab), (c, ca, bc), (ab, bc, ca)]
        F = F2
    V = np.array(V)
    F = np.array(F)
    tri = V[F]
    flip = np.einsum("ij,ij->i", np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0]), tri.mean(1)) < 0
    F[flip] = F[flip][:, ::-1]
    return V, F


_ICO = {}


def clump(leaf, meas, rng, c, r, centre, col, stretch=(1.0, 1.0, 1.0), sq=2.0, sub=2, bump=0.14):
    """One closed, lumpy leaf clump (an icosphere with low-frequency radial
    bumps) kept inside the measured crown, uv from a planar projection onto
    one atlas tile chosen by brightness."""
    if sub not in _ICO:
        _ICO[sub] = icosphere(sub)
    V, F = _ICO[sub]
    k = rng.normal(0, 1, (3, 3))
    ph = rng.uniform(0, 2 * np.pi, 3)
    b = sum(np.sin(V @ k[i] * 2.2 + ph[i]) for i in range(3)) / 3
    P = c + V * r * np.asarray(stretch) * (1 + bump * b)[:, None]
    # keep the clump inside the crown outline (horizontal squeeze toward the axis)
    for i in range(len(P)):
        q = inside(meas, P[i], sq)
        if 1.0 < q < 9.0:
            cx, cz = centre_at(meas, P[i][1])
            s = q ** (-1 / sq)
            P[i][0] = cx + (P[i][0] - cx) * s
            P[i][2] = cz + (P[i][2] - cz) * s
    P[:, 1] = np.clip(P[:, 1], 0.0, meas["height"])
    out = unit(c - centre + np.array([0, 0.2, 0]))
    nrm = unit_rows(0.5 * V + 0.5 * unit_rows(P - centre) + np.array([0, 0.15, 0]))
    ua = unit(np.cross(out, np.array([0.0, 1.0, 0.0]) if abs(out[1]) < 0.9 else np.array([1.0, 0, 0])))
    va = np.cross(out, ua)
    rect = tile(col, rng.integers(0, 4))
    d = (P - c) / (2.2 * r * max(stretch))
    U = rect[0] + (rect[2] - rect[0]) * np.clip(0.5 + d @ ua, 0, 1)
    Vv = rect[1] + (rect[3] - rect[1]) * np.clip(0.5 - d @ va, 0, 1)
    leaf.add(P, nrm, np.stack([U, Vv], 1), F)


def solid_crown(meas, leaf, rng, n, cb, H, sq=2.0, stretch=(1.0, 1.0, 1.0), open_=0.0):
    """n clumps near the crown surface plus a core, so nothing is seen through.
    open_ > 0 makes the core smaller (open crowns: birch, olive)."""
    R = 0.5 * (meas["rx"] + meas["rz"])
    cx0, cz0 = centre_at(meas, cb + 0.5 * (H - cb))
    centre = np.array([cx0, cb + 0.5 * (H - cb), cz0])
    hy = 0.5 * (H - cb)
    clump(leaf, meas, rng, centre, 1.0, centre, 0,
          stretch=(0.62 * meas["rx"] * (1 - open_), 0.62 * hy, 0.62 * meas["rz"] * (1 - open_)), sq=sq, bump=0.08)
    rc = R * (0.95 / max(n, 1)) ** (1 / 3) * 1.35
    for i in range(n):
        p, f = envelope_point(meas, rng, cb + 0.12 * (H - cb), H * 0.94, f_min=0.4, power=0.5, sq=sq)
        rel = (p[1] - cb) / max(H - cb, 1e-3)
        rr = rc * rng.uniform(0.8, 1.15) * (0.75 + 0.35 * min(1.0, radius_at(meas, p[1]) / max(R, 1e-3)))
        col = bright_col(0.35 * f + 0.65 * rel, rng)
        clump(leaf, meas, rng, p, rr, centre, col, stretch=stretch, sq=sq)


def card_clumps(meas, leaf, rng, cell=0.8, depth=0.85, stretch=(1.15, 0.9, 1.15), max_k=2, sub=1, rscale=1.0):
    """Solid crown that reproduces the far card's own outline and openness:
    the card's alpha is cut into cells of 'cell' model units; every leafy
    cell (opaque, not bark coloured) gets one or two closed clumps at its
    place on the card, at random depth inside the crown's round plan (the
    game turns this level to face the camera, as it did the card). Empty and
    bark cells stay open, so gaps and stems show as on the card, but each
    gap is several pixels wide at the high camera instead of sub-pixel."""
    img, lo, hi, hax, dax = meas["card"]
    a = img[..., 3] > 0.5
    rgb = img[..., :3]
    c = int(round(cell * PX))
    H_, W_ = a.shape
    centre_h = 0.5 * (lo[hax] + hi[hax])
    centre_d = 0.5 * (lo[dax] + hi[dax])
    H = meas["height"]
    cb = meas["crown_base"]
    ccol = np.array([0.0, 0.0, 0.0])
    cx_ = np.array([centre_h, cb + 0.5 * (H - cb), centre_d])
    # bark cells: greenness (g - max(r, b), relative to the card's own leaves)
    # well below the leaves', in the lower part of the crown or under it
    cells = []
    for y0 in range(0, H_, c):
        for x0 in range(0, W_, c):
            m = a[y0:y0 + c, x0:x0 + c]
            if m.mean() < 0.6:
                continue
            px = rgb[y0:y0 + c, x0:x0 + c][m]
            cells.append((y0, x0, float(np.mean(px[:, 1] - np.maximum(px[:, 0], px[:, 2]))), float(px.mean())))
    if not cells:
        return
    gs = np.array([g for _, _, g, _ in cells])
    g_leaf, g_lo = np.percentile(gs, 60), np.percentile(gs, 5)
    for y0, x0, gcell, lum_ in cells:
            m = a[y0:y0 + c, x0:x0 + c]
            ycell = hi[1] - (y0 + 0.5 * c) / PX
            low = ycell < cb + 0.45 * (H - cb)
            if ycell < cb or (low and gcell < g_lo + 0.35 * (g_leaf - g_lo)):
                continue                                    # bark: left open, the stems show
            yy, xx = np.nonzero(m)
            hpos = lo[hax] + (x0 + xx.mean() + 0.5) / PX
            ypos = hi[1] - (y0 + yy.mean() + 0.5) / PX
            if ypos < 0.3:
                continue
            # depth extent: the crown is taken as round in plan, radius = the card's half width at this height
            row = a[min(max(int(y0 + yy.mean()), 0), H_ - 1)]
            xs = np.nonzero(row)[0]
            half = 0.5 * (xs.max() - xs.min() + 1) / PX if len(xs) else cell
            rowc = lo[hax] + 0.5 * (xs.max() + xs.min() + 1) / PX if len(xs) else centre_h
            dz = math.sqrt(max(half * half - (hpos - rowc) ** 2, 0.0)) * depth
            k = int(np.clip(round(dz / cell), 1, max_k))
            for j in range(k):
                d = centre_d + (rng.uniform(-1, 1) * dz if k > 1 or dz > cell else rng.uniform(-0.3, 0.3) * cell)
                p = np.zeros(3)
                p[hax], p[1], p[dax] = hpos + rng.normal(0, 0.12 * cell), ypos + rng.normal(0, 0.12 * cell), d
                rel = (ypos - cb) / max(H - cb, 1e-3)
                out = (abs(d - centre_d) / max(dz, 1e-3)) if dz > 0 else 0.5
                col = bright_col(0.55 * rel + 0.25 * out + 0.1, rng)
                # 0.62 -> 0.52 (19 Nov, launch 7, Land 5: the olives and oaks read as
                # closed round balls against the open originals)
                r = 0.52 * cell * rng.uniform(0.9, 1.25) * rscale
                clump_free(leaf, rng, p, r, cx_, col, stretch, sub)


def clump_free(leaf, rng, c, r, centre, col, stretch, sub):
    """A closed, slightly bumpy leaf clump (no outline clamp)."""
    if sub not in _ICO:
        _ICO[sub] = icosphere(sub)
    V, F = _ICO[sub]
    k = rng.normal(0, 1, (2, 3))
    ph = rng.uniform(0, 2 * np.pi, 2)
    b = sum(np.sin(V @ k[i] * 2.0 + ph[i]) for i in range(2)) / 2
    P = c + V * r * np.asarray(stretch) * (1 + 0.2 * b)[:, None]
    nrm = unit_rows(0.15 * V + 0.85 * unit(c - centre) + np.array([0, 0.3, 0]))   # one smooth crown, not a bunch of balls
    out = unit(c - centre + np.array([0, 0.3, 0]))
    ua = unit(np.cross(out, np.array([0.0, 1.0, 0.0])) if abs(out[1]) < 0.95 else np.array([1.0, 0, 0]))
    va = np.cross(out, ua)
    rect = tile(col, rng.integers(0, 4))
    # a quarter of the tile per clump: leaves about the size of the card's
    q0, q1 = rng.uniform(0, 0.5, 2)
    d = (P - c) / (2.4 * r * max(stretch))
    U = rect[0] + (rect[2] - rect[0]) * (q0 + 0.5 * np.clip(0.5 + d @ ua, 0, 1))
    Vv = rect[1] + (rect[3] - rect[1]) * (q1 + 0.5 * np.clip(0.5 - d @ va, 0, 1))
    leaf.add(P, nrm, np.stack([U, Vv], 1), F)


def build_far_solid(meas, rng, st):
    kind = meas["kind"]
    H, cb = meas["height"], meas["crown_base"]
    leaf, bark = Geo(), Geo()
    if kind == "palm":
        return build_palm(meas, "far", rng, st)        # fronds as solid blades (opaque material)
    if kind == "conifer" and not st.get("column"):
        return build_conifer_solid(meas, rng, st)
    if kind == "copse":
        out = {"bark": Geo(), "leaf": Geo()}
        lo, hi = meas["bounds"]
        for i in range(5):
            th = 2 * math.pi * i / 5 + rng.normal(0, 0.3)
            f = 0.55 if i else 0.0
            c = np.array([(lo[0] + hi[0]) / 2 + 0.5 * (hi[0] - lo[0]) * f * math.cos(th), 0,
                          (lo[2] + hi[2]) / 2 + 0.5 * (hi[2] - lo[2]) * f * math.sin(th)])
            h = H * rng.uniform(0.75, 1.0)
            r = 0.22 * (hi[0] - lo[0]) * rng.uniform(0.85, 1.1)
            m2 = synthetic_meas(meas, h, r, h * 0.32, c)
            m2["kind"] = "broadleaf"
            g = build_far_solid(m2, rng, dict(st, far_clumps=FAR_CLUMPS["copse"]))
            for k in out:
                a = g[k].arrays()
                if a is not None:
                    out[k].add(*a)
        return out
    tr = max(meas["trunk_r"], 0.1)
    cx0, cz0 = centre_at(meas, cb + 0.5 * (H - cb))
    if kind == "broadleaf" or st.get("column"):
        top = cb + 0.35 * (H - cb)
        stems = st.get("stems", 1)
        for s_ in range(stems):
            if stems == 1:
                lean = np.zeros(3)
            else:
                th = 2 * math.pi * s_ / stems + rng.normal(0, 0.2)
                lean = np.array([math.cos(th), 0, math.sin(th)]) * meas["rx"] * 0.3
            ys = np.linspace(0, top, 5)
            path = np.stack([np.full_like(ys, cx0), ys, np.full_like(ys, cz0)], 1) + lean[None] * (ys / top)[:, None] ** 1.3
            rad = tr * (1 - 0.4 * ys / top) * (1 + 0.5 * np.exp(-ys / 0.4)) / math.sqrt(stems)
            tube(bark, path, rad, 6, (0, 0, 1, 1), u_rep=2, v_per_unit=0.3)
    if meas.get("card") is not None:
        if st.get("column"):
            card_clumps(meas, leaf, rng, cell=0.6, stretch=(1.0, 1.3, 1.0))
        elif kind == "bush":
            card_clumps(meas, leaf, rng, cell=max(0.3, 0.12 * H), stretch=(1.1, 0.95, 1.1))
        else:
            card_clumps(meas, leaf, rng)
        return {"bark": bark, "leaf": leaf}
    sq = 5.0 if kind == "hedge" else 2.0
    n = st.get("far_clumps", FAR_CLUMPS.get(kind, 16))
    stretch = (0.8, 1.5, 0.8) if st.get("column") else (1.0, 1.0, 1.0)
    base = 0.05 * H if kind in ("bush", "hedge") else cb
    solid_crown(meas, leaf, rng, n, base, H, sq=sq, stretch=stretch, open_=st.get("open", 0.0))
    return {"bark": bark, "leaf": leaf}


def build_conifer_solid(meas, rng, st, scale=1.0, trunk=True):
    """Tiered conifer as stacked closed skirts: each tier a drooping cone whose
    rim is cut into points (the sprays); the dark band below each tier stays."""
    H, cb, tr = meas["height"], meas["crown_base"], max(meas["trunk_r"], 0.08)
    leaf, bark = Geo(), Geo()
    cx0, cz0 = centre_at(meas, cb + 0.3 * (H - cb))
    ys = np.linspace(0, H * 0.9, 6)
    path = np.stack([np.full_like(ys, cx0), ys, np.full_like(ys, cz0)], 1)
    if trunk:
        tube(bark, path, tr * (1 - 0.85 * ys / H) * (1 + 0.5 * np.exp(-ys / 0.35)), 6, (0, 0, 1, 1), u_rep=2, v_per_unit=0.3)
    n_t = int(np.clip(round((H - cb) / (st["tier"] * 1.6)), 5, 10))
    tiers = cb + (H * 0.97 - cb) * (np.linspace(0, 1, n_t + 1) ** 1.05)
    pts = 16
    W = pts * 2 + 1
    rings = 4
    for k in range(n_t):
        y0, y1 = tiers[k], tiers[k + 1]
        rel = k / max(n_t - 1, 1)
        top_y = y1 + 0.35 * (y1 - y0)
        bot_y = y0 - 0.15 * (y1 - y0)
        yr = y0 + 0.2 * (y1 - y0)
        rx, rz = radius_at(meas, yr), radius_at(meas, yr, True)
        R = max(rx, rz) * 1.05 * scale
        if R < 0.15:
            continue
        r_top = 0.12 * R
        P, N, UV = [], [], []
        ph = rng.uniform(0, 2 * math.pi)
        spikes = [1.0 if j % 2 == 0 else 0.8 + rng.uniform(-0.05, 0.05) for j in range(W)]
        spikes[-1] = spikes[0]
        row = int(k % 4)
        for i in range(rings + 1):
            t = i / rings                                  # 0 top .. 1 rim
            for j in range(W):
                a = ph + 2 * math.pi * j / (W - 1)
                sp = spikes[j]
                rr = r_top + (R * (1 - t * t * (1 - sp)) - r_top) * t
                y = top_y + (bot_y - top_y) * (t ** 1.3) - (0.08 * R * t * t if j % 2 == 0 else 0.0)
                P.append((cx0 + rr * math.cos(a), y, cz0 + rr * math.sin(a)))
                # mostly outward (19 Nov, launch 2: with the normals tipped up the
                # skirts caught the whole sky and read mint-pale from above)
                N.append(unit(np.array([math.cos(a), 0.45 - 0.2 * t, math.sin(a)])))
                col = int(np.clip(round(0.5 + 1.5 * t + 0.8 * rel), 0, 3))
                u = (col + 0.1 + 0.8 * ((j % 4) / 4 + 0.125)) / 4
                UV.append((u, (row + 0.05 + 0.9 * t) / 4))
        P = np.array(P)
        T = []
        for i in range(rings):
            for j in range(W - 1):
                a, b_, c, d = i * W + j, i * W + j + 1, (i + 1) * W + j + 1, (i + 1) * W + j
                T += [(a, b_, c), (a, c, d)]
        T = np.array(T)
        tri = P[T]
        gn = np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0])
        outward = tri.mean(1) - np.array([cx0, 0, cz0])
        outward[:, 1] = 0.5 * np.abs(outward).max(1)
        if np.einsum("ij,ij->i", gn, outward).sum() < 0:
            T = T[:, ::-1]
        leaf.add(P, np.array(N), np.array(UV), T)
    return {"bark": bark, "leaf": leaf}


def far_solid_texture(atlas):
    """Texture of the solid far crowns: the painted leaf atlas with its gaps
    closed and filled (far_atlas), fully opaque, full size."""
    out = far_atlas(atlas, r=6, half=False).copy()
    out[..., 3] = 1.0
    return out


# ---------------------------------------------------------------- textures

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


def pal_pick(pal, q, gain):
    """Linear palette colour at continuous index q (0 dark .. len-1 light)."""
    q = float(np.clip(q, 0, len(pal) - 1))
    i = min(int(q), len(pal) - 2)
    return (pal[i] * (1 - (q - i)) + pal[i + 1] * (q - i)) * gain


def paint_needles(cv, x0, y0, S, pal, col, rng, gain):
    """A conifer spray growing upward in a tile of size S at (x0, y0)."""
    base = np.array([x0 + S * 0.5, y0 + S * 0.98])
    tip = np.array([x0 + S * 0.5 + rng.normal(0, S * 0.04), y0 + S * 0.04])
    twigs = [(base, tip, 1.0)]
    for i in range(11):
        t = 0.08 + 0.8 * i / 10
        p = base + (tip - base) * t
        side = 1 if i % 2 else -1
        ang = math.radians(-90 + side * rng.uniform(48, 64))
        L = S * 0.5 * (1 - 0.55 * t) * rng.uniform(0.85, 1.1)
        twigs.append((p, p + L * np.array([math.cos(ang), math.sin(ang)]), 0.6))
    for a, b, wt in twigs:
        cv.line(a, b, S * 0.02 * wt, S * 0.008, pal_pick(pal, 0.4, gain * 0.7))
    for a, b, wt in twigs:
        d = b - a
        L = np.linalg.norm(d)
        u = d / L
        n = np.array([-u[1], u[0]])
        for t in np.arange(0.03, 1.0, 2.6 / S * 2.2):
            p = a + d * t
            for side in (-1, 1):
                ln = S * 0.095 * wt ** 0.3 * (1 - 0.4 * t) * rng.uniform(0.8, 1.2)
                dirv = u * 0.55 + n * side * 0.83
                q = 0.55 * col + 1.6 * t + rng.normal(0, 0.45)
                cv.line(p, p + dirv * ln, S * 0.022, S * 0.009, pal_pick(pal, q, gain))


def paint_cluster(cv, x0, y0, S, pal, col, rng, gain, n_leaves=26, leaf_len=0.22, leaf_w=0.1):
    """A cluster of leaves on a few twigs, growing upward in the tile."""
    base = np.array([x0 + S * 0.5, y0 + S * 0.97])
    ends = []
    for i in range(4):
        ang = math.radians(-90 + rng.uniform(-38, 38))
        L = S * rng.uniform(0.45, 0.75)
        e = base + L * np.array([math.cos(ang), math.sin(ang)])
        ends.append(e)
        cv.line(base, e, S * 0.018, S * 0.006, pal_pick(pal, 0.2, gain * 0.6) * np.array([1.3, 1.0, 0.8]))
    for k in range(n_leaves):
        e = ends[k % len(ends)]
        t = rng.uniform(0.25, 1.0)
        p = base + (e - base) * t
        ang = math.atan2(*(e - base)[::-1]) + rng.choice([-1, 1]) * rng.uniform(0.3, 1.2)
        q = 0.6 * col + 1.2 * t + rng.normal(0, 0.55)
        c = pal_pick(pal, q, gain)
        L = S * leaf_len * rng.uniform(0.75, 1.15)
        # keep inside the tile
        tipp = p + L * np.array([math.cos(ang), math.sin(ang)])
        if not (x0 + 2 < tipp[0] < x0 + S - 2 and y0 + 2 < tipp[1] < y0 + S - 2):
            continue
        cv.leaf(p, ang, L, S * leaf_w * rng.uniform(0.8, 1.2), c, rib=c * 0.7)


def paint_frond(cv, row, W, pal, rng, gain, kind):
    """Palm frond strip in atlas row 'row' (height W/4): rachis along x at the
    row centre, leaflets to both edges, angled toward the tip (x = W)."""
    h = W / 4
    yc = row * h + h / 2
    # rows 2 and 3 were yellowed and dead brown fronds; the original palms are
    # green throughout and the brown rows glowed orange-red in game (18 Nov,
    # TwoGods African village), so they are now a light and a dark green
    base_col = {0: pal_pick(pal, 2.2, gain), 1: pal_pick(pal, 2.8, gain),
                2: pal_pick(pal, 3.5, gain), 3: pal_pick(pal, 1.2, gain)}[kind]
    cv.line((2, yc), (W - 4, yc), h * 0.05, h * 0.015, base_col * np.array([1.1, 0.95, 0.7]))
    x = 6.0
    while x < W - 10:
        t = x / W
        L = (h / 2 - 4) * math.sin(math.pi * (0.06 + 0.94 * t)) ** 0.55 * rng.uniform(0.85, 1.05)
        for side in (-1, 1):
            q = rng.normal(0, 0.12)
            c = base_col * (0.8 + 0.4 * rng.uniform()) * (1 + q)
            a = np.array([x, yc])
            tip = np.array([x + L * 0.75, yc + side * L])
            if kind == 3:
                tip = tip + rng.normal(0, 3, 2)
            cv.line(a, tip, h * 0.045, h * 0.01, c)
        x += h * 0.07


def mips_coverage(rgba):
    """Mip chain of a cut-out RGBA image: colour averaged over opaque texels,
    alpha rescaled per level so the area passing 0.5 matches level 0."""
    cov0 = (rgba[..., 3] > 0.5).mean()
    out = [rgba]
    a = rgba
    while a.shape[0] > 4:
        h, w = a.shape[0] // 2, a.shape[1] // 2
        al = a[..., 3].reshape(h, 2, w, 2)
        c = a[..., :3].reshape(h, 2, w, 2, 3).mean((1, 3))
        am = al.mean((1, 3))
        lo, hi = 0.25, 8.0
        for _ in range(16):
            s = (lo + hi) / 2
            if (np.clip(am * s, 0, 1) > 0.5).mean() < cov0:
                lo = s
            else:
                hi = s
        am = np.clip(am * hi, 0, 1)
        a = np.concatenate([c, am[..., None]], -1)
        out.append(a)
    return out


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


def dilate(img, steps=24):
    """Spread the opaque colour into the transparent texels. With black there
    (as BC1 punch-through stores it) texture filtering darkened every needle
    and leaf edge: in game the first conifers came out near black (17 Nov)."""
    a = (img[..., 3] > 0.5).astype(np.float32)
    c = img[..., :3] * a[..., None]
    w = a.copy()
    known = a > 0
    for _ in range(steps):
        cs = sum(np.roll(np.roll(c, dy, 0), dx, 1) for dy in (-1, 0, 1) for dx in (-1, 0, 1))
        ws = sum(np.roll(np.roll(w, dy, 0), dx, 1) for dy in (-1, 0, 1) for dx in (-1, 0, 1))
        new = (~known) & (ws > 0)
        c[new] = cs[new] / ws[new][:, None]
        w[new] = 1.0
        known |= new
    if (~known).any():
        c[~known] = (img[..., :3][a > 0].mean(0) if a.any() else 0.2)
    out = img.copy()
    out[..., :3] = c
    return out


def far_atlas(atlas, r=4, half=True):
    """Leaf atlas for the far level (18 Nov): at the game's high camera each
    leaf is under a pixel, and the alpha-tested gaps between leaves flickered
    under the denoiser (frame-to-frame change on tree pixels 2-5x the
    original cards' on Lands 3, 5 and TwoGods). The gaps inside each painted
    clump are closed (dilate r, erode r - 1), so the far tree is made of
    solid clumps with leafy outlines; colour as painted; half size."""
    a = atlas[..., 3] > 0.5
    def grow(m, n, op):
        for _ in range(n):
            m = op.reduce([np.roll(np.roll(m, dy, 0), dx, 1) for dy in (-1, 0, 1) for dx in (-1, 0, 1)])
        return m
    closed = grow(grow(a, r, np.logical_or), r - 1, np.logical_and)
    out = atlas.copy()
    out[..., 3] = np.where(closed, 1.0, 0.0)
    out = dilate(out)
    if not half:
        return out
    h, w = out.shape[0] // 2, out.shape[1] // 2      # half size: ample at the far level, a quarter of the bytes
    return out[:h * 2, :w * 2].reshape(h, 2, w, 2, 4).mean((1, 3))
