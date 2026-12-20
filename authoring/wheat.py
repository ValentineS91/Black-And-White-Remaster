"""Generate dense crop geometry and painted wheat using a supplied colour sample."""
import math, os
import wheat_shapes as TS
import bcn
import numpy as np

ROW = 0.2

HALF = 4.5

SEG = 0.05

def palette(sample):
    """Golden wheat colours (linear), dark to light: stalk shades from the
    original art's stalk strip, ear shades from its golden field top."""
    t = np.asarray(sample, dtype=np.float32) / 255
    def q(region, fs):
        lin = TS.T.srgb_to_lin(region[..., :3].reshape(-1, 3))
        o = np.argsort(lin @ np.array([0.2126, 0.7152, 0.0722]))
        return [lin[o[int(len(o) * f)]] for f in fs]
    return np.array(q(t[8:26, 0:120], (0.3, 0.7)) + q(t[30:120, 0:95], (0.3, 0.6, 0.9)))

U_EAR = (0.0, 0.5)          # around the ear (one full turn), v along it

U_AWN = (0.5, 0.625)        # the awn tip

U_STALK = (0.625, 0.8125)   # around the stalk, v base -> ear

U_LEAF = (0.8125, 1.0)      # across the blade, v base -> tip

EAR_GAIN = np.array([1.92, 2.30, 1.87])   # albedo scale of the plant. Blender, same light: 1.0 gave the field 0.82x the a23

def _hash(i, j, s=0):
    return (np.sin(i * 12.9898 + j * 78.233 + s * 37.719) * 43758.5453) % 1.0

def paint_atlas(sample, W=2048, H=2048):
    """One atlas for stalk, ear, awns and leaves: linear albedo, height (for the
    normal map) and roughness. Colours from the original art's golden field top
    (its mean) and stalk strip, so the ripe crop keeps the game's gold."""
    t = np.asarray(sample, dtype=np.float32) / 255
    gold = TS.T.srgb_to_lin(t[30:120, 0:95, :3].reshape(-1, 3)).mean(0)
    pal = palette(sample)
    straw = pal[1] * 0.5 + gold * 0.6
    rng = np.random.default_rng(23)
    rgb = np.zeros((H, W, 3), np.float32)
    hgt = np.zeros((H, W), np.float32)
    rough = np.zeros((H, W), np.float32)
    v = (np.arange(H) + 0.5)[:, None] / H

    def cols(u0, u1):
        a, b = int(u0 * W), int(u1 * W)
        return slice(a, b), ((np.arange(b - a) + 0.5) / (b - a))[None, :]

    # ear: two rows of spikelets (one per flat face, alternating up the rachis),
    # each a plump grain pair; creases between them darker
    sl, a = cols(*U_EAR)
    n_rows = 11
    bb = v * n_rows
    i = np.floor(bb)
    fb = bb - i - 0.5
    off = (i % 2) * 0.125
    aa = (a - off) % 1.0 * 4
    j = np.floor(aa)
    fa = aa - j - 0.5
    r2 = (fa / 0.47) ** 2 + (fb / 0.52) ** 2
    dome = np.sqrt(np.clip(1 - r2, 0, 1))
    # the grain pair: a groove down the middle of each spikelet
    groove = 1 - 0.35 * np.exp(-(fa / 0.08) ** 2) * (dome > 0)
    h = dome * groove
    var = 0.85 + 0.3 * _hash(i, j)
    tipfade = np.clip((1 - v) / 0.25, 0.55, 1) * np.clip(v / 0.12, 0.7, 1)
    lit = (0.55 + 0.6 * h) * var * tipfade
    col = gold[None, None] * lit[..., None]
    col = col * np.array([1.0, 1.0, 0.85])[None, None]                     # grain bellies a touch warmer
    rgb[:, sl] = col
    hgt[:, sl] = h * 0.9
    rough[:, sl] = 0.72 + 0.12 * (1 - h)

    # awns: fine pale streaks along v, lighter toward the tips
    sl, a = cols(*U_AWN)
    w = sl.stop - sl.start
    streak = rng.uniform(0.75, 1.15, w)[None, :] * (0.85 + 0.15 * np.sin(a * 2 * math.pi * 9))
    col = (gold * 0.85 + np.array([0.08, 0.07, 0.03]))[None, None] * streak[..., None] * (0.9 + 0.25 * v)[..., None]
    rgb[:, sl] = col
    hgt[:, sl] = streak * 0.3
    rough[:, sl] = 0.65

    # stalk: straw with fine fibres, two dark nodes, the foot grey-brown
    sl, a = cols(*U_STALK)
    w = sl.stop - sl.start
    fib = rng.normal(0, 1, w)
    fib = np.convolve(fib, np.ones(5) / 5, "same")[None, :] * 0.06
    node = np.exp(-((v - 0.34) / 0.012) ** 2) + np.exp(-((v - 0.62) / 0.012) ** 2)
    foot = np.clip(1 - v / 0.2, 0, 1)
    col = straw[None, None] * (1.0 + fib)[..., None] * (1 - 0.35 * node)[..., None]
    col = col * (1 - foot[..., None]) + (straw * np.array([0.55, 0.5, 0.45]))[None, None] * foot[..., None]
    shade = 0.8 + 0.2 * np.sin(a * 2 * math.pi)                           # rounder look on 3 flat sides
    rgb[:, sl] = col * shade[..., None]
    hgt[:, sl] = fib * 2 + node * 0.4
    rough[:, sl] = 0.5 + 0.2 * foot

    # leaf: dry blade, tan-gold, a paler midrib, fine veins, darker curled edges
    sl, a = cols(*U_LEAF)
    acr = np.abs(a - 0.5) * 2
    vein = 0.5 + 0.5 * np.sin(a * 2 * math.pi * 7)
    rib = np.exp(-(acr / 0.1) ** 2)
    col = (straw * np.array([0.9, 0.85, 0.7]))[None, None] * (0.78 + 0.12 * vein + 0.2 * rib - 0.3 * acr ** 3)[..., None]
    col = col * (0.9 + 0.15 * v)[..., None]
    rgb[:, sl] = col
    hgt[:, sl] = 0.3 * vein + 0.5 * rib - 0.4 * acr ** 2 + 0 * v
    rough[:, sl] = 0.8
    rgb = np.clip(rgb * EAR_GAIN, 0, 0.92)
    return rgb, TS.height_to_normal(hgt, 6.0), rough

