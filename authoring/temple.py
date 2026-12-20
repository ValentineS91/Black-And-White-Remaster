"""Soot, exposed brass, gilding and roof tiles for four styles and nine alignment steps."""
import numpy as np


MATERIALS_9 = (
    "stone",   # 0
    "trim",    # 1
    "recess",  # 2
    "roof",    # 3
    "column",  # 4
    "wood",    # 5
    "bronze",  # 6
    "void",    # 7
    "iron",    # 8
)


def smoothstep(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0 + 1e-9), 0.0, 1.0)
    return (t * t * (3.0 - 2.0 * t)).astype(np.float32)


def metal(style, step, slot, default):
    if slot not in ('trim', 'column') or step <= 4:
        return default
    return (0.12, 0.37, 0.68, 0.91)[step - 5]


def weather(rgb, step, slot, value):
    """Tileable soot, runoff and exposed substrate, anchored across morph steps."""
    import cv2
    cv2.setNumThreads(1)
    n = value.shape[0]
    rng = np.random.default_rng(11793 + MATERIALS_9.index(slot))

    def noise(w, h):
        lattice = rng.standard_normal((h, w), dtype='f')
        x = np.arange(n, dtype='f') / n
        return cv2.remap(lattice, *np.meshgrid(x*w, x*h), cv2.INTER_CUBIC,
                         borderMode=cv2.BORDER_WRAP)

    # Keep the same tile-space field at both texture resolutions.
    cloud = noise(5, 4) + .54*noise(12, 9) + .28*noise(27, 22)
    streak = noise(58, 7) + .41*noise(152, 14)
    grain = noise(83, 77) + .7*noise(213, 207) + .36*noise(390, 401)
    deposits = cloud + .39*streak + .34*grain
    # Deep joints collect the most soot. Thin bands of dry ash collect
    # along the irregular front where the pigment has burnt away.
    roof = slot == 'roof'
    dirt = deposits + (.85 if roof else .31)*(1-value)
    soot = smoothstep(-.27, 1.13, dirt)
    ash = np.exp(-abs(dirt-.55)*3.7) * smoothstep(-.6, .75, grain)
    wear = smoothstep(1.1, 2., -.64*cloud+.77*grain+.48*streak)
    substrate = np.array([63, 47, 36] if roof else [134, 83, 33], 'f') / 255
    burnt = rgb + (substrate-rgb)*wear[..., None]*.8
    burnt *= (1-.76*soot)[..., None]
    burnt += (soot*.75+ash)[..., None]*np.array([.042, .034, .029], 'f')
    return rgb + (burnt-rgb)*((4-step)/4)**.85


def tint(style, step, slot, src):
    """Transform a square RGB array with values in [0, 1]. Returns floating point RGB."""
    rgb = np.asarray(src, dtype='f')
    if rgb.ndim != 3 or rgb.shape[2] != 3 or rgb.shape[0] != rgb.shape[1] or not rgb.size:
        raise ValueError("Supply a square, nonempty RGB array")
    if style not in range(4) or step not in range(9) or slot not in ('trim', 'column', 'roof'):
        raise ValueError("Unknown style, alignment or material")
    if not np.isfinite(rgb).all() or rgb.min() < 0 or rgb.max() > 1:
        raise ValueError("Colour must be finite and within [0, 1]")
    if step == 4 or not rgb.any():
        return rgb.copy()
    y = rgb @ np.array([.28, .60, .12], 'f')
    # Preserve the tile joints and granular variations of the original map.
    if slot == 'roof':
        if step < 4:
            target = [(108, 12, 19), (99, 10, 22), (93, 13, 30), (119, 19, 17)][style]
        else:
            target = [(43, 117, 147), (45, 88, 139), (57, 105, 137), (35, 126, 137)][style]
        tone = np.array(target, 'f') / 255
        relief = np.clip(y / y.mean(), .12, 1.72)
        if step < 4:
            relief = np.clip(1 + 1.48*(relief-1), .08, 1.65)
        recoloured = tone * relief[..., None]
        # Retain the player's neutral tiles unchanged.
        result = rgb + (recoloured-rgb) * (abs(step-4)/4)**.8
        return weather(result, step, slot, relief) if step < 4 else result
    if step > 4:
        gold = np.array([251, 185, 69] if slot == 'trim' else [238, 156, 48], 'f') / 255
        return rgb + (gold * (y/y.mean())[..., None]-rgb) * ((step-4)/4)
    # Deep crimson on surviving paint with sooty shadows and worn brass
    # showing through the high points. Do not add any red light emission.
    t = (4-step)/4
    value = y / max(float(y.mean()), .01)
    worn = smoothstep(1.12, 1.82, value)
    enamel = np.array([141, 12, 17], 'f') / 255
    paint = enamel * np.clip(.07+.93*value, .07, 1.3)[..., None]
    result = rgb + (paint-rgb) * (.74*t*(1-worn))[..., None]
    return weather(result, step, slot, value)
