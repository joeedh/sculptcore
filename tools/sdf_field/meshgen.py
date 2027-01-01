"""Surface-nets meshing of a Shape, and damage applied to the result."""

import numpy as np

from sdf import Ellipsoid, Shape, normalize

# Half width of the sampled cube, and the grid step used to measure area.
EXTENT, COARSE = 2.3, 0.05


def _random_rotation(rng):
    q, r = np.linalg.qr(rng.normal(size=(3, 3)))
    q *= np.sign(np.diag(r))
    if np.linalg.det(q) < 0:
        q[:, 0] *= -1
    return q


def _surface_nets(shape, rot, h, extent):
    """Extracts a quad mesh on a grid whose axes are the columns of rot."""
    block = 4
    nb = int(np.ceil(2 * extent / (h * block)))
    n = nb * block
    origin = -0.5 * n * h

    idx = np.stack(np.meshgrid(*[np.arange(nb)] * 3, indexing="ij"), -1).reshape(-1, 3)
    center = origin + (idx + 0.5) * block * h
    f = shape.eval(center @ rot.T)
    near = np.abs(f) < 2.0 * block * h * np.sqrt(3) / 2 + h

    # Blocks far from the surface only contribute a sign.
    grid = np.full((n + 1,) * 3, 1.0)
    sign = np.sign(f).reshape(nb, nb, nb)
    full = np.repeat(np.repeat(np.repeat(sign, block, 0), block, 1), block, 2)
    grid[:n, :n, :n] = full
    want = np.zeros_like(grid, bool)
    for off in np.ndindex(block + 1, block + 1, block + 1):
        i = idx[near] * block + off
        want[i[:, 0], i[:, 1], i[:, 2]] = True
    w = np.argwhere(want)
    grid[want] = shape.eval((origin + w * h) @ rot.T)

    inside = grid < 0
    count = np.zeros((n, n, n), np.int8)
    for off in np.ndindex(2, 2, 2):
        count += inside[off[0] : n + off[0], off[1] : n + off[1], off[2] : n + off[2]]
    active = (count > 0) & (count < 8)
    cells = np.argwhere(active)
    ids = np.full((n, n, n), -1)
    ids[active] = np.arange(len(cells))

    pos, hits = np.zeros((len(cells), 3)), np.zeros(len(cells))
    for axis in range(3):
        o1, o2 = [a for a in range(3) if a != axis]
        for u, v in np.ndindex(2, 2):
            a = cells.copy()
            a[:, o1] += u
            a[:, o2] += v
            b = a.copy()
            b[:, axis] += 1
            fa, fb = grid[tuple(a.T)], grid[tuple(b.T)]
            cross = (fa < 0) != (fb < 0)
            t = fa[cross] / (fa[cross] - fb[cross])
            pos[cross] += a[cross] + t[:, None] * (b[cross] - a[cross])
            hits[cross] += 1
    verts = (origin + pos / hits[:, None] * h) @ rot.T

    quads = []
    for axis in range(3):
        o1, o2 = (axis + 1) % 3, (axis + 2) % 3
        lo = [slice(None)] * 3
        hi = [slice(None)] * 3
        lo[axis], hi[axis] = slice(0, n), slice(1, n + 1)
        s0, s1 = inside[tuple(lo)], inside[tuple(hi)]
        e = np.argwhere(s0 != s1)
        leaving = s0[tuple(e.T)]
        ring = []
        for du, dv in ((-1, -1), (0, -1), (0, 0), (-1, 0)):
            c = e.copy()
            c[:, o1] += du
            c[:, o2] += dv
            ring.append(ids[tuple(c.T)])
        ring = np.stack(ring, 1)
        quads.append(np.where(leaving[:, None], ring, ring[:, ::-1]))
    return verts, np.concatenate(quads)


def face_normals(verts, tris):
    return normalize(np.cross(verts[tris[:, 1]] - verts[tris[:, 0]], verts[tris[:, 2]] - verts[tris[:, 0]]))


def triangulate(verts, quads):
    d0 = np.linalg.norm(verts[quads[:, 0]] - verts[quads[:, 2]], axis=1)
    d1 = np.linalg.norm(verts[quads[:, 1]] - verts[quads[:, 3]], axis=1)
    q = np.where((d0 <= d1)[:, None], quads, np.roll(quads, -1, axis=1))
    return np.concatenate([q[:, [0, 1, 2]], q[:, [0, 2, 3]]])


def area(verts, tris):
    a, b, c = (verts[tris[:, i]] for i in range(3))
    return 0.5 * np.linalg.norm(np.cross(b - a, c - a), axis=1)


def topology(tris, nverts):
    """Returns (edge_manifold, euler, components) for a closed oriented triangle mesh."""
    half = np.concatenate([tris[:, [0, 1]], tris[:, [1, 2]], tris[:, [2, 0]]])
    key = half[:, 0].astype(np.int64) * nverts + half[:, 1]
    rev = half[:, 1].astype(np.int64) * nverts + half[:, 0]
    manifold = len(np.unique(key)) == len(key) and np.array_equal(np.sort(key), np.sort(rev))
    label = np.arange(nverts)
    while True:
        new = label.copy()
        np.minimum.at(new, half[:, 0], label[half[:, 1]])
        new = new[new]
        if np.array_equal(new, label):
            break
        label = new
    return manifold, nverts - len(half) // 2 + len(tris), len(np.unique(label))


