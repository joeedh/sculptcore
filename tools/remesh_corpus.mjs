#!/usr/bin/env node
// Quad-remesh corpus batch runner (Tier 0c, plans/quad-remeshing/filtering-tiers-0-4.md).
//
// Runs remesh_cli over every available asset in tests/corpus/corpus.json and
// aggregates their manifests into a metrics table so each tier's review gate has
// a baseline to diff against. Every asset is run at each of the corpus'
// `target_scales`, because a run is a discontinuous function of its target and one
// result says little about a change. Three artifacts per run:
//   metrics.csv  — one row per asset and target scale, the DETERMINISTIC quality
//                  columns only (no timestamps / paths / durations); fixed seed ->
//                  identical file, so this is the thing to diff run-over-run.
//   medians.csv  — one row per asset: the median, minimum and maximum over its
//                  target scales. Compare these between changes.
//   results.json — the full per-run manifest (incl. durations + the min-angle
//                  histogram) for deep inspection.
//
// Assets that can't be resolved (the `available:false` placeholders, or a path
// that isn't checked in) are SKIPPED with a logged reason — never silently
// dropped, so the table never reads as "covered everything" when it didn't.
//
// Usage:
//   node tools/remesh_corpus.mjs [--corpus <json>] [--cli <exe>] [--out <dir>]
//                                [--seed <uint>] [--list] [--only name,name]
//                                [--target-scales <f,f,...>] [--jobs <n>]
//                                [--triage] [--triage-weld-rel <f>]
//                                [--triage-min-component-frac <f>]
//
// Triage defaults ON in the engine (review gate 1), so a plain run already
// triages. The --triage* flags force/tune it explicitly on EVERY asset
// (per-asset corpus.json `params` still override); pass `--triage-weld-rel` etc.
// to sweep tolerances, or a per-asset `params.triage=0` to A/B a single asset.
import fs from 'fs'
import path from 'path'
import child_process from 'child_process'
import {fileURLToPath} from 'url'
import {writeFixture} from './remesh_shapes.mjs'

const here = path.dirname(fileURLToPath(import.meta.url))
const ROOT = path.resolve(here, '..') // sculptcore/

const DEFAULTS = {
  corpus                : path.join(ROOT, 'tests', 'corpus', 'corpus.json'),
  cli: path.join(
    ROOT,
    'build',
    'native',
    'source',
    'remesh',
    'cli',
    process.platform === 'win32' ? 'remesh_cli.exe' : 'remesh_cli'
  ),
  assetsDir             : path.join(ROOT, 'tests', 'assets'),
  out                   : path.join(ROOT, 'tests', 'remesher-results', 'corpus'),
  seed                  : null, // null => take from corpus.json
  targetScales          : null, // null => take from corpus.json
  jobs                  : 1,
  triage                : false, // apply Tier-1 triage to every asset
  triageWeldRel         : null, // null => CLI default
  triageMinComponentFrac: null,
  curvatureSmoothIters  : null, // Tier-2a: null => CLI default (0, no smoothing)
  curvatureSmoothLambda : null,
  autoDensity           : null, // Tier-3a: null => CLI default (off)
  densityMin            : null,
  densityMax            : null,
  fitDensity            : null, // null => CLI default (off)
  fitDensityDetail      : null,
  densityGradation      : null, // Tier-3b: null => CLI default (0, off)
  densityGradationIters : null,
  preset                : null, // Tier-8b: null => no preset (CLI defaults)
}

