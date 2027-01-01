"""Checks the generator against cases with a known answer. Run with `python3 test_sdf_field.py`."""

import glob
import json
import os
import subprocess
import tempfile
import unittest

import numpy as np

from fit_size import fit_log_size
from meshgen import add_warts, face_normals, mesh_shape, topology
from sdf import SHAPES, Ellipsoid, Loft, RoundBox, Shape, normalize


def cross_error(a, b):
    """Angle in degrees between two directions, modulo 90."""
    c = np.clip(np.abs(np.einsum("ij,ij->i", a, b)), 0, 1)
    d = np.degrees(np.arccos(c))
    return np.minimum(d, 90 - d)


def surface_points(shape, count, rng):
    lo, hi = -1.6, 1.6
    p = rng.uniform(lo, hi, (count * 12, 3))
    p = p[np.argsort(np.abs(shape.eval(p)))[: count * 2]]
    p = shape.project(p, iters=20)
    return p[np.abs(shape.eval(p)) < 1e-6][:count]


class Labels(unittest.TestCase):
    def setUp(self):
        self.rng = np.random.default_rng(3)

    def test_cylinder_runs_along_axis(self):
        s = Shape("cyl", [("add", Loft([(0, -1, 0), (0, 1, 0)], [0.3, 0.3]), 0.1)], 1000)
        p = surface_points(s, 400, self.rng)
        p = p[np.abs(p[:, 1]) < 0.9]
        d, conf, n, _ = s.cross_field(p, 0.05)
        self.assertGreater(len(p), 100)
        self.assertLess(cross_error(d, np.tile([0.0, 1, 0], (len(p), 1))).max(), 0.1)
        self.assertGreater(conf.min(), 0.9)
        self.assertLess(np.abs(np.einsum("ij,ij->i", d, n)).max(), 1e-6)

    def test_ellipsoid_of_revolution_runs_along_meridians(self):
        s = Shape("ell", [("add", Ellipsoid((0, 0, 0), (0.5, 1.0, 0.5)), 0.1)], 1000)
        p = surface_points(s, 400, self.rng)
        p = p[np.abs(p[:, 1]) < 0.8]
        d, _, n, _ = s.cross_field(p, 0.05)
        ring = normalize(np.cross(n, np.tile([0.0, 1, 0], (len(p), 1))))
        self.assertLess(cross_error(d, ring).max(), 0.5)

    def test_sphere_and_flat_face_are_blank(self):
        s = Shape("sph", [("add", Ellipsoid((0, 0, 0), (0.6, 0.6, 0.6)), 0.1)], 1000)
        self.assertLess(s.cross_field(surface_points(s, 200, self.rng), 0.05)[1].max(), 0.05)
        b = Shape("box", [("add", RoundBox((0, 0, 0), (1, 0.5, 1), 0.1), 0.1)], 1000)
        face = np.column_stack([self.rng.uniform(-0.7, 0.7, 50), np.full(50, 0.5), self.rng.uniform(-0.7, 0.7, 50)])
        self.assertLess(b.cross_field(face, 0.05)[1].max(), 0.05)

    def test_warts_do_not_change_labels(self):
        s = SHAPES["limb"]()
        p = surface_points(s, 200, self.rng)
        w = add_warts(s, 6, 0.07, self.rng)
        self.assertGreater(np.abs(w.eval(p) - s.eval(p)).max(), 1e-3)
        np.testing.assert_array_equal(w.cross_field(p, 0.07)[0], s.cross_field(p, 0.07)[0])

    def test_culled_lofts_match_full_evaluation(self):
        p = self.rng.uniform(-1.8, 1.8, (4000, 3))
        for make in SHAPES.values():
            s = make()
            fast = s.eval(p)
            for i, (op, prim, k) in enumerate(s.parts):
                if isinstance(prim, Loft):
                    s.parts[i] = (op, lambda q, cutoff=None, f=prim: f(q), k)
            np.testing.assert_allclose(fast, s.eval(p), atol=1e-12)


