// Cut-graph sensitivity sweep. Runs remesh_cli on each asset under several
// cut-graph tree modes, stopping the quantizer early (default: after rounding),
// and prints folds / cone gap per run so the modes can be compared.
//
//   node tools/cut_graph_sweep.mjs [--input file.obj [--like corpus-name]] [--assets a,b] [--stop 1|2|3] [--timeout s]
//                                  [--seeds n] [--arms dfs,bfs,...] [--cli <exe>] [--out <dir>]
//
// Assets and per-asset flags come from tests/corpus/corpus.json. Output:
// <out>/cut_sweep.csv plus a table on stdout.
import fs from 'node:fs'
import path from 'node:path'
import child_process from 'node:child_process'
import {fileURLToPath} from 'node:url'

const here = path.dirname(fileURLToPath(import.meta.url))
const root = path.resolve(here, '..')

const args = {input: null, like: 'anime-girl', arms: null, stop: 3, timeout: 900, seeds: 3, assets: null, out: path.join(root, 'tests/remesher-results/cut-sweep'), cli: null}
for (let i = 2; i < process.argv.length; i++) {
  const k = process.argv[i]
  const next = () => process.argv[++i]
  if (k === '--assets') {
    args.assets = next().split(',')
  } else if (k === '--input') {
    args.input = next()
  } else if (k === '--like') {
    args.like = next()
  } else if (k === '--arms') {
    args.arms = next().split(',')
  } else if (k === '--stop') {
    args.stop = Number(next())
  } else if (k === '--timeout') {
    args.timeout = Number(next())
  } else if (k === '--seeds') {
    args.seeds = Number(next())
  } else if (k === '--cli') {
    args.cli = path.resolve(next())
  } else if (k === '--out') {
    args.out = path.resolve(next())
  }
}

function findCli() {
  if (args.cli) {
    return args.cli
  }
  const exe = process.platform === 'win32' ? 'remesh_cli.exe' : 'remesh_cli'
  const stack = [path.join(root, 'build/native')]
  while (stack.length > 0) {
    const d = stack.pop()
    if (!fs.existsSync(d)) {
      continue
    }
    for (const ent of fs.readdirSync(d, {withFileTypes: true})) {
      const p = path.join(d, ent.name)
      if (ent.isDirectory()) {
        stack.push(p)
      } else if (ent.name === exe) {
        return p
      }
    }
  }
  throw new Error('remesh_cli not found; build it with: node make.mjs build native')
}

const cli = findCli()
const corpus = JSON.parse(fs.readFileSync(path.join(root, 'tests/corpus/corpus.json'), 'utf-8'))
// Entries with a generated or rotated input are left to the corpus runner.
let assets = corpus.assets.filter((a) => a.available !== false && !a.shape && !a.rotate && (!args.assets || args.assets.includes(a.name)))
if (args.input) {
  // One ad-hoc asset that borrows the params of an existing corpus entry.
  const like = corpus.assets.find((a) => a.name === args.like)
  assets = [{name: path.basename(args.input, '.obj'), asset: args.input, params: like ? like.params : {}}]
}

// mode, seed pairs: the DFS baseline once, then each alternative.
const arms = [{label: 'dfs', mode: 0, seed: 1}, {label: 'bfs', mode: 1, seed: 1}]
for (let s = 1; s <= args.seeds; s++) {
  arms.push({label: 'dfs-shuf-' + s, mode: 2, seed: s})
}
for (let s = 1; s <= args.seeds; s++) {
  arms.push({label: 'rand-tree-' + s, mode: 3, seed: s})
}
arms.push({label: 'field-tree', mode: 4, seed: 1})
const armList = args.arms ? arms.filter((a) => args.arms.some((p) => a.label.startsWith(p))) : arms

fs.mkdirSync(args.out, {recursive: true})
const cols = ['asset', 'arm', 'status', 'wall_s', 'cut_sides', 'classes', 'seamless_folds', 'param_folds', 'cone_gap_n', 'cone_gap_over_quarter', 'cone_gap_max', 'cone_gap_mean', 'rounds', 'singularities']
const rows = []
const fmt = (v) => (v === undefined || v === null ? '' : typeof v === 'number' ? String(Number(v.toPrecision(5))) : String(v))

for (const a of assets) {
  for (const arm of armList) {
    const cliArgs = ['--input', a.asset, '--name', a.name + '_' + arm.label, '--outdir', args.out, '--seed', String(corpus.seed || 1),
      '--cut-mode', String(arm.mode), '--cut-seed', String(arm.seed), '--quant-stop', String(args.stop)]
    for (const [k, v] of Object.entries(a.params || {})) {
      cliArgs.push('--' + k, String(v))
    }
    const t0 = Date.now()
    const res = child_process.spawnSync(cli, cliArgs, {encoding: 'utf-8', timeout: args.timeout * 1000, maxBuffer: 1 << 28})
    const wall = (Date.now() - t0) / 1000
    const row = {asset: a.name, arm: arm.label, wall_s: wall}
    if (res.error && res.error.code === 'ETIMEDOUT') {
      row.status = 'timeout'
    } else {
      let mp = null
      for (const line of (res.stdout || '').split('\n')) {
        if (line.startsWith('MANIFEST ')) {
          mp = line.slice(9).trim()
        }
      }
      if (!mp || !fs.existsSync(mp)) {
        row.status = 'no-manifest(exit ' + res.status + ')'
      } else {
        const q = JSON.parse(fs.readFileSync(mp, 'utf-8')).run.quantize
        row.status = q.stopped_after === args.stop ? 'ok' : 'did-not-stop'
        Object.assign(row, {cut_sides: q.cut_sides, classes: q.classes, seamless_folds: q.seamless_folds, param_folds: q.param_folds,
          cone_gap_n: q.cone_gap_n, cone_gap_over_quarter: q.cone_gap_over_quarter, cone_gap_max: q.cone_gap_max,
          cone_gap_mean: q.cone_gap_mean, rounds: q.rounds, singularities: q.num_singularities})
      }
    }
    rows.push(row)
    console.log(cols.map((c) => fmt(row[c])).join('\t'))
    fs.writeFileSync(path.join(args.out, 'cut_sweep.csv'), [cols.join(',')].concat(rows.map((r) => cols.map((c) => fmt(r[c])).join(','))).join('\n') + '\n')
  }
}