function parseArgs(argv) {
  const a = {...DEFAULTS, list: false, only: null}
  for (let i = 2; i < argv.length; i++) {
    const k = argv[i]
    const next = () => {
      if (i + 1 >= argv.length) {
        console.error(`missing value for ${k}`)
        process.exit(2)
      }
      return argv[++i]
    }
    if (k === '--corpus') a.corpus = path.resolve(next())
    else if (k === '--cli') a.cli = path.resolve(next())
    else if (k === '--out') a.out = path.resolve(next())
    else if (k === '--assets') a.assetsDir = path.resolve(next())
    else if (k === '--seed') a.seed = parseInt(next(), 10)
    else if (k === '--target-scales') {
      a.targetScales = next().split(',').map(Number)
      if (!a.targetScales.every((f) => f > 0)) {
        console.error('--target-scales takes positive numbers')
        process.exit(2)
      }
    } else if (k === '--jobs') a.jobs = Math.max(1, parseInt(next(), 10) || 1)
    else if (k === '--only')
      a.only = next()
        .split(',')
        .map((s) => s.trim())
        .filter(Boolean)
    else if (k === '--triage') a.triage = true
    else if (k === '--triage-weld-rel') a.triageWeldRel = parseFloat(next())
    else if (k === '--triage-min-component-frac') a.triageMinComponentFrac = parseFloat(next())
    else if (k === '--curvature-smooth-iters') a.curvatureSmoothIters = parseInt(next(), 10)
    else if (k === '--curvature-smooth-lambda') a.curvatureSmoothLambda = parseFloat(next())
    else if (k === '--auto-density') a.autoDensity = next() !== '0'
    else if (k === '--density-min') a.densityMin = parseFloat(next())
    else if (k === '--density-max') a.densityMax = parseFloat(next())
    else if (k === '--fit-density') a.fitDensity = next() !== '0'
    else if (k === '--fit-density-detail') a.fitDensityDetail = parseFloat(next())
    else if (k === '--density-gradation') a.densityGradation = parseFloat(next())
    else if (k === '--density-gradation-iters') a.densityGradationIters = parseInt(next(), 10)
    else if (k === '--quant-direct') a.quantDirect = next() !== '0'
    else if (k === '--inj-iters') a.injIters = parseInt(next(), 10)
    else if (k === '--seam-relax-iters') a.seamRelaxIters = parseInt(next(), 10)
    else if (k === '--local-untangle-iters') a.localUntangleIters = parseInt(next(), 10)
    else if (k === '--cone-lattice') a.coneLattice = next() !== '0'
    else if (k === '--cone-lock-plus2') a.coneLockPlus2 = next() !== '0'
    else if (k === '--quant-eliminate') a.quantEliminate = next() !== '0'
    else if (k === '--lattice-round') a.latticeRound = next() !== '0'
    else if (k === '--ring-stretch') a.ringStretch = Number(next())
    else if (k === '--cap-odd') a.capOdd = next() !== '0'
    else if (k === '--field-keep-targets') a.fieldKeepTargets = next() !== '0'
    else if (k === '--field-feature-length') a.fieldFeatureLength = parseFloat(next())
    else if (k === '--crease-weight') a.creaseWeight = parseFloat(next())
    else if (k === '--curvature-weight') a.curvatureWeight = parseFloat(next())
    else if (k === '--singularity-cancel-max-sep') a.cancelMaxSep = parseFloat(next())
    else if (k === '--preset') a.preset = next()
    else if (k === '--list') a.list = true
    else if (k === '--help' || k === '-h') {
      usage()
      process.exit(0)
    } else {
      console.error(`unknown arg ${k}`)
      usage()
      process.exit(2)
    }
  }
  return a
}

