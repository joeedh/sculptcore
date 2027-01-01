"""Writes test meshes with a known cross field for the quad remesher.

Each mesh is `<shape>_<damage>_s<seed>.obj` beside a `.field` file that holds one
`x y z confidence` line per face, in face order. Pass the field to
`remesh_cli --guide-field`.
"""

import argparse
import json
import os

import numpy as np

from meshgen import DAMAGE, add_warts, damage_verts, mesh_shape, surface_area
from sdf import SHAPES


def generate(name, damage, seed, tri_count):
    """Returns (verts, tris, directions, confidence, quad edge length)."""
    # Seeding from all three inputs keeps each mesh reproducible on its own.
    rng = np.random.default_rng([seed, sorted(SHAPES).index(name), list(DAMAGE).index(damage)])
    shape, cfg = SHAPES[name](), DAMAGE[damage]
    length = float(np.sqrt(surface_area(shape) / shape.quads))
    surface = shape
    for attempt in range(6):
        if cfg["warts"]:
            surface = add_warts(shape, max(3, cfg["warts"] * shape.quads // 4000), length, rng)
        try:
            v, tris = mesh_shape(surface, tri_count, rng)
            break
        except RuntimeError:
            # Some wart placements pinch the surface, so draw new ones.
            if attempt == 5 or not cfg["warts"]:
                raise
    v = damage_verts(surface, v, length, cfg, cfg["strokes"] * shape.quads // 1000, rng)
    direction, conf, _, _ = shape.cross_field(v[tris].mean(1), length)
    return v, tris, direction, conf, length


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("outdir")
    ap.add_argument("--shapes", default=",".join(SHAPES))
    ap.add_argument("--damage", default=",".join(DAMAGE))
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--tris", type=int, default=30000)
    args = ap.parse_args()
    os.makedirs(args.outdir, exist_ok=True)
    for name in args.shapes.split(","):
        for damage in args.damage.split(","):
            v, tris, d, conf, length = generate(name, damage, args.seed, args.tris)
            base = os.path.join(args.outdir, f"{name}_{damage}_s{args.seed}")
            with open(base + ".obj", "w") as f:
                f.writelines("v %.7g %.7g %.7g\n" % tuple(p) for p in v)
                f.writelines("f %d %d %d\n" % tuple(t) for t in tris + 1)
            np.savetxt(base + ".field", np.column_stack([d, conf]), fmt="%.5f")
            info = {"shape": name, "quads": SHAPES[name]().quads, "quad_edge": length, "faces": len(tris)}
            with open(base + ".json", "w") as f:
                json.dump(info, f)
            print(f"{base}.obj faces={len(tris)} labelled={np.mean(conf >= 0.35):.2f}", flush=True)


if __name__ == "__main__":
    main()
