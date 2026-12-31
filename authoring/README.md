# Procedural art tools

These Python modules expose selected art algorithms without reading a local game installation. They work on caller-supplied arrays and meshes. The tools cover part of the art pipeline. The authored sculpts, measured tree silhouettes, source scans, texture libraries, replacement layers and game bindings needed to reproduce a release are separate inputs.

Run the following from the repository root. Use an isolated Python 3.11+ environment with NumPy, SciPy and OpenCV for the full checks. The test inputs are generated in memory.

```powershell
python -B authoring/check.py
```

## Try a tree

Run this in Python with `authoring` as your working directory. The profile is synthetic. Both meshes share the same crown measurements.

```python
import trees

profile = trees.synthetic_meas(
    {"name": "Example", "kind": "conifer"},
    h=7, r=1.4, cb=1.4, c=[0, 0, 0],
)
for level in ("near", "far"):
    parts = trees.build(profile, level)
    print(level, {name: mesh.tris() for name, mesh in parts.items()})
```

Use `mesh.arrays()` on a nonempty part to retrieve vertices, normals, UVs and triangle indices. Some crown types also need measured silhouettes. The conifer example works with only a profile.

## Modules

| Files | Scope |
| --- | --- |
| [trees.py](trees.py), [tree_shapes.py](tree_shapes.py) | Crown envelopes, layered boughs, branch tubes, solid foliage and multiple levels of detail |
| [wheat.py](wheat.py), [wheat_shapes.py](wheat_shapes.py), [wheat_colour.py](wheat_colour.py) | Dense fields, plot boundaries, grain, stems and crop material painting. Feed `field_parts` a NumPy array of plot points. The paint helpers accept a 128 × 128 RGBA sample in unsigned bytes. |
| [sculpt_sdf.py](sculpt_sdf.py) | Shape operations, noise, narrow-band modelling and surface nets |
| [iris.py](iris.py) | Procedural iris texture, fibre detail, highlights and pupil shape |
| [coat.py](coat.py), [fur.py](fur.py), [skinned_format.py](skinned_format.py) | Directional coat fields and strand placement on supplied skinned meshes |
| [temple.py](temple.py) | Four temple styles, alignment steps 0 through 8, weathered red enamel, blue roofs and gold trim. The neutral step is 4. Pass a square RGB float array in the range 0 to 1 and clip the result before encoding. |
| [village.py](village.py), [bcn.py](bcn.py) | Tileable relief, thatch filters, mip processing and DDS block compression |

The wheat and coat modules adapt an earlier portable toolset. The remaining modules select routines from the version 1.0 source tree. Interfaces for the temple and wheat painters accept your own image arrays instead of opening installed textures. Use fresh external destinations for any exported images, meshes or DDS files.
