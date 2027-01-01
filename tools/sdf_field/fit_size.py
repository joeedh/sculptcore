"""Derives a quad size per vertex from a cross field, for `remesh_cli --guide-density`.

A cross field that turns across the surface can only be followed by quads that change
size. The log of the size has the gradient of the field's angle, rotated by a quarter
turn. This solves for that size by least squares, and the residual is the part of the
field that one size per vertex cannot satisfy.

The size change comes out about 4% too small on a triangulated annulus, where the exact
answer is known. Refining that mesh does not remove the error.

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
    length = np.maximum(np.linalg.norm(edge, axis=1), 1e-30)
    edge /= length[:, None]

    def angle(t):
        """Direction angle measured from the shared edge, so both faces use one frame."""
        side = np.cross(normals[t], edge)
        return np.arctan2((dirs[t] * side).sum(axis=1), (dirs[t] * edge).sum(axis=1))

    turn = angle(g) - angle(f)
    turn -= np.round(turn / (np.pi / 2)) * (np.pi / 2)
    mid = (verts[a] + verts[b]) / 2
    span = np.linalg.norm(centers[g] - mid, axis=1) + np.linalg.norm(centers[f] - mid, axis=1)
    use = known[f] & known[g]
    weight = np.clip(span / length, 0.05, 20) * np.where(use, 1.0, 0.1)
    target = np.where(use, -turn * length / np.maximum(span, 1e-30), 0.0)

    m = len(a)
    grad = sp.csr_matrix((np.r_[-np.ones(m), np.ones(m)], (np.r_[:m, :m], np.r_[a, b])), (m, n))
    lhs = grad.T @ sp.diags(weight) @ grad + 1e-6 * sp.identity(n)
    size = spla.spsolve(lhs.tocsc(), grad.T @ (weight * target))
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
