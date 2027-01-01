"""Remeshes generated meshes with and without the known cross field and scores the results.

The score is the angle between each output quad and the known cross at that point on the clean
surface, over faces where the label is confident. Random orientation scores 22.5 degrees.
"""

import argparse
import csv
import glob
import json
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

import numpy as np

from sdf import SHAPES, normalize

# The shapes have no creases, so every run turns the sharp-edge detector off.
COMMON = ["--sharp", "0"]
VARIANTS = {
    "curvature": [],
    "smooth10": ["--curvature-smooth-iters", "10"],
    "smooth40": ["--curvature-smooth-iters", "40"],
    "smooth160": ["--curvature-smooth-iters", "160"],
    "smooth640": ["--curvature-smooth-iters", "640"],
    "pre-remesh": ["--pre-remesh", "1", "--curvature-smooth-iters", "10"],
    "known": ["--curvature", "0", "--guide-field", "{field}"],
}
COLUMNS = (
    "shape damage seed variant success angle_mean angle_p90 over_20deg quads irregular_pct "
    "singularities field_dev seamless_folds folds holes inverted surface_err_pct seconds"
).split()


def load_obj(path):
    verts, faces = [], []
    with open(path) as f:
        for line in f:
            if line.startswith("v "):
                verts.append([float(x) for x in line.split()[1:4]])
            elif line.startswith("f "):
                faces.append([int(x.split("/")[0]) - 1 for x in line.split()[1:]])
    return np.array(verts), faces


def cross_angles(verts, quads, shape, length):
    """Angle in degrees between each quad and the known cross, with area and confidence."""
    p = verts[quads]
    u = normalize(p[:, 1] + p[:, 2] - p[:, 0] - p[:, 3])
    w = normalize(p[:, 2] + p[:, 3] - p[:, 0] - p[:, 1])
    d, conf, n, _ = shape.cross_field(p.mean(1), length)
    side = np.cross(n, d)

    def angle(e):
        return np.arctan2(np.einsum("ij,ij->i", e, side), np.einsum("ij,ij->i", e, d))

    # Averaging in the 4-fold representation treats both edge families equally.
    z = np.exp(4j * angle(u)) + np.exp(4j * angle(w))
    area = 0.5 * np.linalg.norm(np.cross(p[:, 2] - p[:, 0], p[:, 3] - p[:, 1]), axis=1)
    return np.degrees(np.abs(np.angle(z)) / 4), area, conf


def run(cli, obj, variant, outdir, timeout, threads):
    base = obj[:-4]
    with open(base + ".json") as f:
        info = json.load(f)
    stem = os.path.basename(base)
    name, damage, seed = stem.rsplit("_", 2)
    row = dict.fromkeys(COLUMNS, "")
    row.update(shape=name, damage=damage, seed=seed[1:], variant=variant, success=False)
    work = os.path.join(outdir, f"{stem}_{variant}")
    os.makedirs(work, exist_ok=True)
    for old in glob.glob(os.path.join(work, "*")):
        os.remove(old)
    args = [cli, "--input", obj, "--outdir", work, "--target", str(info["quad_edge"])] + COMMON
    args += [a.format(field=base + ".field") for a in VARIANTS[variant]]
    env = dict(os.environ, OMP_NUM_THREADS=str(threads))
    with open(os.path.join(work, "log.txt"), "w") as log:
        try:
            subprocess.run(args, stdout=log, stderr=log, timeout=timeout, env=env)
        except subprocess.TimeoutExpired:
            row["seconds"] = f">{timeout}"
            return row
    manifests = glob.glob(os.path.join(work, "*.json"))
    if not manifests:
        return row
    with open(manifests[0]) as f:
        m = json.load(f)
    val, rep = m["validation"], m["run"]
    row.update(
        success=rep["success"],
        seconds=round(m["duration_ms"] / 1000, 1),
        singularities=rep["num_singularities"],
        field_dev=round(rep.get("quantize", rep).get("field_dev_mean_deg", 0), 1),
        seamless_folds=rep.get("quantize", rep).get("seamless_folds", ""),
        folds=rep["parametrization_folds"],
    )
    objs = glob.glob(os.path.join(work, "*.obj"))
    if not rep["success"] or not objs:
        return row
    shape = SHAPES[name]()
    verts, faces = load_obj(objs[0])
    quads = np.array([f for f in faces if len(f) == 4])
    angle, area, conf = cross_angles(verts, quads, shape, info["quad_edge"])
    use = conf >= 0.35
    angle, weight = angle[use], area[use] / area[use].sum()
    order = np.argsort(angle)
    row.update(
        angle_mean=round(float(angle @ weight), 2),
        angle_p90=round(float(angle[order][np.searchsorted(np.cumsum(weight[order]), 0.9)]), 1),
        over_20deg=round(float(100 * weight[angle > 20].sum()), 1),
        quads=len(quads),
        irregular_pct=round(100 * (1 - val["regular_interior_frac"]), 2),
        holes=val["boundary_loop_count"],
        inverted=val["inverted_faces"],
        surface_err_pct=round(float(100 * np.abs(shape.eval(verts, label=True)).mean() / info["quad_edge"]), 1),
    )
    return row


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("meshdir", help="directory written by generate.py")
    ap.add_argument("outdir")
    ap.add_argument("--cli", default=os.path.join(here, "../../build/native/source/remesh/cli/remesh_cli"))
    ap.add_argument("--variants", default="curvature,smooth40,smooth160,known", help=f"from {', '.join(VARIANTS)}")
    ap.add_argument("--match", default="*", help="glob on the mesh stem")
    ap.add_argument("--jobs", type=int, default=2)
    ap.add_argument("--timeout", type=int, default=300)
    args = ap.parse_args()
    objs = sorted(glob.glob(os.path.join(args.meshdir, args.match + ".obj")))
    work = [(o, v) for o in objs for v in args.variants.split(",")]
    os.makedirs(args.outdir, exist_ok=True)
    rows, threads = [], max(1, (os.cpu_count() or 1) // args.jobs)
    with ThreadPoolExecutor(args.jobs) as pool:
        for row in pool.map(lambda w: run(args.cli, *w, args.outdir, args.timeout, threads), work):
            rows.append(row)
            print(" ".join(f"{k}={row[k]}" for k in COLUMNS), flush=True)
    with open(os.path.join(args.outdir, "compare.csv"), "w", newline="") as f:
        out = csv.DictWriter(f, COLUMNS)
        out.writeheader()
        out.writerows(rows)


if __name__ == "__main__":
    main()
