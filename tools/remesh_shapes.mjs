// Analytic fixtures for the quad-remesh corpus (tools/remesh_corpus.mjs). A
// corpus entry names one in its `shape` block, so the exact mesh is reproducible
// from corpus.json and nothing has to be checked in.
import fs from 'fs'

/** Adds a closed cylinder around +Z: `segs` around, `rows` along the side and
 * `capRings` rings inside each cap. One cap ring is a plain triangle fan. */
function cylinder({segs, rows, capRings = 1, radius = 0.5, height = 2}) {
  const verts = [],
    faces = []
  const ring = (r, z) => {
    const first = verts.length
    for (let i = 0; i < segs; i++) {
      const a = (2 * Math.PI * i) / segs
      verts.push([r * Math.cos(a), r * Math.sin(a), z])
    }
    return first
  }
  const band = (a, b) => {
    for (let i = 0; i < segs; i++) {
      const j = (i + 1) % segs
      faces.push([a + i, a + j, b + j], [a + i, b + j, b + i])
    }
  }
  const rings = []
  for (let i = 1; i <= capRings; i++) rings.push(ring((radius * i) / capRings, -height / 2))
  for (let i = 1; i <= rows; i++) rings.push(ring(radius, -height / 2 + (height * i) / rows))
  for (let i = capRings - 1; i >= 1; i--) rings.push(ring((radius * i) / capRings, height / 2))
  for (let i = 0; i + 1 < rings.length; i++) band(rings[i], rings[i + 1])
  const bottom = verts.push([0, 0, -height / 2]) - 1,
    top = verts.push([0, 0, height / 2]) - 1
  for (let i = 0; i < segs; i++) {
    const j = (i + 1) % segs
    faces.push([bottom, rings[0] + j, rings[0] + i])
    faces.push([top, rings[rings.length - 1] + i, rings[rings.length - 1] + j])
  }
  return {verts, faces}
}

/** Adds a unit cube with `n` cells per side and alternating diagonals. */
function cube({n, size = 1}) {
  const verts = [],
    faces = [],
    ids = new Map()
  const vert = (p) => {
    const key = p.join()
    if (!ids.has(key)) ids.set(key, verts.push(p.map((x) => (x / n - 0.5) * size)) - 1)
    return ids.get(key)
  }
  for (let axis = 0; axis < 3; axis++) {
    for (const side of [0, n]) {
      for (let i = 0; i < n; i++) {
        for (let j = 0; j < n; j++) {
          const at = (a, b) => {
            const p = [0, 0, 0]
            p[axis] = side
            p[(axis + 1) % 3] = a
            p[(axis + 2) % 3] = b
            return vert(p)
          }
          let q = [at(i, j), at(i + 1, j), at(i + 1, j + 1), at(i, j + 1)]
          if (side === 0) q = q.reverse()
          const k = (i + j) % 2
          faces.push([q[k], q[k + 1], q[k + 2]], [q[k], q[k + 2], q[(k + 3) % 4]])
        }
      }
    }
  }
  return {verts, faces}
}

/** An icosahedron subdivided `levels` times and projected to a sphere. */
function sphere({levels, radius = 1}) {
  const g = (1 + Math.sqrt(5)) / 2
  const unit = (p) => {
    const l = Math.hypot(...p)
    return p.map((x) => x / l)
  }
  // prettier-ignore
  const verts = [[-1, g, 0], [1, g, 0], [-1, -g, 0], [1, -g, 0], [0, -1, g], [0, 1, g],
    [0, -1, -g], [0, 1, -g], [g, 0, -1], [g, 0, 1], [-g, 0, -1], [-g, 0, 1]].map(unit)
  // prettier-ignore
  let faces = [[0, 11, 5], [0, 5, 1], [0, 1, 7], [0, 7, 10], [0, 10, 11], [1, 5, 9], [5, 11, 4],
    [11, 10, 2], [10, 7, 6], [7, 1, 8], [3, 9, 4], [3, 4, 2], [3, 2, 6], [3, 6, 8], [3, 8, 9],
    [4, 9, 5], [2, 4, 11], [6, 2, 10], [8, 6, 7], [9, 8, 1]]
  for (let l = 0; l < levels; l++) {
    const mids = new Map()
    const mid = (a, b) => {
      const key = a < b ? `${a},${b}` : `${b},${a}`
      if (!mids.has(key)) {
        mids.set(key, verts.push(unit(verts[a].map((x, i) => x + verts[b][i]))) - 1)
      }
      return mids.get(key)
    }
    faces = faces.flatMap(([a, b, c]) => {
      const p = mid(a, b),
        q = mid(b, c),
        r = mid(c, a)
      return [
        [a, p, r],
        [b, q, p],
        [c, r, q],
        [p, q, r],
      ]
    })
  }
  return {verts: verts.map((p) => p.map((x) => x * radius)), faces}
}

