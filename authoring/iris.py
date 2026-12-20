"""Procedural creature eyes. Supply colour as a six-character sRGB hex string."""
import numpy as np


def tile(rgb, sx, sy, seed, iris_pixels=436, pupil_scale=1.10):
    """Author at twice target resolution. The dynamic game pass supplies glints."""
    y, x = (np.indices((1024, 1024), dtype=np.float32) + .5 - 512) / iris_pixels
    r = np.hypot(x, y)
    a = np.arctan2(y, x)
    base = np.array(list(bytes.fromhex(rgb)), np.float32) / 255
    rng = np.random.default_rng(seed)
    def ramp(v):
        t = np.clip(v, 0, 1)
        return t*t*(3-2*t)
    def mix(b, c, t):
        return b + (c-b)*t[..., None]
    # The vertical pupil tapers at both ends. Grazers have a softer rectangular pupil.
    p = 2.65 if sy < .8 else (1.45 if sx < .4 else 2.)
    q = ((abs(x)/sx)**p + (abs(y)/sy)**p)**(1/p)
    radius = .68 if sx < .4 else .57
    if sy < .8:
        radius = .71
    # Keep the original aperture shape and scale it independently of the iris.
    radius *= pupil_scale * 344 / iris_pixels
    depth = np.clip((r-radius*r/np.maximum(q,.001)) / np.maximum(1-radius*r/np.maximum(q,.001),.01),0,1)
    # Continuous angular fibres with an irregular amber collar around the aperture.
    f = np.zeros_like(r)
    for n in (23,41,57,83,103,137,163,227):
        f += np.sin(n*a + rng.uniform(0,6.283) + 1.6*np.sin(9*a+3*r) + 4*r)
    band = np.exp(-((depth-.20-.024*f)/.085)**2)
    light = 1.03 + .043*f + .17*band - .32*depth + .09*y
    pigment = base * light[...,None]
    pigment += (1-depth[...,None]) * np.array([.055,.024,.003],np.float32)
    pigment = mix(pigment,base*.15,ramp((r-.83)/.145))
    white = (0.91-.24*ramp((r-1.)/.77))[...,None]*np.array([1,.973,.932],np.float32)
    color = mix(pigment,white,ramp((r-.981)/.025))
    color = mix(np.array([.028,.020,.023],np.float32),color,ramp((q-radius+.01)/.025))
    return np.clip(color,0,1).reshape(512,2,512,2,3).mean((1,3))
