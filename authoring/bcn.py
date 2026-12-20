"""Small numpy block-compression encoders and a DDS (DX10 header) writer.

BC1 colour, BC3 colour + smooth alpha, BC4 one channel, BC5 two channels
(octahedral normals), as Remix ingests them. Quality is simple (endpoint =
extremes, nearest palette entry), which is fine for these maps; nothing is
downloaded or run besides numpy.
"""
import os
import struct

import numpy as np

DXGI = {"bc1": 71, "bc3": 77, "bc4": 80, "bc5": 83, "rgba8": 28}
BYTES = {"bc1": 8, "bc3": 16, "bc4": 8, "bc5": 16, "rgba8": 64}   # per 4x4 block


def _blocks(a):
    """(h, w, c) -> (n, 16, c) in 4x4 block order."""
    h, w, c = a.shape
    return a.reshape(h // 4, 4, w // 4, 4, c).transpose(0, 2, 1, 3, 4).reshape(-1, 16, c)


def bc4_blocks(v):
    """v: (n, 16) values 0..1 -> (n, 8) uint8 BC4 blocks (8-value mode)."""
    q = np.clip(v, 0, 1) * 255
    a0 = np.round(q.max(1)).astype(np.int64)
    a1 = np.round(q.min(1)).astype(np.int64)
    a0 = np.where(a0 == a1, np.minimum(a0 + 1, 255), a0)
    a1 = np.where(a0 == a1, a1 - 1, a1)
    pal = np.stack([a0, a1] + [((7 - k) * a0 + k * a1) / 7 for k in range(1, 7)], 1)   # a0 > a1 mode
    idx = np.abs(q[:, :, None] - pal[:, None, :]).argmin(-1).astype(np.int64)
    bits = (idx << (3 * np.arange(16))).sum(1)
    out = np.zeros((len(v), 8), np.uint8)
    out[:, 0], out[:, 1] = a0, a1
    for k in range(6):
        out[:, 2 + k] = (bits >> (8 * k)) & 255
    return out


def bc1_blocks(rgb, punch=None):
    """rgb: (n, 16, 3) 0..1 -> (n, 8) BC1. punch: (n, 16) bool transparent texels (3-colour mode)."""
    blk = np.clip(rgb, 0, 1) * 255
    # endpoints on the block's principal colour axis (not the luminance
    # extremes, which lost the hue of colourful blocks), then one least-squares
    # refit of the endpoints to the chosen palette positions
    w = np.ones(blk.shape[:2]) if punch is None else (~punch).astype(np.float64)
    wsum = np.maximum(w.sum(1, keepdims=True), 1e-6)
    mean = (blk * w[..., None]).sum(1) / wsum
    cen = (blk - mean[:, None]) * w[..., None]
    cov = np.einsum("nki,nkj->nij", cen, blk - mean[:, None])
    axis = np.ones((len(blk), 3)) / np.sqrt(3)
    for _ in range(8):
        axis = np.einsum("nij,nj->ni", cov, axis)
        axis /= np.maximum(np.linalg.norm(axis, axis=1, keepdims=True), 1e-9)
    proj = np.einsum("nki,ni->nk", blk - mean[:, None], axis)
    pmax = np.where(w > 0, proj, -1e9).max(1)
    pmin = np.where(w > 0, proj, 1e9).min(1)
    pmax, pmin = np.where(pmax < -1e8, 0, pmax), np.where(pmin > 1e8, 0, pmin)
    hi = np.clip(mean + axis * pmax[:, None], 0, 255)
    lo = np.clip(mean + axis * pmin[:, None], 0, 255)
    span = np.maximum(pmax - pmin, 1e-6)
    tq = np.clip(np.round((proj - pmin[:, None]) / span[:, None] * 3) / 3, 0, 1)    # 0..1 along lo->hi
    a = (1 - tq) * w
    b = tq * w
    aa, ab, bb = (a * (1 - tq)).sum(1), (a * tq).sum(1), (b * tq).sum(1)
    ax = (a[..., None] * blk).sum(1)
    bx = (b[..., None] * blk).sum(1)
    det = aa * bb - ab * ab
    ok = np.abs(det) > 1e-6
    lo2 = (ax * bb[:, None] - bx * ab[:, None]) / np.where(ok, det, 1)[:, None]
    hi2 = (bx * aa[:, None] - ax * ab[:, None]) / np.where(ok, det, 1)[:, None]
    lo = np.where(ok[:, None], np.clip(lo2, 0, 255), lo)
    hi = np.where(ok[:, None], np.clip(hi2, 0, 255), hi)

    def q565(c):
        return (np.round(c[:, 0] * 31 / 255).astype(np.int64) << 11) | (np.round(c[:, 1] * 63 / 255).astype(np.int64) << 5) \
            | np.round(c[:, 2] * 31 / 255).astype(np.int64)

    def d565(v):
        return np.stack([(v >> 11 & 31) * 255 / 31, (v >> 5 & 63) * 255 / 63, (v & 31) * 255 / 31], -1)

    c0, c1 = q565(hi), q565(lo)
    hasp = punch.any(1) if punch is not None else np.zeros(len(blk), bool)
    big, small = np.maximum(c0, c1), np.minimum(c0, c1)
    c0 = np.where(hasp, small, big)          # c0 <= c1: 3 colours + transparent
    c1 = np.where(hasp, big, small)
    c0 = np.where((~hasp) & (c0 == c1) & (c0 < 0xFFFF), c0 + 1, c0)
    p0, p1 = d565(c0), d565(c1)
    four = np.stack([p0, p1, (2 * p0 + p1) / 3, (p0 + 2 * p1) / 3], 1)
    three = np.stack([p0, p1, (p0 + p1) / 2, np.full_like(p0, 1e9)], 1)
    pal = np.where(hasp[:, None, None], three, four)
    idx = ((blk[:, :, None, :] - pal[:, None, :, :]) ** 2).sum(-1).argmin(-1).astype(np.int64)
    if punch is not None:
        idx = np.where(punch, 3, idx)
    bits = (idx << (2 * np.arange(16))).sum(1)
    out = np.zeros((len(blk), 8), np.uint8)
    out[:, 0], out[:, 1], out[:, 2], out[:, 3] = c0 & 255, c0 >> 8, c1 & 255, c1 >> 8
    for k in range(4):
        out[:, 4 + k] = (bits >> (8 * k)) & 255
    return out


def encode(img, fmt):
    """img (h, w, c) float 0..1 -> bytes of one mip level."""
    if fmt == "rgba8":
        c = img if img.shape[2] == 4 else np.concatenate([img, np.ones(img.shape[:2] + (1,), img.dtype)], -1)
        return (np.clip(c, 0, 1) * 255 + 0.5).astype(np.uint8).tobytes()
    b = _blocks(img)
    if fmt == "bc1":
        punch = (b[..., 3] < 0.5) if img.shape[2] == 4 else None
        return bc1_blocks(b[..., :3], punch).tobytes()
    if fmt == "bc4":
        return bc4_blocks(b[..., 0]).tobytes()
    if fmt == "bc5":
        return np.concatenate([bc4_blocks(b[..., 0]), bc4_blocks(b[..., 1])], 1).tobytes()
    if fmt == "bc3":
        return np.concatenate([bc4_blocks(b[..., 3]), bc1_blocks(b[..., :3])], 1).tobytes()
    raise ValueError(fmt)


# Cutout alpha (10 Dec 2026, temple roof lattice): a box-filtered mip chain thins every opaque line
# narrower than the mip's texel (alpha 1 -> 0.5 -> 0.25 ...), so under the alpha test thin bars break
# up and vanish with distance and shimmer from frame to frame (the orrery room's roof grid). For
# alpha that is a cutout (nearly all texels fully in or fully out), each mip's alpha is scaled so
# the fraction of texels passing the test equals mip 0's (coverage-preserving mips). Soft alpha
# (glass, smoke, canopies) is left as filtered.
COVERAGE_REF = 0.5          # the alpha-test reference the game's draws and BC1 punch-through use
COVERAGE_BINARY = 0.9       # alpha counts as a cutout when this share of texels is < 0.05 or > 0.95
COVERAGE_PRESERVE = False   # off by default (old mips); the temple lattices proved to be blended, not alpha-tested


def preserve_coverage(levels, ref=COVERAGE_REF):
    """Mip chain (h, w, 4) floats -> the same chain with each lower mip's alpha scaled so its
    coverage (share of texels with alpha >= ref) equals mip 0's. Unchanged unless the alpha is a cutout."""
    a0 = levels[0][..., 3]
    if ((a0 < 0.05) | (a0 > 0.95)).mean() < COVERAGE_BINARY:
        return levels
    target = float((a0 >= ref).mean())
    out = [levels[0]]
    for lvl in levels[1:]:
        a = lvl[..., 3]
        # coverage after scaling by ref / v is the share of texels with alpha >= v, a step function of v:
        # take the smallest share that still reaches the target, so a thin bar never drops out (at far
        # mips it may read a little bolder, never broken)
        vals, counts = np.unique(np.round(a.ravel(), 5), return_counts=True)
        share = np.cumsum(counts[::-1])[::-1] / a.size            # share of texels >= vals[i]
        ok = np.nonzero((share >= target - 1e-9) & (vals > 0))[0]
        scale = ref / float(vals[ok[-1]]) if len(ok) else 1.0
        lvl = lvl.copy()
        lvl[..., 3] = np.clip(a * scale, 0, 1)
        out.append(lvl)
    return out


def write(path, levels, fmt):
    """levels: mip chain of (h, w, c) float arrays (stops at 4x4). Cutout alpha keeps its coverage
    down the chain (preserve_coverage)."""
    levels = [l for l in levels if l.shape[0] >= 4 and l.shape[1] >= 4]
    if COVERAGE_PRESERVE and fmt in ("bc1", "bc3") and levels[0].ndim == 3 and levels[0].shape[2] == 4 and len(levels) > 1:
        levels = preserve_coverage(levels)
    h, w = levels[0].shape[:2]
    flags = 0x1 | 0x2 | 0x4 | 0x1000 | 0x20000 | 0x80000
    header = struct.pack("<4sIIIIIII44x", b"DDS ", 124, flags, h, w, (w // 4) * (h // 4) * BYTES[fmt], 0, len(levels))
    header += struct.pack("<II4sIIIII", 32, 0x4, b"DX10", 0, 0, 0, 0, 0)
    header += struct.pack("<IIIII", 0x1000 | 0x400000 | 0x8, 0, 0, 0, 0)
    header += struct.pack("<IIIII", DXGI[fmt], 3, 0, 1, 0)
    # written beside the target and renamed over it, so a running game (or a
    # capture started mid-build) only ever sees the old file or the new one
    tmp = path + ".tmp"
    with open(tmp, "wb") as f:
        f.write(header)
        for lvl in levels:
            f.write(encode(lvl, fmt))
    os.replace(tmp, path)


def decode_rgb(path):
    """Mip 0 colour of a BC1/BC3 DDS written by write() -> (h, w, 3) float 0..1
    (used to audit what is shipped)."""
    with open(path, "rb") as f:
        b = f.read()
    h, w = struct.unpack_from("<II", b, 12)
    fmt = struct.unpack_from("<I", b, 128)[0]
    if fmt == DXGI["rgba8"]:
        return np.frombuffer(b, np.uint8, h * w * 4, 148).reshape(h, w, 4)[..., :3] / 255.0
    unit = 8 if fmt == DXGI["bc1"] else 16
    n = (h // 4) * (w // 4)
    blk = np.frombuffer(b, np.uint8, n * unit, 148).reshape(n, unit)
    if unit == 16:
        blk = blk[:, 8:]
    c0 = blk[:, 0].astype(np.int64) | blk[:, 1].astype(np.int64) << 8
    c1 = blk[:, 2].astype(np.int64) | blk[:, 3].astype(np.int64) << 8

    def d565(v):
        return np.stack([(v >> 11 & 31) / 31, (v >> 5 & 63) / 63, (v & 31) / 31], -1)

    p0, p1 = d565(c0), d565(c1)
    four = np.stack([p0, p1, (2 * p0 + p1) / 3, (p0 + 2 * p1) / 3], 1)
    three = np.stack([p0, p1, (p0 + p1) / 2, np.zeros_like(p0)], 1)
    pal = np.where(((c0 > c1) | (unit == 16))[:, None, None], four, three)
    bits = sum(blk[:, 4 + k].astype(np.int64) << (8 * k) for k in range(4))
    idx = (bits[:, None] >> (2 * np.arange(16))) & 3
    px = np.take_along_axis(pal, idx[:, :, None].repeat(3, -1), 1)
    return px.reshape(h // 4, w // 4, 4, 4, 3).transpose(0, 2, 1, 3, 4).reshape(h, w, 3)