TILE = 3.0          # canopy texture repeat, units

def paint_canopy(sample, W=2048):
    """Tileable top-down view of a ripe crop: ~420 ears per square unit, each an
    elongated grain head with awns, in four layers from shaded (low) to sunlit
    (high), over dark stalk gaps. Colours from the original art's golden field
    top. Returns (linear rgb, height)."""
    t = np.asarray(sample, dtype=np.float32) / 255
    top = TS.T.srgb_to_lin(t[30:120, 0:95, :3].reshape(-1, 3))
    gold = top.mean(0)                                  # the original field's mean colour (linear)
    rng = np.random.default_rng(17)
    cv = TS.HCanvas(W, W)
    cv.c[:] = gold * np.array([0.13, 0.10, 0.06])       # deep stalk gaps
    cv.a[:] = 1
    px = W / TILE                                       # pixels per unit
    n_ears = int(1000 * TILE * TILE)
    for layer in range(4):
        for _ in range(n_ears // 4):
            x, y = rng.uniform(0, W, 2)
            ang = rng.uniform(0, 2 * math.pi)
            tilt = rng.uniform(0.35, 1.0)                # ears lean: projected length
            L = px * 0.085 * tilt
            shade = 0.55 + 0.17 * layer + rng.normal(0, 0.06)
            hue = np.array([1.0, 1.0 + rng.normal(0, 0.06), 1.0 + rng.normal(0, 0.25)])
            col = np.clip(gold * shade * hue, 0, 1)
            if rng.random() < 0.06:
                col = col * np.array([0.85, 0.95, 0.6])  # a few late, greener heads
            d = np.array([math.cos(ang), math.sin(ang)])
            base = np.array([x, y])
            hb = 0.3 + 0.2 * layer
            # the head: pairs of grains along the axis, lit side lighter
            for k in range(7):
                c = base + d * L * (k / 6.5)
                for sg in (-1, 1):
                    cv.leaf_h(c, ang + sg * 0.45, px * 0.022 * (1.1 - 0.4 * k / 6), px * 0.011,
                              np.clip(col * (1.0 + 0.12 * sg) * (0.9 + 0.1 * (1 - k / 6)), 0, 1), hb + 0.04 * (1 - k / 6), k=3)
            tip = base + d * L
            for k in range(3):                          # awns
                aa = ang + rng.normal(0, 0.3)
                cv.stroke(base + d * L * (0.4 + 0.25 * k), tip + np.array([math.cos(aa), math.sin(aa)]) * px * 0.05 * tilt,
                          0.9, 0.3, np.clip(col * 1.2, 0, 1), hb + 0.05)
    img = cv.result()
    rgb = img[..., :3]
    # same mean colour as the original's field top (the gaps darken the painting;
    # the path tracer's own shading between the heads adds depth on top)
    rgb = rgb * (gold / np.maximum(rgb.reshape(-1, 3).mean(0), 1e-4))
    # a4: the canopy at the art's mean measured (215, 202, 89) in game against the
    # original's (207, 196, 60) (sat 0.60 vs 0.72): a little deeper and more saturated,
    # with swaths of lighter and darker crop across the tile
    lum = rgb @ np.array([0.2126, 0.7152, 0.0722], np.float32)
    rgb = lum[..., None] + (rgb - lum[..., None]) * 1.12
    yy, xx = np.mgrid[0:W, 0:W] / W * 2 * math.pi
    macro = (1 + 0.13 * np.sin(xx + 0.7) * np.cos(yy * 2 + 1.3) + 0.08 * np.sin(2 * xx + 3 * yy + 0.4)
             + 0.06 * np.cos(3 * xx - yy))
    rgb = rgb * macro[..., None] * 0.93
    return np.clip(rgb, 0, 1), cv.h

def _noise(rng, x, z, scale, octaves=3):
    out = np.zeros_like(x)
    for o in range(octaves):
        f = (2 ** o) / scale
        ph = rng.uniform(0, 2 * math.pi, 4)
        out = out + (np.sin(x * f * 1.7 + ph[0]) * np.sin(z * f * 1.3 + ph[1]) +
                     np.sin((x + z) * f * 0.9 + ph[2]) * 0.6) / (2 ** o)
    return out / 2.2

def _norm(v):
    return v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-9)

