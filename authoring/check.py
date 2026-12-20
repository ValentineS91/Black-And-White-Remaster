"""Synthetic geometry and material checks. Reads no game files and emits no assets."""
import unittest
import numpy as np

import bcn
import coat
import fur
import iris
import sculpt_sdf
import temple
import trees
import village
import wheat


class AuthoringTests(unittest.TestCase):
    def test_sculpt(self):
        xyz = np.indices((15, 15, 15), dtype=np.float32) - 7
        field = np.linalg.norm(xyz, axis=0) - 4.5
        points, faces = sculpt_sdf.surface_nets(field, np.full(3, -7), 1.)
        self.assertTrue(len(points) and len(faces))
        self.assertEqual(faces.shape[1], 4)
        self.assertTrue(np.all((faces >= 0) & (faces < len(points))))

    def test_tree(self):
        m = trees.synthetic_meas({"kind": "conifer", "name": "Example"}, 7, 1.4, 1.4, [0, 0, 0])
        counts = []
        for tier in ("near", "far"):
            parts = trees.build(m, tier)
            self.assertGreater(parts["leaf"].tris(), 0)
            counts.append(sum(part.tris() for part in parts.values()))
        self.assertGreater(counts[0], counts[1])

    def test_wheat(self):
        corners = np.array([(x, 0., z) for x in (-4.5, 4.5) for z in (-4.5, 4.5)])
        crop, leaves, ground = wheat.field_parts(corners, density=.02)
        for vertices, normals, uv, indices in (crop, leaves, ground):
            self.assertEqual(vertices.shape, normals.shape)
            self.assertEqual(uv.shape, (len(vertices), 2))
            self.assertTrue(np.isfinite(vertices).all())
            self.assertLess(indices.max(), len(vertices))

    def test_iris(self):
        image = iris.tile("dabb44", .7, .95, seed=123)
        self.assertEqual(image.shape, (512, 512, 3))
        self.assertTrue(np.all((0 <= image) & (image <= 1)))
        self.assertLess(image[256, 256].mean(), image[256, 400].mean())

    def test_fur(self):
        points = np.array([[9., 40., 0.], [10., 2., 0.]])
        selected, aim, length, spacing = fur.design("bear", 0, points, np.zeros_like(points))
        self.assertEqual(selected.tolist(), [True, False])
        self.assertEqual(aim.shape, points.shape)
        self.assertTrue(0 < spacing < length)
        self.assertTrue(np.isfinite(coat.normalise(aim)).all())

    def test_temple(self):
        paint = np.full((128, 128, 3), .4, np.float32)
        red = temple.tint(0, 0, "roof", paint)
        blue = temple.tint(0, 8, "roof", paint)
        np.testing.assert_array_equal(temple.tint(0, 4, "roof", paint), paint)
        self.assertGreater(red[..., 0].mean(), red[..., 2].mean())
        self.assertGreater(blue[..., 2].mean(), blue[..., 0].mean())
        self.assertGreater(temple.metal(0, 8, "trim", 0), .8)

    def test_materials(self):
        tile = np.full((8, 8, 3), .5, np.float32)
        np.testing.assert_allclose(village.blur(tile, 2), tile)
        for name, size in (("bc1", 32), ("bc4", 32), ("bc5", 64), ("rgba8", 256)):
            self.assertEqual(len(bcn.encode(tile, name)), size)


if __name__ == "__main__":
    unittest.main()