function usage() {
  console.log(`remesh_corpus.mjs — batch-run remesh_cli over the corpus
  --corpus <json>   corpus list (default tests/corpus/corpus.json)
  --cli <exe>       remesh_cli binary (default build/native/.../remesh_cli)
  --out <dir>       output dir for metrics.csv + results.json
  --assets <dir>    base dir for relative asset names (default tests/assets)
  --seed <uint>     override the corpus-wide determinism seed
  --only a,b,c      run only the named assets
  --target-scales <f,f,...>  multiples of each asset's quad count to run
                    (default: the corpus' target_scales)
  --jobs <n>        runs at the same time, one thread each (default 1, all cores)
  --triage          apply Tier-1 input triage to every asset
  --triage-weld-rel <f>            triage weld tol (frac of bbox diag)
  --triage-min-component-frac <f>  triage drop-component threshold
  --curvature-smooth-iters <int>   Tier-2a curvature tensor Jacobi sweeps
  --curvature-smooth-lambda <f>    Tier-2a per-sweep blend 0..1
  --auto-density <0|1>             Tier-3a curvature-driven sizing field
  --density-min <f>                Tier-3a density clamp floor
  --density-max <f>                Tier-3a density clamp ceiling
  --fit-density <0|1>              fit quad sizes to the cross field
  --fit-density-detail <f>         pull of fitted sizes toward the detail size
  --density-gradation <f>          Tier-3b bound size growth rate (0=off)
  --density-gradation-iters <int>  Tier-3b limiter sweep cap
  --quant-direct <0|1>             M5 one-shot DIRECT rounding (miq.md Q4)
  --inj-iters <int>                M5 injectivity stiffening rounds (-1 = default)
  --seam-relax-iters <int>         M5 Tier-1b seam relaxation rounds (-1 = default)
  --local-untangle-iters <int>     M5 Tier-3 local untangle steps (-1 = default)
  --field-keep-targets <0|1>       keep curvature/crease pull after the field solve
  --field-feature-length <f>       curvature/crease hold length in quad edges (0 off)
  --crease-weight <f>              pull of a sharp edge with a feature length
  --curvature-weight <f>           curvature pull
  --cone-lattice <0|1>             M5 cone locks to Z^2 (quad-cone-lattice plan)
  --cone-lock-plus2 <0|1>          also lock index +2 cones
  --quant-eliminate <0|1>          M5 closure elimination (round free unknowns only)
  --lattice-round <0|1>            round those unknowns together (implies elimination)
  --ring-stretch <float>           stretch allowed to close winding strips (0 = off)
  --cap-odd <0|1>                  M6 odd-rim cap (Tier-6 default A/B)
  --singularity-cancel-max-sep <f>  Tier-5 pair-separation gate, quad-edge units
  --preset <name>                  Tier-8b preset bundle for every asset
                                   (per-asset corpus.json params still override)
  --list            list the corpus and resolution status, then exit`)
}

// Resolve an asset reference to an existing absolute path, or null.
function resolveAsset(asset, assetsDir) {
  if (path.isAbsolute(asset) && fs.existsSync(asset)) return asset
  if (fs.existsSync(asset)) return path.resolve(asset)
  const inAssets = path.join(assetsDir, asset)
  if (fs.existsSync(inAssets)) return inAssets
  return null
}

