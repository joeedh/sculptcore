"""Implicit shapes with a known cross field.

A Shape is an ordered list of parts folded together with a smooth minimum. Every evaluation
takes an (N, 3) array. The cross field comes from the Hessian of the implicit function, so
it needs no mesh.
"""

import numpy as np


def _dot(a, b):
    return np.einsum("ij,ij->i", a, b)


def normalize(a):
    return a / np.maximum(np.linalg.norm(a, axis=1, keepdims=True), 1e-30)


# ---------------------------------------------------------------- primitives


class Loft:
    """Envelope of spheres whose center and radius are Bezier curves of one parameter.

    The cross sections of this surface are lines of curvature, so the principal directions run
    exactly along and around the limb.
    """

    def __init__(self, points, radii, samples=24):
        self.c = self._power_basis(np.asarray(points, float))
        self.r = self._power_basis(np.asarray(radii, float)[:, None])
        self.samples = samples

    @staticmethod
    def _power_basis(ctrl):
        from math import comb

        n = len(ctrl) - 1
        out = np.zeros_like(ctrl)
        for j in range(n + 1):
            for i in range(j + 1):
                out[j] += comb(n, j) * comb(j, i) * (-1) ** (i + j) * ctrl[i]
        return out

    @staticmethod
    def _eval(coef, t, order=0):
        for _ in range(order):
            coef = coef[1:] * np.arange(1, len(coef))[:, None] if len(coef) > 1 else coef * 0
        out = np.zeros((len(t), coef.shape[1]))
        for row in coef[::-1]:
            out = out * t[:, None] + row
        return out

    def __call__(self, p, cutoff=None):
        """Distance at p. Points whose value must exceed cutoff only get an upper estimate."""
        ts = np.linspace(0, 1, self.samples)
        cs, rs = self._eval(self.c, ts), self._eval(self.r, ts)[:, 0]
        d = np.sqrt(np.maximum((p**2).sum(1)[:, None] - 2 * p @ cs.T + (cs**2).sum(1), 0)) - rs
        best = np.argmin(d, axis=1)
        out = d[np.arange(len(p)), best]
        if cutoff is None:
            return self._refine(p, ts[best], out)
        # Between samples the value drops by at most the curve's travel plus its radius change.
        slack = (np.linalg.norm(np.diff(cs, axis=0), axis=1) + np.abs(np.diff(rs))).max()
        near = out - slack < cutoff
        out[near] = self._refine(p[near], ts[best[near]], out[near])
        return out

    def _refine(self, p, t, sampled):
        step_cap = 1.0 / (self.samples - 1)
        for _ in range(7):
            q = p - self._eval(self.c, t)
            c1, c2 = self._eval(self.c, t, 1), self._eval(self.c, t, 2)
            r1, r2 = self._eval(self.r, t, 1)[:, 0], self._eval(self.r, t, 2)[:, 0]
            m = np.maximum(np.linalg.norm(q, axis=1), 1e-12)
            qc = _dot(q, c1)
            g = -qc / m - r1
            h = (_dot(c1, c1) - _dot(q, c2)) / m - qc**2 / m**3 - r2
            step = np.where(h > 1e-9, g / np.where(h > 1e-9, h, 1), np.sign(g) * step_cap)
            t = np.clip(t - np.clip(step, -step_cap, step_cap), 0, 1)
        refined = np.linalg.norm(p - self._eval(self.c, t), axis=1) - self._eval(self.r, t)[:, 0]
        # Newton can diverge near the medial axis, where the sampled minimum is good enough.
        return np.minimum(refined, sampled)


class Ellipsoid:
    """Ellipsoid as a first-order distance estimate. The zero set is exact."""

    def __init__(self, center, radii):
        self.center, self.radii = np.asarray(center, float), np.asarray(radii, float)

    def __call__(self, p):
        q = (p - self.center) / self.radii
        k0 = np.linalg.norm(q, axis=1)
        k1 = np.maximum(np.linalg.norm(q / self.radii, axis=1), 1e-12)
        return k0 * (k0 - 1) / k1


class RoundBox:
    def __init__(self, center, half, radius):
        self.center, self.half, self.radius = np.asarray(center, float), np.asarray(half, float), radius

    def __call__(self, p):
        q = np.abs(p - self.center) - (self.half - self.radius)
        return np.linalg.norm(np.maximum(q, 0), axis=1) + np.minimum(q.max(1), 0) - self.radius


