"""Derives a quad size per vertex from a cross field, for `remesh_cli --guide-density`.

A cross field that turns across the surface can only be followed by quads that change
size. The log of the size has the gradient of the field's angle, rotated by a quarter
turn. This solves for that size by least squares, and the residual is the part of the
field that one size per vertex cannot satisfy.

`remesh_cli --fit-density 1` solves the same system for the field it computed itself, and
also pulls the sizes toward the surface detail. Use this script for a field from a file.

    python3 tools/sdf_field/fit_size.py mesh.obj mesh.field mesh.density
"""

import argparse

import numpy as np
import scipy.sparse as sp
import scipy.sparse.linalg as spla

from compare import load_obj


def fit_log_size(verts, tris, dirs, known):
    """Returns the log size per vertex, with median 0. Triangles not in `known` are interpolated."""
    p = verts[tris]
    normals = np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0])
    normals /= np.maximum(np.linalg.norm(normals, axis=1), 1e-30)[:, None]
    centers, n = p.mean(axis=1), len(verts)

    half = np.vstack([tris[:, [0, 1]], tris[:, [1, 2]], tris[:, [2, 0]]])
    face = np.tile(np.arange(len(tris)), 3)
    key = half.min(axis=1).astype(np.int64) * n + half.max(axis=1)
    order = np.argsort(key, kind="stable")
    _, start, count = np.unique(key[order], return_index=True, return_counts=True)
    start = start[count == 2]
    i, j = order[start], order[start + 1]
    i, j = i[half[i, 0] == half[j, 1]], j[half[i, 0] == half[j, 1]]
    f, g, a, b = face[i], face[j], half[i, 0], half[i, 1]
    edge = verts[b] - verts[a]
    edge /= np.maximum(np.linalg.norm(edge, axis=1), 1e-30)[:, None]
    side = [np.cross(normals[t], edge) for t in (f, g)]

    def angle(t, s):
        """Direction angle measured from the shared edge, so both faces use one frame."""
        return np.arctan2((dirs[t] * s).sum(axis=1), (dirs[t] * edge).sum(axis=1))

    turn = angle(g, side[1]) - angle(f, side[0])
    turn -= np.round(turn / (np.pi / 2)) * (np.pi / 2)
    use = known[f] & known[g]

    # Step from center to center, unfolded around the edge into the plane of both faces.
    to_f, to_g = centers[f] - verts[a], centers[g] - verts[a]
    along = ((to_g - to_f) * edge).sum(axis=1)
    across = (to_g * side[1]).sum(axis=1) - (to_f * side[0]).sum(axis=1)
    area = np.maximum(np.linalg.norm(np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0]), axis=1) / 2, 1e-30)
    area = area[f] + area[g]
    weight = area / 3 / np.maximum(along**2 + across**2, 1e-30) * np.where(use, 1.0, 0.1)

    m = len(a)
    rows, cols, turned, straight = [], [], [], []
    for t, s in ((f, side[0]), (g, side[1])):
        step = along[:, None] * edge + across[:, None] * s
        for k in range(3):
            opposite = p[t, (k + 2) % 3] - p[t, (k + 1) % 3]
            rows.append(np.arange(m))
            cols.append(tris[t, k])
            turned.append(-0.5 * (opposite * step).sum(axis=1) / area)
            straight.append(-0.5 * (opposite * np.cross(normals[t], step)).sum(axis=1) / area)
    index = (np.concatenate(rows), np.concatenate(cols))
    turned = sp.csr_matrix((np.concatenate(turned), index), (m, n))
    straight = sp.csr_matrix((np.concatenate(straight), index), (m, n))
    w = sp.diags(weight)
    # The second term is weak. It holds vertices that belong to a single triangle.
    lhs = turned.T @ w @ turned + 1e-2 * straight.T @ w @ straight + 1e-8 * sp.identity(n)
    size = spla.spsolve(lhs.tocsc(), turned.T @ (weight * np.where(use, turn, 0.0)))
    return size - np.median(size)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("mesh")
    ap.add_argument("field", help="one 'x y z confidence' line per triangle")
    ap.add_argument("density", help="output, one number per vertex")
    ap.add_argument("--min-conf", type=float, default=0.35)
    ap.add_argument("--limit", type=float, nargs=2, default=(0.25, 2.0), metavar=("MIN", "MAX"),
                    help="size range relative to the median (default 0.25 2)")
    args = ap.parse_args()
    verts, faces = load_obj(args.mesh)
    tris, field = np.asarray(faces), np.loadtxt(args.field)
    if tris.shape[1:] != (3,) or len(field) != len(tris):
        ap.error("the mesh must be triangles, with one field line each")
    size = fit_log_size(np.asarray(verts), tris, field[:, :3], field[:, 3] >= args.min_conf)
    np.savetxt(args.density, np.exp(-2 * np.clip(size, *np.log(args.limit))), fmt="%.5f")


if __name__ == "__main__":
    main()