def _frame(tg, ref):
    """Side vectors a, b perpendicular to the tangents tg (..., 3)."""
    a = _norm(np.cross(tg, ref))
    return a, np.cross(tg, a)

def _tube(C, R, sides, u_rng, v_rng, ref, flat=1.0, base=0):
    """Rings along centrelines C (N, K, 3) with radii R (N, K): an open tube of
    `sides` sides (a seam column duplicated for the UVs), cross-section
    squashed to `flat` along the second side vector. Returns P, N, UV, T."""
    n, k = C.shape[:2]
    tg = _norm(np.gradient(C, axis=1))
    a, b = _frame(tg, ref[:, None, :])
    ph = np.linspace(0, 2 * math.pi, sides + 1)
    cs, sn = np.cos(ph), np.sin(ph)
    off = (a[:, :, None] * cs[None, None, :, None] + b[:, :, None] * sn[None, None, :, None] * flat)
    P = C[:, :, None] + off * R[:, :, None, None]
    Nn = _norm(a[:, :, None] * cs[None, None, :, None] + b[:, :, None] * (sn / flat)[None, None, :, None])
    u = u_rng[0] + (u_rng[1] - u_rng[0]) * np.linspace(0.02, 0.98, sides + 1)
    vv = v_rng[0] + (v_rng[1] - v_rng[0]) * np.linspace(0, 1, k)
    UV = np.stack(np.broadcast_arrays(u[None, None, :], vv[None, :, None]), -1)
    UV = np.broadcast_to(UV, (n, k, sides + 1, 2))
    # quads between ring r and r+1, column s and s+1
    idx = np.arange(k * (sides + 1)).reshape(k, sides + 1)
    q0, q1 = idx[:-1, :-1].ravel(), idx[:-1, 1:].ravel()
    q2, q3 = idx[1:, 1:].ravel(), idx[1:, :-1].ravel()
    t1 = np.concatenate([np.stack([q0, q1, q2], 1), np.stack([q0, q2, q3], 1)])
    per = k * (sides + 1)
    T = (t1[None] + (np.arange(n) * per)[:, None, None]).reshape(-1, 3) + base
    return P.reshape(-1, 3), Nn.reshape(-1, 3), UV.reshape(-1, 2), T