class Meshes(unittest.TestCase):
    def test_closed_genus_zero_and_outward(self):
        for name in ("limb", "branch"):
            s = SHAPES[name]()
            v, t = mesh_shape(s, 6000, np.random.default_rng(5))
            self.assertEqual(topology(t, len(v)), (True, 2, 1))
            self.assertLess(np.abs(s.eval(v)).max(), 1e-3)
            dots = np.einsum("ij,ij->i", face_normals(v, t), normalize(s.gradient(v[t].mean(1))))
            self.assertGreater(dots.min(), 0)


class FitSize(unittest.TestCase):
    def test_radial_field_gives_size_proportional_to_radius(self):
        rings, steps = 24, 96
        r, a = np.meshgrid(np.geomspace(1, 4, rings), np.arange(steps) * 2 * np.pi / steps, indexing="ij")
        v = np.stack([r * np.cos(a), r * np.sin(a), 0 * r], axis=-1).reshape(-1, 3)
        i, j = (x.ravel() for x in np.meshgrid(np.arange(rings - 1), np.arange(steps), indexing="ij"))
        p, q = i * steps + j, i * steps + (j + 1) % steps
        t = np.vstack([np.c_[p, p + steps, q + steps], np.c_[p, q + steps, q]])
        dirs = normalize(v[t].mean(axis=1))
        dirs[::2] = np.cross([0, 0, 1], dirs[::2])  # a quarter turn is the same cross
        size = fit_log_size(v, t, dirs, np.ones(len(t), bool))
        slope, offset = np.polyfit(np.log(r.ravel()), size, 1)
        self.assertAlmostEqual(slope, 1, delta=0.05)  # see the bias noted in fit_size.py
        np.testing.assert_allclose(size, slope * np.log(r.ravel()) + offset, atol=0.01)


CLI = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../build/native/source/remesh/cli/remesh_cli")


@unittest.skipUnless(os.path.exists(CLI), "remesh_cli is not built")
class GuideFile(unittest.TestCase):
    def remesh(self, field_lines, *extra, density_lines=()):
        """Remeshes an 8 by 8 grid with the given field and returns (exit code, manifest)."""
        with tempfile.TemporaryDirectory() as tmp:
            with open(tmp + "/in.obj", "w") as f:
                for i in range(81):
                    f.write(f"v {i % 9} {i // 9} 0\n")
                for i in range(64):
                    a = i // 8 * 9 + i % 8 + 1
                    f.write(f"f {a} {a + 1} {a + 10} {a + 9}\n")
            with open(tmp + "/in.field", "w") as f:
                f.writelines(field_lines)
            with open(tmp + "/in.density", "w") as f:
                f.writelines(density_lines)
            args = [CLI, "--input", tmp + "/in.obj", "--outdir", tmp, "--target", "1", "--guide-field", tmp + "/in.field"]
            if density_lines:
                args += ["--guide-density", tmp + "/in.density"]
            code = subprocess.run(args + list(extra), capture_output=True).returncode
            found = glob.glob(tmp + "/in_*.json")
            if not found:
                return code, None
            with open(found[0]) as f:
                return code, json.load(f)

    def test_confidence_threshold_selects_faces(self):
        lines = ["1 0 0 1\n"] * 40 + ["0 1 0 0.1\n"] * 24
        self.assertEqual(self.remesh(lines)[1]["input"]["guide_faces"], 40)
        self.assertEqual(self.remesh(lines, "--guide-min-conf", "0.05")[1]["input"]["guide_faces"], 64)

    def test_bad_input_is_rejected(self):
        for count in (63, 65):
            self.assertEqual(self.remesh(["1 0 0 1\n"] * count)[0], 1)
        self.assertEqual(self.remesh(["1 0 0 1\n"] * 64, "--pre-remesh", "1")[0], 2)

    def test_density_scales_the_quad_count(self):
        field = ["1 0 0 1\n"] * 64
        none, one, four = (self.remesh(field, density_lines=d)[1]["output"]["quads"]
                           for d in ((), ["1\n"] * 81, ["4\n"] * 81))
        self.assertEqual(none, one)
        self.assertGreater(four, 3.5 * one)  # the edges halve, and the rim rows are not extracted
        for bad in (["1\n"] * 80, ["1\n"] * 82, ["1\n"] * 80 + ["0\n"]):
            self.assertEqual(self.remesh(field, density_lines=bad)[0], 1)


if __name__ == "__main__":
    unittest.main()