// The deterministic columns (the diff-stable table). Drawn from the manifest's
// input/output/validation/run blocks; volatile fields (timestamp, paths,
// durations) are intentionally excluded so a fixed seed reproduces the file.
const COLUMNS = [
  ['name', (m) => m.__name],
  ['target_scale', (m) => m.__scale],
  ['category', (m) => m.__category],
  ['success', (m) => m.run.success],
  ['failure_reason', (m) => m.run.failure_reason],
  ['in_verts', (m) => m.input.verts],
  ['in_faces', (m) => m.input.faces],
  ['in_components', (m) => m.input.components],
  ['in_holes', (m) => m.input.holes],
  ['in_manifold', (m) => m.input.manifold],
  ['out_verts', (m) => m.output.verts],
  ['out_faces', (m) => m.output.faces],
  ['out_quads', (m) => m.output.quads],
  ['out_tris', (m) => m.output.tris],
  ['out_ngons', (m) => m.output.ngons],
  ['all_quad', (m) => m.validation.all_quad],
  ['manifold', (m) => m.validation.manifold],
  ['euler', (m) => m.validation.euler],
  ['consistent_winding', (m) => m.validation.consistent_winding],
  ['non_manifold_edges', (m) => m.validation.non_manifold_edges],
  ['boundary_edges', (m) => m.validation.boundary_edges],
  ['degenerate_faces', (m) => m.validation.degenerate_faces],
  ['inverted_faces', (m) => m.validation.inverted_faces],
  ['irregular_interior', (m) => m.validation.irregular_interior_verts],
  ['interior_verts', (m) => m.validation.interior_vert_count],
  ['regular_frac', (m) => m.validation.regular_interior_frac],
  ['components', (m) => m.validation.component_count],
  ['holes', (m) => m.validation.boundary_loop_count],
  ['bnd_dev_mean', (m) => m.validation.boundary_dev_mean ?? -1],
  ['bnd_dev_max', (m) => m.validation.boundary_dev_max ?? -1],
  // Edge-flow columns: strips, distance from the input, edge direction against the
  // asset's reference quad mesh, and the field against its own targets.
  ['quad_strips', (m) => m.validation.quad_strips ?? -1],
  ['longest_strip_frac', (m) => m.validation.longest_strip_frac ?? -1],
  ['crossed_twice_frac', (m) => m.validation.crossed_twice_frac ?? -1],
  ['input_dist_mean', (m) => m.validation.input_dist_mean ?? -1],
  ['input_dist_max', (m) => m.validation.input_dist_max ?? -1],
  ['ref_angle_mean', (m) => m.validation.reference_angle_mean ?? -1],
  ['ref_angle_over20', (m) => m.validation.reference_angle_over20 ?? -1],
  ['ref_covered', (m) => m.validation.reference_covered ?? -1],
  ['field_agreement_solve', (m) => m.run.field_agreement_solve ?? 0],
  ['field_agreement_final', (m) => m.run.field_agreement_final ?? 0],
  ['max_comp_irregular', (m) => m.validation.max_component_irregular],
  ['max_area_ratio', (m) => m.validation.max_adjacent_area_ratio],
  ['max_edge_ratio', (m) => m.validation.max_adjacent_edge_ratio],
  ['min_angle', (m) => m.validation.min_interior_angle],
  ['param_folds', (m) => m.validation.parametrization_folds],
  ['num_singularities', (m) => m.run.num_singularities],
  ['index_sum', (m) => m.run.index_sum],
  ['field_eigen', (m) => m.run.field_solved_eigen],
  ['quantize_feasible', (m) => m.run.quantize_feasible],
  ['quantize_residual', (m) => m.run.quantize?.residual ?? -1],
  ['cone_residual', (m) => m.run.quantize?.max_cone_residual ?? -1],
  ['spiral_isolines', (m) => m.validation.spiral_isolines],
  ['open_isolines', (m) => m.validation.open_isolines],
  ['closed_isolines', (m) => m.validation.closed_isolines],
  // Tier-1 triage counts (manifest "triage" block; absent on pre-Tier-1 runs).
  ['triage_ran', (m) => m.triage?.ran ?? false],
  ['triage_welded', (m) => m.triage?.welded_verts ?? 0],
  ['triage_degenerate', (m) => m.triage?.removed_degenerate_faces ?? 0],
  ['triage_dup_faces', (m) => m.triage?.removed_duplicate_faces ?? 0],
  ['triage_wire_edges', (m) => m.triage?.removed_wire_edges ?? 0],
  ['triage_components', (m) => m.triage?.removed_components ?? 0],
  ['triage_comp_verts', (m) => m.triage?.removed_component_verts ?? 0],
  ['triage_nm_edges', (m) => m.triage?.non_manifold_edges ?? 0],
  ['triage_nm_verts', (m) => m.triage?.non_manifold_verts ?? 0],
  // Tier-6 policy counters (hole fill, per-component runs, thin-sheet detect).
  ['holes_filled', (m) => m.triage?.input_holes_filled ?? 0],
  ['holes_kept', (m) => m.triage?.input_holes_kept ?? 0],
  ['thin_frac', (m) => m.triage?.thin_area_frac ?? 0],
  ['thin_sheet', (m) => m.triage?.thin_sheet ?? false],
  ['comp_total', (m) => m.run.components_total ?? 0],
  ['comp_remeshed', (m) => m.run.components_remeshed ?? 0],
]