def _cone(ring, Nr, tip, u_rng, base=0):
    """Close rings (N, S+1, 3) to tip points (N, 3): S triangles each."""
    n, s1 = ring.shape[:2]
    P = np.concatenate([ring, tip[:, None]], 1)
    ax = _norm(tip - ring[:, :-1].mean(1))
    Nt = np.concatenate([Nr, ax[:, None]], 1)
    Nt[:, :-1] = _norm(Nt[:, :-1] + ax[:, None] * 0.6)
    u = u_rng[0] + (u_rng[1] - u_rng[0]) * np.linspace(0.05, 0.95, s1)
    UV = np.concatenate([np.stack([u, np.zeros(s1)], 1), [[0.5 * (u_rng[0] + u_rng[1]), 1.0]]])
    UV = np.broadcast_to(UV, (n, s1 + 1, 2))
    i = np.arange(s1 - 1)
    t1 = np.stack([i, i + 1, np.full_like(i, s1)], 1)
    T = (t1[None] + (np.arange(n) * (s1 + 1))[:, None, None]).reshape(-1, 3) + base
    return P.reshape(-1, 3), Nt.reshape(-1, 3), UV.reshape(-1, 2), T

def _bez(p0, p1, p2, t):
    t = np.asarray(t)[None, :, None]
    return (1 - t) ** 2 * p0[:, None] + 2 * (1 - t) * t * p1[:, None] + t ** 2 * p2[:, None]

EDGE = 4.88                 # the original box's overhang quad

PLOT = 4.45                 # stalk feet: inside the original's walls (+-4.5), so the paths between plots stay clear

ROW_Z = 0.15                # sown rows (along x), spacing in z

PLANT_X = 0.12              # plant spacing along a row

UNDER = 0.72                # crop surface under the ears, fraction of the crop height

UNDER_GAIN = 1.0            # its albedo against the a23 canopy painting (it sits in the plants' shade)

