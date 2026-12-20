"""Material filters for tileable surfaces and thatching."""
import math
import numpy as np


def blur(a, r):
    for ax in (0, 1):
        acc = np.zeros_like(a)
        for s in range(-r, r + 1):
            acc += np.roll(a, s, ax)
        a = acc / (2 * r + 1)
    return a


def bicubic_up(img, k):
    """Separable Catmull-Rom upscale by an integer factor (wrapping edges)."""
    def axis(a, ax):
        n = a.shape[ax]
        x = (np.arange(n * k) + 0.5) / k - 0.5
        i = np.floor(x).astype(int)
        t = x - i
        w = [((-t + 2) * t - 1) * t / 2, ((3 * t - 5) * t * t + 2) / 2, ((-3 * t + 4) * t + 1) * t / 2, (t - 1) * t * t / 2]
        out = 0
        for j, wj in enumerate(w):
            idx = (i + j - 1) % n
            sh = [1] * a.ndim
            sh[ax] = -1
            out = out + np.take(a, idx, axis=ax) * wj.reshape(sh)
        return out
    return axis(axis(img, 0), 1)


def normal_from_height(h, strength):
    gy, gx = np.gradient(h)
    n = np.stack([-gx * strength, gy * strength, np.ones_like(h)], -1)
    return n / np.linalg.norm(n, axis=-1, keepdims=True)


def strands(albedo, n, st, k):
    """paint() option "strands" (in place): a region of art painted top-down as one radial straw roof (the art's
    square rings mapped onto a hipped roof's rings) redrawn as straw: on each of its four sides long strands
    running from the centre to the border (down that slope: lines of one coordinate across the side, as the
    straw is laid, not fanning), fine strands, thicker ones and soft bundles of value noise stretched along
    them; the art's colour kept, its flaky texels drawn out along the fall line into streaks ("art_streak"
    texels of the original each way, then "art_blur"; "keep_art" of the unsoftened art mixed back), the
    strands' light/dark x "contrast" (linear, the region's mean colour
    kept), the normal from the strands ("normal" strength) in place of the art's luminance relief.
    st: "rect" (texture UV), "centre" (texture UV of the roof's apex in the art)."""
    H, W = albedo.shape[:2]
    u0, v0, u1, v1 = st["rect"]
    x0, x1, y0, y1 = int(u0 * W), int(u1 * W), int(v0 * H), int(v1 * H)
    cu, cv = st["centre"]
    yy, xx = np.mgrid[y0:y1, x0:x1].astype(np.float32)
    du, dv = xx + 0.5 - cu * W, yy + 0.5 - cv * H
    su = np.abs(du) >= np.abs(dv)
    across = np.where(su, dv, du)
    along = np.where(su, np.abs(du), np.abs(dv))
    sid = np.where(su, np.where(du > 0, 0, 1), np.where(dv > 0, 2, 3))
    tab = np.random.RandomState(int(st.get("seed", 5))).rand(4, 512, 512).astype(np.float32)
    s = W / 2048.0                      # sizes below in texels of a 2048 texture

    def noise(sa, sr):
        a, r = across / (sa * s), along / (sr * s)
        ia, ir = np.floor(a).astype(np.int64), np.floor(r).astype(np.int64)
        fa, fr = a - ia, r - ir
        fa = fa * fa * (3 - 2 * fa)
        T = lambda i, j: tab[sid, j % 512, i % 512]
        return (T(ia, ir) * (1 - fa) + T(ia + 1, ir) * fa) * (1 - fr) + (T(ia, ir + 1) * (1 - fa) + T(ia + 1, ir + 1) * fa) * fr
    h = 0.45 * (noise(2.4, 40) - 0.5) + 0.35 * (noise(6.0, 90) - 0.5) + 0.3 * (noise(30.0, 260) - 0.5)
    h = h / (h.std() * 2.5 + 1e-6)
    a = albedo[y0:y1, x0:x1, :3]
    mean0 = (a ** 2.2).reshape(-1, 3).mean(0)

    def box1(img, r, axis):
        p = np.pad(img, [(r + 1, r)] * 2 + [(0, 0)], mode="reflect")
        c = np.cumsum(p, axis=axis)
        sl = lambda s, e: tuple(slice(s, e) if ax_ == axis else slice(r + 1, -r if r else None) if ax_ < 2 else slice(None)
                                for ax_ in range(3))
        n_ = img.shape[axis]
        return (c[sl(2 * r + 1, 2 * r + 1 + n_)] - c[sl(0, n_)]) / (2 * r + 1)
    # the art's painted streaks drawn out along the fall line ("art_streak" texels of the original each way):
    # its flaky texels become strands of its own colours
    rr = max(1, int(round(st.get("art_streak", 2.0) * k)))
    soft = np.where(su[..., None], box1(a, rr, 1), box1(a, rr, 0))
    soft = blur(soft, max(1, int(round(st.get("art_blur", 0.25) * k))))
    ka = st.get("keep_art", 0.2)
    col = (soft * (1 - ka) + a * ka) ** 2.2 * np.clip(1 + st.get("contrast", 0.24) * h, 0.3, 2.0)[..., None]
    col *= mean0 / np.maximum(col.reshape(-1, 3).mean(0), 1e-6)
    albedo[y0:y1, x0:x1, :3] = np.clip(col, 0, 1) ** (1 / 2.2)
    n[y0:y1, x0:x1] = normal_from_height(h, st.get("normal", 0.7))


def _bilinear(img, x, y, wrap):
    """Sample img (h, w, c) at fractional pixel coords (x right, y down), wrapping or clamping."""
    h, w = img.shape[:2]
    x0, y0 = np.floor(x).astype(np.int64), np.floor(y).astype(np.int64)
    fx, fy = (x - x0)[..., None], (y - y0)[..., None]

    def at(yy, xx):
        if wrap:
            return img[yy % h, xx % w]
        return img[np.clip(yy, 0, h - 1), np.clip(xx, 0, w - 1)]
    return (at(y0, x0) * (1 - fx) * (1 - fy) + at(y0, x0 + 1) * fx * (1 - fy)
            + at(y0 + 1, x0) * (1 - fx) * fy + at(y0 + 1, x0 + 1) * fx * fy)


def _pow2(n):
    return int(min(4096, max(64, 2 ** round(math.log2(max(n, 1))))))


def mips4(a):
    """Mip chain down to 4 texels on the short side (a baked face is not square)."""
    out = [a]
    while min(a.shape[:2]) >= 8:
        h, w = a.shape[0] // 2, a.shape[1] // 2
        a = a.reshape(h, 2, w, 2, -1).mean((1, 3))
        out.append(a)
    return out