function csvCell(v) {
  if (typeof v === 'boolean') return v ? '1' : '0'
  if (typeof v === 'number') return Number.isInteger(v) ? String(v) : v.toPrecision(6)
  const s = String(v ?? '')
  return /[",\n]/.test(s) ? `"${s.replace(/"/g, '""')}"` : s
}

// Columns summarized over the target scales.
const MEDIAN_COLUMNS = [
  'out_quads',
  'irregular_interior',
  'num_singularities',
  'crossed_twice_frac',
  'longest_strip_frac',
  'ref_angle_mean',
  'field_agreement_solve',
  'field_agreement_final',
  'input_dist_mean',
  'param_folds',
  'inverted_faces',
  'holes',
]

/** Summarizes one asset's runs as a table row, over the runs that gave a mesh. */
function medianRow(name, runs) {
  const made = runs.filter((m) => m.run.success)
  const feasible = runs.filter((m) => m.run.quantize_feasible).length
  const cells = [name, runs.length, made.length, feasible]
  for (const col of MEDIAN_COLUMNS) {
    const fn = COLUMNS.find((c) => c[0] === col)[1]
    const v = made.map(fn).sort((a, b) => a - b)
    const mid = v.length >> 1
    const median = v.length % 2 ? v[mid] : (v[mid - 1] + v[mid]) / 2
    cells.push(...(v.length ? [median, v[0], v[v.length - 1]] : ['', '', '']))
  }
  return cells
}

const MEDIAN_HEADER = ['name', 'runs', 'with_mesh', 'feasible'].concat(
  MEDIAN_COLUMNS.flatMap((c) => [c, `${c}_min`, `${c}_max`])
)

/** Starts one remesh_cli run. Resolves to its exit code, output and manifest path. */
function runOne(cli, asset, name, outdir, seed, params, singleThread) {
  const args = ['--input', asset, '--name', name, '--outdir', outdir, '--seed', String(seed)]
  for (const [k, v] of Object.entries(params)) {
    if (k === 'seed') continue // seed is the runner's job
    args.push(`--${k}`, String(v))
  }
  const env = singleThread
    ? {...process.env, OMP_NUM_THREADS: '1', OPENBLAS_NUM_THREADS: '1'}
    : process.env
  return new Promise((resolve) => {
    const child = child_process.spawn(cli, args, {env, stdio: ['ignore', 'pipe', 'pipe']})
    let stdout = '',
      stderr = ''
    child.stdout.on('data', (d) => (stdout += d))
    child.stderr.on('data', (d) => (stderr += d))
    child.on('error', (e) => resolve({code: -1, stderr: String(e), manifestPath: null}))
    child.on('close', (code) => {
      let manifestPath = null
      for (const line of stdout.split(/\r?\n/)) {
        if (line.startsWith('MANIFEST ')) manifestPath = line.slice('MANIFEST '.length).trim()
      }
      resolve({code, stderr, manifestPath})
    })
  })
}

/** Calls `fn` on every item with at most `jobs` calls pending. */
async function forEachLimited(items, jobs, fn) {
  let next = 0
  const worker = async () => {
    while (next < items.length) {
      const i = next++
      await fn(items[i], i)
    }
  }
  await Promise.all(Array.from({length: Math.min(jobs, items.length)}, worker))
}

/** True when the entry's input is generated or turned rather than read as it is. */
const isFixture = (a) => !!(a.shape || a.rotate)

async function main() {
  const args = parseArgs(process.argv)
  if (!fs.existsSync(args.corpus)) {
    console.error(`corpus not found: ${args.corpus}`)
    process.exit(1)
  }
  const corpus = JSON.parse(fs.readFileSync(args.corpus, 'utf-8'))
  const seed = args.seed != null ? args.seed : corpus.seed ?? 1
  const scales = args.targetScales ?? corpus.target_scales ?? [1]
  let assets = corpus.assets || []
  if (args.only) assets = assets.filter((a) => args.only.includes(a.name))

  // Deterministic order: sort by name so the table is stable regardless of JSON
  // key order or --only ordering.
  assets = assets.slice().sort((a, b) => (a.name < b.name ? -1 : a.name > b.name ? 1 : 0))

  if (args.list) {
    for (const a of assets) {
      const resolved = a.available !== false && (a.shape || resolveAsset(a.asset, args.assetsDir))
      const status = a.available === false ? 'placeholder' : resolved ? 'ready' : 'MISSING'
      const source = a.shape ? `shape:${a.shape.kind}` : a.asset
      console.log(`${a.name.padEnd(22)} ${String(a.category).padEnd(20)} ${status}\t${source}`)
    }
    return
  }

  if (!fs.existsSync(args.cli)) {
    console.error(`remesh_cli not found: ${args.cli}\n  build it: node make.mjs build native`)
    process.exit(1)
  }
  fs.mkdirSync(args.out, {recursive: true})

  // Triage flags applied to every asset (keys are CLI flag names; --triage takes
  // a 0|1 value). Per-asset corpus.json `params` override these (last-wins).
  const globalParams = {}
  if (args.triage) globalParams['triage'] = 1
  if (args.triageWeldRel != null) globalParams['triage-weld-rel'] = args.triageWeldRel
  if (args.triageMinComponentFrac != null) globalParams['triage-min-component-frac'] = args.triageMinComponentFrac
  if (args.curvatureSmoothIters != null) globalParams['curvature-smooth-iters'] = args.curvatureSmoothIters
  if (args.curvatureSmoothLambda != null) globalParams['curvature-smooth-lambda'] = args.curvatureSmoothLambda
  if (args.autoDensity != null) globalParams['auto-density'] = args.autoDensity ? 1 : 0
  if (args.densityMin != null) globalParams['density-min'] = args.densityMin
  if (args.densityMax != null) globalParams['density-max'] = args.densityMax
  if (args.fitDensity != null) globalParams['fit-density'] = args.fitDensity ? 1 : 0
  if (args.fitDensityDetail != null) globalParams['fit-density-detail'] = args.fitDensityDetail
  if (args.densityGradation != null) globalParams['density-gradation'] = args.densityGradation
  if (args.densityGradationIters != null) globalParams['density-gradation-iters'] = args.densityGradationIters
  if (args.quantDirect != null) globalParams['quant-direct'] = args.quantDirect ? 1 : 0
  if (args.injIters != null) globalParams['inj-iters'] = args.injIters
  if (args.seamRelaxIters != null) globalParams['seam-relax-iters'] = args.seamRelaxIters
  if (args.localUntangleIters != null) globalParams['local-untangle-iters'] = args.localUntangleIters
  if (args.fieldKeepTargets != null) globalParams['field-keep-targets'] = args.fieldKeepTargets ? 1 : 0
  if (args.fieldFeatureLength != null) globalParams['field-feature-length'] = args.fieldFeatureLength
  if (args.creaseWeight != null) globalParams['crease-weight'] = args.creaseWeight
  if (args.curvatureWeight != null) globalParams['curvature-weight'] = args.curvatureWeight
  if (args.coneLattice != null) globalParams['cone-lattice'] = args.coneLattice ? 1 : 0
  if (args.coneLockPlus2 != null) globalParams['cone-lock-plus2'] = args.coneLockPlus2 ? 1 : 0
  if (args.quantEliminate != null) globalParams['quant-eliminate'] = args.quantEliminate ? 1 : 0
  if (args.latticeRound != null) globalParams['lattice-round'] = args.latticeRound ? 1 : 0
  if (args.ringStretch != null) globalParams['ring-stretch'] = args.ringStretch
  if (args.capOdd != null) globalParams['cap-odd'] = args.capOdd ? 1 : 0
  if (args.cancelMaxSep != null) globalParams['singularity-cancel-max-sep'] = args.cancelMaxSep
  // The CLI applies --preset in a pre-scan, so flag order is irrelevant:
  // per-asset corpus.json params override the preset regardless of position.
  if (args.preset != null) globalParams['preset'] = args.preset

  const skipped = []
  const skip = (name, reason) => {
    skipped.push({name, reason})
    console.log(`SKIP ${name} — ${reason}`)
  }
  const runs = []
  for (const a of assets) {
    if (a.available === false) {
      skip(a.name, 'placeholder (available:false)')
      continue
    }
    let input = a.shape ? null : resolveAsset(a.asset, args.assetsDir)
    if (!input && !a.shape) {
      skip(a.name, `asset not found: ${a.asset}`)
      continue
    }
    const params = {...globalParams, ...(a.params || {})}
    if (a.reference) {
      params.reference = resolveAsset(a.reference, args.assetsDir)
      if (!params.reference) {
        skip(a.name, `reference not found: ${a.reference}`)
        continue
      }
    }
    if (isFixture(a)) input = writeFixture(a, input, path.join(args.out, `input_${a.name}.obj`))
    for (const scale of scales) runs.push({asset: a, input, params, scale})
  }

  // Filled by index, so the tables keep their order however the runs finish.
  const manifests = new Array(runs.length).fill(null)
  await forEachLimited(runs, args.jobs, async ({asset: a, input, params, scale}, i) => {
    const label = `${a.name} x${scale}`
    // Manifest names only carry a timestamp in seconds, so runs need distinct names.
    const name = scales.length > 1 ? `${a.name}_x${scale}` : a.name
    console.log(`RUN  ${label}  (${a.shape ? a.shape.kind : a.asset}, seed=${seed})`)
    const scaled = scale === 1 ? params : {...params, 'target-scale': scale}
    const r = await runOne(args.cli, input, name, args.out, seed, scaled, args.jobs > 1)
    if (!r.manifestPath || !fs.existsSync(r.manifestPath)) {
      skipped.push({name: label, reason: `no manifest (exit ${r.code})`})
      console.log(`FAIL ${label} — no manifest emitted (exit ${r.code})`)
      if (r.stderr.trim()) console.log(`     ${r.stderr.trim().split(/\r?\n/).slice(-1)[0]}`)
      return
    }
    const manifest = JSON.parse(fs.readFileSync(r.manifestPath, 'utf-8'))
    manifest.__name = a.name
    manifest.__scale = scale
    manifest.__category = a.category || ''
    manifests[i] = manifest
    const v = manifest.validation,
      run = manifest.run
    console.log(
      `  -> ${label}: ${run.success ? 'ok' : 'FAILED:' + run.failure_reason}` +
        ` quads=${manifest.output.quads} manifold=${v.manifold ? 1 : 0}` +
        ` irregular=${v.irregular_interior_verts}` +
        ` twice=${(v.crossed_twice_frac * 100).toFixed(1)}%` +
        ` folds=${v.parametrization_folds} holes=${v.boundary_loop_count}`
    )
  })
  const results = manifests.filter(Boolean)

  // Stable order in the table too (results already came in sorted order).
  const header = COLUMNS.map((c) => c[0]).join(',')
  const rows = results.map((m) => COLUMNS.map(([, fn]) => csvCell(fn(m))).join(','))
  const csv = [header, ...rows].join('\n') + '\n'
  const csvPath = path.join(args.out, 'metrics.csv')
  fs.writeFileSync(csvPath, csv)

  const medianRows = [...new Set(results.map((m) => m.__name))].map((name) =>
    medianRow(
      name,
      results.filter((m) => m.__name === name)
    )
  )
  const mediansPath = path.join(args.out, 'medians.csv')
  fs.writeFileSync(
    mediansPath,
    [MEDIAN_HEADER, ...medianRows].map((r) => r.map(csvCell).join(',')).join('\n') + '\n'
  )

  const jsonOut = {
    schema: 'remesh-corpus-results/1',
    seed,
    corpus    : path.relative(ROOT, args.corpus).replace(/\\/g, '/'),
    git_commit: results[0]?.git_commit ?? null,
    skipped,
    results,
  }
  const jsonPath = path.join(args.out, 'results.json')
  fs.writeFileSync(jsonPath, JSON.stringify(jsonOut, null, 2) + '\n')

  console.log(`\n${results.length} run(s) -> ${csvPath}`)
  console.log(`           -> ${mediansPath}`)
  console.log(`           -> ${jsonPath}`)
  if (skipped.length) console.log(`${skipped.length} skipped (see results.json "skipped")`)
}

await main()