def field_parts(P, density=1.0, spread=None, owners=False):
    """Captured field points (24, model space) -> (crop, leaves, under) meshes,
    each (P, N, UV, T): the plants and the crop surface under their ears.
    Supply an optional spread(x, z) function returning lower and upper height offsets.
    owners=True also returns (crop_owner, leaf_owner, sx, sz): for each crop and
    leaf vertex the stalk it belongs to, and the stalks' feet (for patches)."""
    corners = {}
    for p in P:
        if abs(abs(p[0]) - 4.5) < 0.05 and abs(abs(p[2]) - 4.5) < 0.05:
            k = (int(np.sign(p[0])), int(np.sign(p[2])))
            corners[k] = min(corners.get(k, 9e9), p[1])
    for k in ((-1, -1), (-1, 1), (1, -1), (1, 1)):
        corners.setdefault(k, 0.0)

    def ground(x, z):
        u, v = (x + HALF) / (2 * HALF), (z + HALF) / (2 * HALF)
        return ((1 - u) * (1 - v) * corners[(-1, -1)] + u * (1 - v) * corners[(1, -1)] +
                (1 - u) * v * corners[(-1, 1)] + u * v * corners[(1, 1)])


    def ground_lh(x, z):
        g = ground(x, z)
        if spread is None:
            return g, g
        lo, hi = spread(x, z)
        return g + lo - 0.03, g + hi + 0.03

    seed = int(abs(P).sum() * 1000) % 2 ** 31
    rng = np.random.default_rng(seed)

    def crop_h(x, z):
        return (1.08 + 0.16 * _noise(np.random.default_rng(seed + 1), x, z, 3.0)
                + 0.07 * _noise(np.random.default_rng(seed + 5), x, z, 1.1, 2))

    def lodge(x, z):        # trampled / storm-bent patches
        return np.clip(_noise(np.random.default_rng(seed + 4), x, z, 2.2, 2) - 0.4, 0, 1)

    # --- plants: rows along x, clumps of 2-4 stalks
    zs = np.arange(-PLOT + 0.03, PLOT, ROW_Z / math.sqrt(density))
    px, pz = [], []
    for z in zs:
        xs = np.arange(-PLOT + rng.uniform(0, PLANT_X), PLOT, PLANT_X / math.sqrt(density))
        px.append(xs + rng.normal(0, 0.03, len(xs)))
        pz.append(np.full(len(xs), z) + rng.normal(0, 0.025, len(xs)))
    px, pz = np.concatenate(px), np.concatenate(pz)
    nt = rng.choice([2, 3, 3, 4], len(px))
    sx = np.repeat(px, nt) + rng.normal(0, 0.018, nt.sum())
    sz = np.repeat(pz, nt) + rng.normal(0, 0.018, nt.sum())
    # 7 Dec (user: "crisp plots"): every stalk foot inside the plot, no stragglers
    sx, sz = np.clip(sx, -PLOT, PLOT), np.clip(sz, -PLOT, PLOT)
    n = len(sx)
    d_edge = PLOT - np.maximum(np.abs(sx), np.abs(sz))
    inner = np.clip(d_edge / 0.45, 0, 1)                      # 0 at the cut edge, 1 inside
    L = lodge(sx, sz) * inner                                 # no lodging in the outer rows
    gb, gh = ground_lh(sx, sz)
    H = crop_h(sx, sz) * (0.95 + 0.05 * inner) * rng.normal(1, 0.04, n) * (1 - 0.35 * L) + (gh - gb)

    # lean: a field-wide drift + a slow swirl + each plant's own spread
    wind = rng.uniform(0, 2 * math.pi)
    theta = wind + 0.8 * _noise(np.random.default_rng(seed + 6), sx, sz, 2.5, 2) + rng.normal(0, 0.9, n)
    alpha = np.abs(rng.normal(0, 0.11, n)) + 0.04 + 1.0 * L
    bent = (rng.random(n) < 0.04) & (inner > 0.99)
    alpha[bent] = rng.uniform(0.6, 1.25, bent.sum())
    # the outer rows stand upright like a cut edge, and lean (if at all) inward
    alpha = alpha * (0.3 + 0.7 * inner)
    d = np.stack([np.cos(theta), np.sin(theta)])
    nearx, nearz = np.abs(sx) > PLOT - 0.45, np.abs(sz) > PLOT - 0.45
    d[0] = np.where(nearx & (np.sign(d[0]) == np.sign(sx)), -d[0], d[0])
    d[1] = np.where(nearz & (np.sign(d[1]) == np.sign(sz)), -d[1], d[1])
    dirh = np.stack([d[0], np.zeros(n), d[1]], 1)
    up = np.array([0.0, 1.0, 0.0])

    Le = rng.uniform(0.085, 0.125, n)                         # ear length
    Ls = (H - 0.9 * Le) / np.maximum(np.cos(alpha * 0.7), 0.45)
    base = np.stack([sx, gb - 0.06, sz], 1)
    p1 = base + up * (Ls * 0.5)[:, None]
    p2 = base + (up * np.cos(alpha)[:, None] + dirh * np.sin(alpha)[:, None]) * Ls[:, None]
    ref = _norm(np.stack([np.cos(rng.uniform(0, 6.3, n)), np.zeros(n), np.sin(rng.uniform(0, 6.3, n))], 1) + 1e-3)
    ref = _norm(np.cross(up, ref) + np.array([1e-3, 0, 0]))

    # stalks: outer ones from the ground (4 rings), inner ones only above the crop surface
    hidden = d_edge > 0.7                                     # well inside the crop surface's roll
    parts = []
    own = []        # the stalk each vertex belongs to (field_parts(owners=True))
    m = 0
    for sel, ts in ((~hidden, (0.0, 0.35, 0.7, 1.0)), (hidden, (0.62, 1.0))):
        if not sel.any():
            continue
        C = _bez(base[sel], p1[sel], p2[sel], ts)
        R = np.broadcast_to(np.interp(ts, (0, 1), (0.0095, 0.0075)), (sel.sum(), len(ts))) * rng.uniform(0.9, 1.15, sel.sum())[:, None]
        parts.append(_tube(C, R, 3, U_STALK, (ts[0], ts[-1]), ref[sel], base=m))
        own.append(np.repeat(np.nonzero(sel)[0], len(parts[-1][0]) // sel.sum()))
        m += len(parts[-1][0])

    # ears: nod beyond the stalk's top tangent, flattened spindles, awn tip
    tg = _norm(p2 - p1)
    nod = 0.15 + 0.35 * L + 0.5 * bent
    e = _norm(tg + dirh * nod[:, None] - up * (0.4 * bent + 0.2 * L)[:, None])
    s = np.array([0.0, 0.3, 0.7, 1.0])
    C = p2[:, None] - e[:, None] * 0.008 + e[:, None] * (Le[:, None, None] * s[None, :, None])
    rw = rng.uniform(0.0095, 0.0115, n)
    R = rw[:, None] * np.array([0.6, 1.0, 0.95, 0.55])[None]
    eref = _norm(np.cross(e, np.stack([np.cos(rng.uniform(0, 6.3, n)), np.zeros(n), np.sin(rng.uniform(0, 6.3, n))], 1)) + 1e-4)
    Pe, Ne, UVe, Te = _tube(C, R, 4, U_EAR, (0.0, 1.0), eref, flat=0.65, base=m)
    parts.append((Pe, Ne, UVe, Te))
    own.append(np.repeat(np.arange(n), len(Pe) // n))
    m += len(Pe)
    ring = Pe.reshape(n, 4, 5, 3)[:, -1]
    ringn = Ne.reshape(n, 4, 5, 3)[:, -1]
    tip = C[:, -1] + e * rng.uniform(0.025, 0.045, n)[:, None]     # 7 Dec: shorter (sub-pixel tips shimmered close up)
    parts.append(_cone(ring, ringn, tip, U_AWN, base=m))
    own.append(np.repeat(np.arange(n), len(parts[-1][0]) // n))
    m += len(parts[-1][0])
    crop = tuple(np.concatenate([p[i] for p in parts]) for i in range(4))
    crop_owner = np.concatenate(own)

    # leaves: the outer plants' dry blades, arching out and down
    lv = (~hidden) & (rng.random(n) < 0.6)
    k = lv.sum()
    tl = rng.uniform(0.25, 0.5, k)
    start =((1 - tl) ** 2)[:, None] * base[lv] + (2 * (1 - tl) * tl)[:, None] * p1[lv] + (tl ** 2)[:, None] * p2[lv]
    phi = rng.uniform(0, 2 * math.pi, k)
    hd = np.stack([np.cos(phi), np.zeros(k), np.sin(phi)], 1)
    lx, lz = sx[lv], sz[lv]                                   # leaves arch inward or along the edge, never out of the plot
    hd[:, 0] = np.where((np.abs(lx) > PLOT - 0.45) & (np.sign(hd[:, 0]) == np.sign(lx)), -hd[:, 0], hd[:, 0])
    hd[:, 2] = np.where((np.abs(lz) > PLOT - 0.45) & (np.sign(hd[:, 2]) == np.sign(lz)), -hd[:, 2], hd[:, 2])
    Ll = rng.uniform(0.14, 0.24, k)
    ss = np.array([0.0, 0.33, 0.66, 1.0])
    C = start[:, None] + hd[:, None] * (Ll[:, None, None] * ss[None, :, None]) + up * (Ll[:, None, None] * (0.6 * ss - 0.8 * ss ** 2)[None, :, None])
    across = _norm(np.cross(up, hd))
    wid = 0.0065 * np.array([0.8, 1.0, 0.7, 0.12])
    Pl = np.stack([C - across[:, None] * wid[None, :, None], C + across[:, None] * wid[None, :, None]], 2)   # (k, 4, 2, 3)
    along = _norm(np.gradient(C, axis=1))
    Nl = _norm(np.cross(across[:, None], along))          # the triangles' own winding side
    Nl = np.repeat(Nl[:, :, None], 2, 2)
    UVl = np.stack(np.broadcast_arrays(np.array([U_LEAF[0] + 0.01, U_LEAF[1] - 0.01])[None, None, :],
                                       ss[None, :, None]), -1)
    UVl = np.broadcast_to(UVl, (k, 4, 2, 2))
    idx = np.arange(8).reshape(4, 2)
    t1 = np.concatenate([np.stack([idx[:-1, 0], idx[:-1, 1], idx[1:, 1]], 1), np.stack([idx[:-1, 0], idx[1:, 1], idx[1:, 0]], 1)])
    Tl = (t1[None] + (np.arange(k) * 8)[:, None, None]).reshape(-1, 3)
    leaves = (Pl.reshape(-1, 3), Nl.reshape(-1, 3), UVl.reshape(-1, 2), Tl)

    # crop surface under the ears: at UNDER of the crop height, sagging in the
    # lodged patches, and below the ground just inside the plot's straight edge
    E = PLOT
    gn = int(2 * E / 0.06) + 1
    g = np.linspace(-E, E, gn)
    X, Zg = np.meshgrid(g, g, indexing="ij")
    de = PLOT - np.maximum(np.abs(X), np.abs(Zg))
    w_ = np.clip((de - 0.12) / 0.35, 0, 1)                    # straight, behind the upright outer rows
    w_ = w_ * w_ * (3 - 2 * w_)
    glo, ghi = ground_lh(X, Zg)
    Y = (ghi + (crop_h(X, Zg) * UNDER - 0.06) * (1 - 0.4 * lodge(X, Zg))) * w_ + (glo - 0.12) * (1 - w_)
    Pc = np.stack([X, Y, Zg], -1).reshape(-1, 3)
    gx, gz = np.gradient(Y, g, axis=0), np.gradient(Y, g, axis=1)
    Nc = _norm(np.stack([-gx, np.ones_like(Y), -gz], -1).reshape(-1, 3))
    offu = rng.uniform(0, 1, 2)
    UVc = np.stack([X.ravel() / TILE + offu[0], Zg.ravel() / TILE + offu[1]], 1)
    idx = np.arange(gn * gn).reshape(gn, gn)
    a_, b_, c_, d_ = idx[:-1, :-1].ravel(), idx[1:, :-1].ravel(), idx[1:, 1:].ravel(), idx[:-1, 1:].ravel()
    Tc = np.concatenate([np.stack([a_, c_, b_], 1), np.stack([a_, d_, c_], 1)])   # counter-clockwise from above, as the plants' tubes
    # drop the buried cells (all four corners under the ground)
    buried = (w_ <= 0)
    keepc = ~(buried[:-1, :-1] & buried[1:, :-1] & buried[1:, 1:] & buried[:-1, 1:]).ravel()
    Tc = np.concatenate([Tc[:len(a_)][keepc], Tc[len(a_):][keepc]])
    under = (Pc, Nc, UVc, Tc)
    if owners:
        return crop, leaves, under, (crop_owner, np.repeat(np.nonzero(lv)[0], 8), sx, sz)
    return crop, leaves, under
def mips(a):
    out = [a]
    while min(a.shape[:2]) >= 8:
        h, w = a.shape[0] // 2, a.shape[1] // 2
        a = a[:h * 2, :w * 2].reshape(h, 2, w, 2, -1).mean((1, 3))
        out.append(a)
    return out

def mips_alpha_coverage(rgba, alpha_ref=0.5):
    """Mipchain for BC3 alpha-cutout textures preserving alpha coverage across mips."""
    out = [rgba]
    base_cov = float((rgba[..., 3] >= alpha_ref).mean())
    a = rgba
    while min(a.shape[:2]) >= 8:
        h, w = a.shape[0] // 2, a.shape[1] // 2
        bl = a[:h * 2, :w * 2].reshape(h, 2, w, 2, 4)
        wa = np.maximum(bl[..., 3:4], 1e-4)
        rgb = (bl[..., :3] * wa).sum((1, 3)) / wa.sum((1, 3))
        al = bl[..., 3].mean((1, 3))
        if base_cov > 0.02 and base_cov < 0.98 and al.max() > 0.05:
            # Gentle coverage boost so foliage/fringe does not thin out at distance
            lo, hi = 0.5, 2.5
            for _ in range(8):
                mid = 0.5 * (lo + hi)
                cov = float((np.clip(al * mid, 0.0, 1.0) >= alpha_ref).mean())
                if cov < base_cov:
                    lo = mid
                else:
                    hi = mid
            al = np.clip(al * (0.5 * (lo + hi)), 0.0, 1.0)
        a = np.concatenate([rgb, al[..., None]], -1).astype(np.float32)
        out.append(a)
    return out

def octahedral(n):
    p = n[..., :2] / np.maximum(np.abs(n[..., 0:1]) + np.abs(n[..., 1:2]) + np.abs(n[..., 2:3]), 1e-8)
    return np.stack([p[..., 0] + p[..., 1], p[..., 0] - p[..., 1]], -1) * 0.5 + 0.5

def write_dds_set(folder, srgb, nrm_dx, rough, alpha=None, write_png_preview=True):
    """Write BC1/BC3 albedo, BC5 octahedral normal, BC4 roughness (.rtex.dds) + PNG preview."""
    import wheat_png as pngio
    os.makedirs(folder, exist_ok=True)
    srgb = np.clip(srgb, 0.0, 1.0).astype(np.float32)
    rough = np.clip(rough, 0.04, 0.99).astype(np.float32)
    if rough.ndim == 2:
        rough = rough[..., None]
    nrm_dx = nrm_dx / np.maximum(np.linalg.norm(nrm_dx, axis=-1, keepdims=True), 1e-8)

    if alpha is not None:
        al = np.clip(alpha, 0.0, 1.0).astype(np.float32)
        if al.ndim == 2:
            al = al[..., None]
        rgba = np.concatenate([srgb, al], -1)
        bcn.write(os.path.join(folder, "albedo.a.rtex.dds"), mips_alpha_coverage(rgba), "bc3")
    else:
        bcn.write(os.path.join(folder, "albedo.a.rtex.dds"), mips(srgb), "bc1")

    bcn.write(
        os.path.join(folder, "normal_OTH_Normal.n.rtex.dds"),
        [octahedral(l / np.maximum(np.linalg.norm(l, axis=-1, keepdims=True), 1e-8)) for l in mips(nrm_dx)],
        "bc5",
    )
    bcn.write(os.path.join(folder, "roughness.r.rtex.dds"), mips(rough), "bc4")

    if write_png_preview:
        s = max(1, srgb.shape[0] // 512)
        if alpha is not None:
            al = np.clip(alpha, 0.0, 1.0).astype(np.float32)
            if al.ndim == 2:
                al = al[..., None]
            rgba_p = np.concatenate([srgb[::s, ::s], al[::s, ::s]], -1)
            pngio.write_png(os.path.join(folder, "albedo.png"), np.clip(rgba_p * 255.0 + 0.5, 0, 255).astype(np.uint8))
        else:
            pngio.write_png(os.path.join(folder, "albedo.png"), np.clip(srgb[::s, ::s] * 255.0 + 0.5, 0, 255).astype(np.uint8))
        gl = nrm_dx[::s, ::s].copy()
        gl[..., 1] = -gl[..., 1]
        pngio.write_png(os.path.join(folder, "normal.png"), np.clip((gl * 0.5 + 0.5) * 255.0 + 0.5, 0, 255).astype(np.uint8))
        pngio.write_png(os.path.join(folder, "roughness.png"), np.clip(np.repeat(rough[::s, ::s], 3, -1) * 255.0 + 0.5, 0, 255).astype(np.uint8))

def textures(sample, folder, flat):
    rgb, nrm, rough = paint_atlas(sample)
    bcn.write(os.path.join(folder, "plant.a.rtex.dds"), TS.T.mipmaps(TS.T.lin_to_srgb(rgb).astype(np.float32)), "bc1")
    lv = [l / np.linalg.norm(l, axis=-1, keepdims=True) for l in TS.T.mipmaps(nrm.astype(np.float32))]
    bcn.write(os.path.join(folder, "plant_OTH_Normal.n.rtex.dds"), [TS.T.octa(l) for l in lv], "bc5")
    bcn.write(os.path.join(folder, "plant_roughness.r.rtex.dds"), TS.T.mipmaps(rough[..., None].astype(np.float32)), "bc4")
    crgb, ch = paint_canopy(sample)
    crgb = crgb * UNDER_GAIN
    bcn.write(os.path.join(folder, "canopy.a.rtex.dds"), TS.T.mipmaps(TS.T.lin_to_srgb(crgb).astype(np.float32)), "bc1")
    cn = TS.height_to_normal(ch, 3.0)          # 23 Nov: more relief between the heads (a4: flat)
    lv = [l / np.linalg.norm(l, axis=-1, keepdims=True) for l in TS.T.mipmaps(cn.astype(np.float32))]
    bcn.write(os.path.join(folder, "canopy_OTH_Normal.n.rtex.dds"), [TS.T.octa(l) for l in lv], "bc5")
    write_dds_set(flat / "wheat_plant_2k", TS.T.lin_to_srgb(rgb), nrm.astype(np.float32), rough)
    write_dds_set(flat / "wheat_canopy_2k", TS.T.lin_to_srgb(np.clip(crgb, 0, 1)),
                  cn.astype(np.float32), np.full(ch.shape, 0.92, np.float32))
