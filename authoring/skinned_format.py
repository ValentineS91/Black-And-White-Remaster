import struct
import numpy as np

MAGIC = b"BWSK"
VERSION = 1
HEADER = struct.Struct("<4sIIIII64sIIQ64s64s64s6f")      # 320 bytes
FLAG_ALPHA_FADE = 1


def _s(text, n=64):
    b = text.encode("ascii")
    assert len(b) < n, text
    return b + b"\0" * (n - len(b))


def write(path, *, original_model, submesh, primitive, original_texture_key, albedo, normal, roughness,
          inv_bind, positions, normals, uvs, bone_ids, weights, indices, flags=0):
    P = np.ascontiguousarray(positions, "<f4")
    N = np.ascontiguousarray(normals, "<f4")
    T = np.ascontiguousarray(uvs, "<f4")
    B = np.ascontiguousarray(bone_ids, "u1")
    Wt = np.asarray(weights, np.float64)
    Wt = Wt / np.maximum(Wt.sum(1, keepdims=True), 1e-12)
    Wt = np.ascontiguousarray(Wt, "<f4")
    I = np.ascontiguousarray(indices, "<u4").ravel()
    IB = np.ascontiguousarray(inv_bind, "<f4").reshape(-1, 4, 4)
    V = len(P)
    assert N.shape == (V, 3) and T.shape == (V, 2) and B.shape == (V, 4) and Wt.shape == (V, 4) and len(I) % 3 == 0
    assert B.max() < len(IB)
    lo, hi = P.min(0), P.max(0)
    head = HEADER.pack(MAGIC, VERSION, V, len(I), len(IB), flags, _s(original_model), submesh, primitive,
                       int(original_texture_key, 16) if isinstance(original_texture_key, str) else original_texture_key,
                       _s(albedo), _s(normal), _s(roughness), *lo, *hi)
    with open(path, "wb") as f:
        f.write(head)
        for a in (IB, P, N, T, B, Wt, I):
            f.write(a.tobytes())


def read(path):
    with open(path, "rb") as stream:
        b = stream.read()
    h = HEADER.unpack_from(b, 0)
    if h[0] != MAGIC or h[1] != VERSION:
        raise ValueError("not a BWSK v1 file")
    V, I, NB, flags = h[2], h[3], h[4], h[5]
    z = lambda x: x.split(b"\0")[0].decode("ascii")
    out = {"version": h[1], "flags": flags, "original_model": z(h[6]), "submesh": h[7], "primitive": h[8],
           "original_texture_key": "%016X" % h[9], "albedo": z(h[10]), "normal": z(h[11]), "roughness": z(h[12]),
           "bbox": (np.array(h[13:16]), np.array(h[16:19]))}
    o = HEADER.size
    for name, dt, shape in (("inv_bind", "<f4", (NB, 4, 4)), ("positions", "<f4", (V, 3)), ("normals", "<f4", (V, 3)),
                            ("uvs", "<f4", (V, 2)), ("bone_ids", "u1", (V, 4)), ("weights", "<f4", (V, 4)), ("indices", "<u4", (I,))):
        n = int(np.prod(shape)) * np.dtype(dt).itemsize
        out[name] = np.frombuffer(b, dt, int(np.prod(shape)), o).reshape(shape)
        o += n
    if o != len(b):
        raise ValueError(f"size mismatch: {o} != {len(b)}")
    return out


MORPH_MAGIC = b"BWSM"
AXIS_ALIGNMENT_GOOD, AXIS_ALIGNMENT_EVIL, AXIS_FAT, AXIS_THIN, AXIS_STRONG, AXIS_WEAK = 1, 2, 3, 4, 5, 6
AXES = {"good": 1, "evil": 2, "fat": 3, "thin": 4, "strong": 5, "weak": 6}


def write_morphs(path, morphs, axis, albedo=None):
    """morphs: {name: (dP (V,3), dN (V,3))}; axis: {name: AXIS_*}; albedo: {name: file}."""
    albedo = albedo or {}
    V = len(next(iter(morphs.values()))[0])
    with open(path, "wb") as f:
        f.write(struct.pack("<4sIIII", MORPH_MAGIC, 1, V, len(morphs), 0))
        for name, (dP, dN) in morphs.items():
            assert len(dP) == V and len(dN) == V
            f.write(_s(name, 16) + struct.pack("<I", axis[name]) + _s(albedo.get(name, ""), 64))
            f.write(np.ascontiguousarray(dP, "<f4").tobytes())
            f.write(np.ascontiguousarray(dN, "<f4").tobytes())


def read_morphs(path):
    with open(path, "rb") as stream:
        b = stream.read()
    magic, ver, V, K, flags = struct.unpack_from("<4sIIII", b, 0)
    assert magic == MORPH_MAGIC
    o, out = 20, {}
    for _ in range(K):
        name = b[o:o + 16].split(b"\0")[0].decode()
        axis = struct.unpack_from("<I", b, o + 16)[0]
        alb = b[o + 20:o + 84].split(b"\0")[0].decode()
        o += 84
        dP = np.frombuffer(b, "<f4", V * 3, o).reshape(V, 3)
        o += V * 12
        dN = np.frombuffer(b, "<f4", V * 3, o).reshape(V, 3)
        o += V * 12
        out[name] = {"axis": axis, "albedo": alb, "dP": dP, "dN": dN}
    return out