/** An open wavy sheet of `n` by `n` cells with a rectangular hole. */
function sheet({n, amplitude = 0.15}) {
  const verts = [],
    faces = [],
    ids = new Map()
  const vert = (i, j) => {
    const key = i * (n + 1) + j
    if (!ids.has(key)) {
      const x = (2 * i) / n - 1,
        y = (2 * j) / n - 1
      const z = amplitude * Math.sin(3 * x) * Math.cos(2 * y)
      ids.set(key, verts.push([x, y, z]) - 1)
    }
    return ids.get(key)
  }
  const inHole = (i, j) => i >= n * 0.55 && i < n * 0.75 && j >= n * 0.3 && j < n * 0.6
  for (let i = 0; i < n; i++) {
    for (let j = 0; j < n; j++) {
      if (inHole(i, j)) continue
      const q = [vert(i, j), vert(i + 1, j), vert(i + 1, j + 1), vert(i, j + 1)]
      const k = (i + j) % 2
      faces.push([q[k], q[k + 1], q[k + 2]], [q[k], q[k + 2], q[(k + 3) % 4]])
    }
  }
  return {verts, faces}
}

/** A sphere, a cube and a cylinder of different sizes that do not touch. */
function parts() {
  const out = {verts: [], faces: []}
  const add = (m, offset) => {
    const first = out.verts.length
    for (const p of m.verts) out.verts.push(p.map((x, i) => x + offset[i]))
    for (const f of m.faces) out.faces.push(f.map((v) => v + first))
  }
  add(sphere({levels: 4, radius: 0.8}), [0, 0, 0])
  add(cube({n: 16, size: 0.6}), [1.6, 0, 0])
  add(cylinder({segs: 32, rows: 12, capRings: 4, radius: 0.2, height: 0.6}), [-1.4, 0, 0])
  return out
}

const SHAPES = {cylinder, cube, sphere, sheet, parts}

/** Builds the mesh of a corpus entry's `shape` block. Throws on an unknown kind. */
export function buildShape({kind, ...params}) {
  if (!SHAPES[kind]) throw new Error(`unknown shape kind: ${kind}`)
  return SHAPES[kind](params)
}

/** Turns [x, y, z] by `deg` degrees around the given axis. */
function rotator([ax, ay, az], deg) {
  const l = Math.hypot(ax, ay, az),
    a = (deg * Math.PI) / 180
  const k = [ax / l, ay / l, az / l],
    c = Math.cos(a),
    s = Math.sin(a)
  return (p) => {
    const d = (k[0] * p[0] + k[1] * p[1] + k[2] * p[2]) * (1 - c)
    return [
      p[0] * c + (k[1] * p[2] - k[2] * p[1]) * s + k[0] * d,
      p[1] * c + (k[2] * p[0] - k[0] * p[2]) * s + k[1] * d,
      p[2] * c + (k[0] * p[1] - k[1] * p[0]) * s + k[2] * d,
    ]
  }
}

const fmt = (p) => p.map((x) => x.toPrecision(9)).join(' ')

/** Serializes a shape as OBJ text, turned by an optional `{axis, deg}`. */
export function shapeToObj({verts, faces}, rotate) {
  const turn = rotate ? rotator(rotate.axis, rotate.deg) : (p) => p
  const lines = verts.map((p) => `v ${fmt(turn(p))}`)
  for (const f of faces) lines.push(`f ${f.map((v) => v + 1).join(' ')}`)
  return lines.join('\n') + '\n'
}

/** Rotates the positions of an OBJ's text. Drops its normals, which would no
 * longer match, and leaves everything else as it is. */
export function rotateObj(text, rotate) {
  const turn = rotator(rotate.axis, rotate.deg)
  return text
    .split(/\r?\n/)
    .filter((line) => !line.startsWith('vn '))
    .map((line) => {
      if (line.startsWith('v ')) return `v ${fmt(turn(line.split(/\s+/).slice(1, 4).map(Number)))}`
      if (line.startsWith('f ')) return line.replace(/\/[^\s]*/g, '')
      return line
    })
    .join('\n')
}

/** Writes a corpus entry's generated or rotated input and returns its path. */
export function writeFixture(entry, sourcePath, outPath) {
  const text = entry.shape
    ? shapeToObj(buildShape(entry.shape), entry.rotate)
    : rotateObj(fs.readFileSync(sourcePath, 'utf-8'), entry.rotate)
  fs.writeFileSync(outPath, text)
  return outPath
}