def smin(a, b, k):
    """Cubic smooth minimum. It is C2, so curvature stays continuous across the blend."""
    h = np.maximum(k - np.abs(a - b), 0) / k
    return np.minimum(a, b) - h**3 * k / 6


# ---------------------------------------------------------------- shapes


class Shape:
    """Parts are (op, primitive, blend). Ops are "add", "detail" and "open".

    "detail" parts belong to the surface but not to the label. "open" parts are carved out, and
    the label runs in rings around their axis.
    """

    def __init__(self, name, parts, quads):
        self.name, self.parts, self.quads = name, parts, quads

    def __call__(self, p, label=False):
        out = None
        for op, prim, k in self.parts:
            if label and op == "detail":
                continue
            # A smooth minimum ignores an operand more than k above the other.
            cull = op != "open" and out is not None and isinstance(prim, Loft)
            d = prim(p, out + k) if cull else prim(p)
            if out is None:
                out = d
            elif op == "open":
                out = -smin(-out, d, k)
            else:
                out = smin(out, d, k)
        return out

    def eval(self, p, label=False, chunk=20000):
        if not len(p):
            return np.zeros(0)
        return np.concatenate([self(p[i : i + chunk], label) for i in range(0, len(p), chunk)])

    def gradient(self, p, label=False, h=1e-4):
        g = np.empty_like(p)
        for i in range(3):
            e = np.zeros(3)
            e[i] = h
            g[:, i] = (self.eval(p + e, label) - self.eval(p - e, label)) / (2 * h)
        return g

    def hessian(self, p, label=False, h=2e-3):
        f0 = self.eval(p, label)
        out = np.empty((len(p), 3, 3))
        e = np.eye(3) * h
        for i in range(3):
            fp, fm = self.eval(p + e[i], label), self.eval(p - e[i], label)
            out[:, i, i] = (fp - 2 * f0 + fm) / h**2
            for j in range(i):
                mixed = (
                    self.eval(p + e[i] + e[j], label)
                    - self.eval(p + e[i] - e[j], label)
                    - self.eval(p - e[i] + e[j], label)
                    + self.eval(p - e[i] - e[j], label)
                ) / (4 * h**2)
                out[:, i, j] = out[:, j, i] = mixed
        return out

    def project(self, p, label=False, iters=8, max_step=0.05, tol=1e-7):
        """Moves points onto the surface by Newton steps along the gradient."""
        p, active = p.copy(), np.arange(len(p))
        for _ in range(iters):
            f = self.eval(p[active], label)
            active, f = active[np.abs(f) > tol], f[np.abs(f) > tol]
            if not len(active):
                break
            g = self.gradient(p[active], label)
            step = (f / np.maximum(_dot(g, g), 1e-6))[:, None] * g
            n = np.linalg.norm(step, axis=1, keepdims=True)
            p[active] -= step * np.minimum(1, max_step / np.maximum(n, 1e-30))
        return p

    def cross_field(self, p, length):
        """Ground-truth direction and confidence at the label surface nearest each point.

        length is the quad edge length. Confidence is the relative curvature gap, scaled down
        where that gap bends the surface by little over a few quads.
        """
        q = self.project(p, label=True)
        g = self.gradient(q, label=True)
        size = np.linalg.norm(g, axis=1)
        n = g / size[:, None]
        a = normalize(np.cross(n, np.where(np.abs(n[:, :1]) < 0.8, [[1.0, 0, 0]], [[0, 1.0, 0]])))
        frame = np.stack([a, np.cross(n, a)], axis=1)
        shape_op = frame @ self.hessian(q, label=True) @ frame.transpose(0, 2, 1) / size[:, None, None]
        k, v = np.linalg.eigh(shape_op)
        direction = np.einsum("ni,nij->nj", v[:, :, 0], frame)
        gap = k[:, 1] - k[:, 0]
        conf = gap / np.maximum(np.abs(k).sum(1), 1e-9) * np.clip(gap * length * 10, 0, 1)
        # A failed projection (on the medial axis, for example) carries no label.
        conf[np.abs(self.eval(q, label=True)) > 1e-3] = 0

        for op, prim, blend in self.parts:
            if op != "open":
                continue
            # The rim band is where the carving primitive's surface is near.
            axis = normalize(prim.axis[None])[0]
            radial = q - prim.center
            radial = radial - (radial @ axis)[:, None] * axis
            reach = np.linalg.norm(radial / prim.radii.max(), axis=1)
            ring = np.cross(n, radial)
            in_band = (np.abs(prim(q)) < blend + 1.5 * length) & (reach > 0.35)
            usable = in_band & (np.linalg.norm(ring, axis=1) > 0.3 * np.linalg.norm(radial, axis=1))
            direction[usable] = normalize(ring[usable])
            conf[usable] = 1.0
        return direction, np.clip(conf, 0, 1), n, q