def _relax(shape, verts, tris, rng, h, jitter):
    """Evens out triangle sizes, then jitters vertices tangentially and reprojects.

    The jitter scales with each vertex's shortest edge so that small triangles do not flip.
    """
    half = np.concatenate([tris[:, [0, 1]], tris[:, [1, 2]], tris[:, [2, 0]]])
    for it in range(4):
        total, deg = np.zeros_like(verts), np.zeros(len(verts))
        np.add.at(total, half[:, 0], verts[half[:, 1]])
        np.add.at(deg, half[:, 0], 1)
        move = 0.5 * (total / deg[:, None] - verts)
        if it == 3:
            shortest = np.full(len(verts), np.inf)
            np.minimum.at(shortest, half[:, 0], np.linalg.norm(verts[half[:, 1]] - verts[half[:, 0]], axis=1))
            move = rng.uniform(-jitter, jitter, verts.shape) * shortest[:, None]
        n = normalize(shape.gradient(verts))
        move -= np.einsum("ij,ij->i", move, n)[:, None] * n
        verts = shape.project(verts + move, iters=2, max_step=h)
    return verts


def surface_area(shape):
    """Measures area on a coarse grid, where topology errors do not matter."""
    v, q = _surface_nets(shape, np.eye(3), COARSE, EXTENT)
    return area(v, triangulate(v, q)).sum()


def mesh_shape(shape, tri_count, rng, jitter=0.2, attempts=5):
    """Meshes the shape at about tri_count triangles on a randomly rotated grid.

    Surface nets can pinch where two sheets share a cell, so a grid that gives a bad mesh is
    replaced by another random one.
    """
    why = ""
    h = np.sqrt(3.0 * surface_area(shape) / tri_count)
    for _ in range(attempts):
        rot = _random_rotation(rng)
        v, q = _surface_nets(shape, rot, h, EXTENT)
        manifold, euler, comps = topology(triangulate(v, q), len(v))
        if not manifold or comps != 1 or euler != 2:
            why = f"manifold={manifold} euler={euler} components={comps}"
            continue
        v = _relax(shape, v, triangulate(v, q), rng, h, jitter)
        tris = triangulate(v, q)
        flipped = (np.einsum("ij,ij->i", face_normals(v, tris), normalize(shape.gradient(v[tris].mean(1)))) < 0).sum()
        if flipped:
            why = f"{flipped} flipped faces"
            continue
        return v, tris
    raise RuntimeError(f"{shape.name}: no usable mesh ({why})")


DAMAGE = {
    # Lengths are in quad edges. strokes is per 1000 target quads.
    "clean": dict(strokes=0, depth=0.0, noise=0.0, warts=0),
    "light": dict(strokes=40, depth=0.15, noise=0.02, warts=0),
    "heavy": dict(strokes=60, depth=0.35, noise=0.06, warts=12),
}


def add_warts(shape, count, length, rng):
    """Returns the shape with small spheres blended on. They are excluded from the label."""
    p = shape.project(normalize(rng.normal(size=(count * 8, 3))) * rng.uniform(0.3, 1.6, (count * 8, 1)), iters=40)
    p = p[np.abs(shape.eval(p)) < 1e-4]
    # A wart must face open space and stand apart from the others, or it forms a handle.
    n = normalize(shape.gradient(p))
    p = p[shape.eval(p + 3 * length * n) > 2.5 * length]
    kept = []
    for q in p:
        if len(kept) < count and all(np.linalg.norm(q - o) > 5 * length for o in kept):
            kept.append(q)
    p = np.array(kept).reshape(-1, 3)
    size = rng.uniform(0.6, 1.1, len(p)) * length
    parts = [("detail", Ellipsoid(c, (r, r, r)), 0.5 * length) for c, r in zip(p, size)]
    return Shape(shape.name, shape.parts + parts, shape.quads)


def damage_verts(shape, verts, length, cfg, count, rng):
    """Displaces vertices along the normal with random elongated strokes and white noise."""
    n = normalize(shape.gradient(verts))
    disp = rng.normal(size=len(verts)) * cfg["noise"] * length
    for c in rng.choice(len(verts), count, replace=False) if count else ():
        t = rng.normal(size=3)
        t -= (t @ n[c]) * n[c]
        t /= np.linalg.norm(t)
        d = verts - verts[c]
        along, across = d @ t, d @ np.cross(n[c], t)
        long, wide = rng.uniform(2.0, 4.0) * length, rng.uniform(0.6, 1.1) * length
        fall = np.exp(-0.5 * ((along / long) ** 2 + (across / wide) ** 2 + ((d @ n[c]) / long) ** 2))
        # Opposite sides of a thin part must not receive the same stroke.
        fall *= (n @ n[c]) > 0
        disp += fall * rng.choice((-1, 1)) * rng.uniform(0.6, 1.0) * cfg["depth"] * length
    return verts + disp[:, None] * n