def _opening(center, radii, axis):
    e = Ellipsoid(center, radii)
    e.axis = np.asarray(axis, float)
    return e


def limb():
    return Shape(
        "limb",
        [("add", Loft([(-1.3, 0, 0), (-0.5, 0.2, 0), (0.5, 0.9, 0.2), (0.7, -1.2, 0.3)], [0.36, 0.26, 0.34, 0.2]), 0.1)],
        1200,
    )


def branch():
    return Shape(
        "branch",
        [
            ("add", Loft([(0, -1.5, 0), (0, 0, 0)], [0.42, 0.4]), 0.1),
            ("add", Loft([(0, 0, 0), (0.5, 0.5, 0), (0.9, 1.5, 0.2)], [0.38, 0.32, 0.28]), 0.35),
            ("add", Loft([(0, 0, 0), (-0.6, 0.4, 0), (-1.2, 1.1, -0.2)], [0.36, 0.3, 0.24]), 0.35),
        ],
        1600,
    )


def hand():
    parts = [
        ("add", Ellipsoid((0, 0, 0), (0.52, 0.58, 0.24)), 0.1),
        ("add", Loft([(0, -0.3, 0), (0, -1.2, 0)], [0.24, 0.27]), 0.3),
        ("add", Loft([(-0.25, -0.2, 0.02), (-0.75, 0.0, 0.1), (-0.85, 0.5, 0.15)], [0.17, 0.15, 0.11]), 0.2),
    ]
    for x, dx, top in ((-0.39, -0.26, 1.15), (-0.13, -0.08, 1.38), (0.13, 0.1, 1.3), (0.38, 0.3, 1.0)):
        parts.append(
            ("add", Loft([(x, 0.3, 0), (x + dx * 0.5, 0.75, 0.04), (x + dx, top, -0.04)], [0.105, 0.095, 0.075]), 0.1)
        )
    return Shape("hand", parts, 4000)


def head():
    return Shape(
        "head",
        [
            ("add", Ellipsoid((0, 0.1, 0), (0.72, 0.85, 0.82)), 0.1),
            ("add", Ellipsoid((0, -0.5, 0.25), (0.42, 0.42, 0.48)), 0.35),
            ("add", Loft([(0, -0.4, -0.15), (0, -1.4, -0.25)], [0.36, 0.42]), 0.25),
            ("add", Loft([(0, 0.15, 0.78), (0, -0.14, 0.93)], [0.07, 0.13]), 0.15),
            ("open", _opening((0.28, 0.16, 0.82), (0.17, 0.12, 0.17), (0.25, 0, 1)), 0.08),
            ("open", _opening((-0.28, 0.16, 0.82), (0.17, 0.12, 0.17), (-0.25, 0, 1)), 0.08),
            ("open", _opening((0, -0.47, 0.76), (0.22, 0.09, 0.16), (0, 0, 1)), 0.07),
        ],
        4000,
    )


def humanoid():
    parts = [
        ("add", Loft([(0, -0.1, 0), (0, 0.35, 0.05), (0, 0.95, 0)], [0.3, 0.2, 0.3]), 0.1),
        ("add", Loft([(0, 0.95, 0), (0, 1.4, 0.02)], [0.13, 0.12]), 0.2),
        ("add", Ellipsoid((0, 1.62, 0.04), (0.23, 0.3, 0.26)), 0.12),
    ]
    for s in (-1, 1):
        parts += [
            ("add", Loft([(s * 0.22, 0.95, 0), (s * 0.75, 0.95, -0.05), (s * 1.3, 0.55, 0.1)], [0.16, 0.12, 0.085]), 0.15),
            ("add", Ellipsoid((s * 1.4, 0.47, 0.12), (0.14, 0.1, 0.1)), 0.08),
            ("add", Loft([(s * 0.2, -0.15, 0), (s * 0.34, -0.9, 0.08), (s * 0.4, -1.6, -0.02)], [0.21, 0.15, 0.1]), 0.15),
            ("add", Loft([(s * 0.4, -1.66, -0.06), (s * 0.45, -1.7, 0.28)], [0.1, 0.085]), 0.08),
        ]
    return Shape("humanoid", parts, 5000)


SHAPES = {f.__name__: f for f in (limb, branch, hand, head, humanoid)}
