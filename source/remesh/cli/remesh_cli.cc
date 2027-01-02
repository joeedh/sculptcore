// Standalone quad-remesh CLI: load one OBJ, run QuadRemesh, write the result
// mesh + a JSON manifest to an output dir, and stream coarse progress + result
// lines to stdout for a parent process (the interactive debug app) to read.
//
// Protocol (one record per line, stdout, unbuffered):
//   PROGRESS <pct> <stage>      monotonic 0..100; stages copy..done, or "failed"
//   RESULT <obj-path>           written quad mesh
//   MANIFEST <json-path>        written manifest
//   STATS k=v k=v ...           summary (verts/quads/tris/manifold/euler/spiral/ms)
//   ERROR <message>             fatal (also exit != 0)
//
// It is a fresh process per run, so it does no global init beyond what the remesh
// libs do statically (mirrors tests/test_remesh_extract.cc, which also just calls
// QuadRemesh directly).

#include "litestl/math/vector.h"
#include "litestl/util/alloc.h"

#include "mesh/mesh.h"
#include "mesh/utils/mesh_compare.h"
#include "mesh/utils/mesh_validate.h"
#include "mesh/utils/obj_io.h"

#include "remesh/remesh.h"
#include "remesh/remesh_params.h"
#include "remesh/remesh_report.h"

#include "asset_quads.h"
#include "manifest.h"
#include "remesh_cli_config.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <string>

using namespace sculptcore;
using litestl::math::float3;
using remesh::cli::writeManifest;

namespace {

namespace fs = std::filesystem;

void progressCb(void * /*user*/, int pct, const char *stage)
{
  std::printf("PROGRESS %d %s\n", pct, stage);
}

// "YYYYMMDD-HHMMSS" local time. A fresh CLI process; no determinism concern.
std::string timestamp()
{
  std::time_t t = std::time(nullptr);
  std::tm tmv{};
#ifdef _WIN32
  localtime_s(&tmv, &t);
#else
  localtime_r(&t, &tmv);
#endif
  char buf[32];
  std::strftime(buf, sizeof(buf), "%Y%m%d-%H%M%S", &tmv);
  return buf;
}

// Basename with no extension, e.g. ".../AnimeGirl2.obj" -> "AnimeGirl2".
std::string stem(const std::string &path)
{
  return fs::path(path).stem().string();
}

/**
 * Loads per-face guide directions into `.remesh.f.stroke_dir`, which the cross
 * field treats as hard constraints. The file holds one `x y z confidence` line
 * per face of the input OBJ, in face order. Faces below @p minConf get a zero
 * vector and stay unconstrained. Returns the constrained face count, or -1 when
 * the file is unreadable or its line count differs from the face count.
 */
int loadGuideField(const std::string &path, mesh::Mesh &m, float minConf)
{
  std::FILE *fp = std::fopen(path.c_str(), "rb");
  if (!fp) {
    return -1;
  }
  mesh::BuiltinAttr<float3, ".remesh.f.stroke_dir"> stroke;
  stroke.ensure(m.f.attrs);

  int used = 0;
  bool ok = true;
  float x, y, z, conf;
  for (int f : m.f) {
    if (std::fscanf(fp, "%f %f %f %f", &x, &y, &z, &conf) != 4) {
      ok = false;
      break;
    }
    bool use = conf >= minConf;
    stroke[f] = use ? float3(x, y, z) : float3(0.0f, 0.0f, 0.0f);
    used += use;
  }
  ok = ok && std::fscanf(fp, "%f", &x) == EOF;
  std::fclose(fp);
  return ok ? used : -1;
}

/**
 * Loads a painted sizing field into `.remesh.v.density`: one positive number
 * per input vertex, in vertex order. Quad edges scale as 1/sqrt(density).
 * Returns false when the file is unreadable, holds a non-positive value, or its
 * line count differs from the vertex count.
 */
bool loadGuideDensity(const std::string &path, mesh::Mesh &m)
{
  std::FILE *fp = std::fopen(path.c_str(), "rb");
  if (!fp) {
    return false;
  }
  mesh::BuiltinAttr<float, ".remesh.v.density"> density;
  density.ensure(m.v.attrs);

  bool ok = true;
  float d;
  for (int v : m.v) {
    if (std::fscanf(fp, "%f", &d) != 1 || !(d > 0.0f)) {
      ok = false;
      break;
    }
    density[v] = d;
  }
  ok = ok && std::fscanf(fp, "%f", &d) == EOF;
  std::fclose(fp);
  return ok;
}

// Manual min/max AABB — mesh::calcAABB seeds max to FLT_MIN and mis-handles
// all-negative meshes, so compute it explicitly here.
void inputAABB(mesh::Mesh &m, float3 &bmin, float3 &bmax)
{
  bool have = false;
  for (int v : m.v) {
    float3 co = m.v.co[v];
    if (!have) {
      bmin = bmax = co;
      have = true;
      continue;
    }
    for (int i = 0; i < 3; i++) {
      if (co[i] < bmin[i])
        bmin[i] = co[i];
      if (co[i] > bmax[i])
        bmax[i] = co[i];
    }
  }
  if (!have)
    bmin = bmax = float3(0, 0, 0);
}

void usage()
{
  std::printf(
      "remesh_cli --input <obj> [options]\n"
      "  --input <path>          input OBJ (bare name resolves against assets dir)\n"
      "  --outdir <dir>          output dir (default: tests/remesher-results)\n"
      "  --name <base>           output basename (default: input stem)\n"
      "  --preset <name>         pre-fill the knob vector (applied before all\n"
      "                          other flags, which still override): organic-clean,\n"
      "                          organic-noisy, messy-character, scan, hard-surface,\n"
      "                          cad, fast\n"
      "  --target-quads <int>    target quad count (default 15000; per-asset\n"
      "                          quad-counts.txt overrides when neither this\n"
      "                          nor --target is given)\n"
      "  --target-scale <f>      multiplies the quad count, or divides the area per\n"
      "                          quad when --target is given (default 1)\n"
      "  --reference <path>      quad mesh of the same model; reports how far the\n"
      "                          output's edges turn away from its edges\n"
      "  --target <float>        explicit quad edge length; overrides\n"
      "                          --target-quads (default 0 = derive from count)\n"
      "  --guide-field <path>    per-face directions pinned as hard constraints, one\n"
      "                          'x y z confidence' line per input face; cannot be\n"
      "                          combined with --pre-remesh or --fast-decimate\n"
      "  --guide-min-conf <f>    ignore guide directions below this confidence\n"
      "                          (default 0.35)\n"
      "  --guide-density <path>  sizing field, one positive number per input vertex;\n"
      "                          turns --density on, same limits as --guide-field\n"
      "  --curvature <0|1>       align field to curvature (default 1)\n"
      "  --sharp <0|1>           pin field to sharp edges/boundaries (default 1)\n"
      "  --sharp-angle <float>   sharp dihedral threshold, radians (default 0.785)\n"
      "  --feature-hysteresis <f>  weak-tag band below sharp-angle, radians "
      "(default 0)\n"
      "  --feature-min-chain <n>   drop unanchored sharp chains shorter than n "
      "edges (default 0)\n"
      "  --density <0|1>         use per-vertex density map (default 0)\n"
      "  --quant-direct <0|1>    one-shot DIRECT rounding, no greedy rounds "
      "(default 0)\n"
      "  --untangle-max-dev <deg>  max ARAP-untangle deviation from the field, "
      "degrees; >=45 = legacy unclamped (default 10)\n"
      "  --inj-iters <int>       M5 injectivity stiffening rounds (default -1 =\n"
      "                          quantizer default)\n"
      "  --seam-relax-iters <int>  M5 Tier-1b seam relaxation rounds (default -1)\n"
      "  --local-untangle-iters <int>  M5 Tier-3 local untangle steps (default -1)\n"
      "  --cone-lattice <0|1>    M5 locks every cone to Z^2 before rounding (default 0)\n"
      "  --cone-lock-plus2 <0|1> also lock index +2 cones (default 0)\n"
      "  --quant-eliminate <0|1> M5 eliminates the closure rows and rounds only cone\n"
      "                          positions and free cycles (default 0)\n"
      "  --lattice-round <0|1>   round those unknowns together; turns\n"
      "                          --quant-eliminate on (default 0)\n"
      "  --ring-stretch <float>  with --lattice-round, relative stretch allowed to\n"
      "                          close strips that wind (default 0 = off, try 0.12)\n"
      "  --cut-mode <0..4>       cut-graph tree: 0 DFS (default), 1 BFS, 2 shuffled "
      "DFS,\n"
      "                          3 random tree, 4 field-weighted tree\n"
      "  --cut-seed <uint>       seed for cut modes 2-4 (default 1)\n"
      "  --quant-stop <0..3>     measurement only: stop after 1 seamless solve, 2 ARAP\n"
      "                          untangle, 3 rounding; emits no mesh (default 0)\n"
      "  --reproject <0|1>       snap output onto input surface (default 1)\n"
      "  --cap-odd <0|1>         close odd holes too, paired all-quad (default 1;\n"
      "                          0 = strict all-quad, odd rims left open)\n"
      "  --smooth <int>          reprojection smoothing iterations (default 2)\n"
      "  --smooth-strength <f>   per-iteration smoothing step 0..1 (default 0.5)\n"
      "  --seed <uint>           determinism seed (default 1)\n"
      "  --triage <0|1>          run input triage before solve (default 1)\n"
      "  --triage-weld-rel <f>   weld tol as frac of bbox diag (default 1e-5)\n"
      "  --triage-min-component-frac <f>  drop components below frac of verts "
      "(default 0)\n"
      "  --hole-fill <f>         fill input holes with rim < frac of total "
      "boundary (default 0)\n"
      "  --per-component <0|1>   remesh disconnected components independently "
      "(default 0)\n"
      "  --curvature-smooth-iters <int>   tensor-field Jacobi sweeps (default 0)\n"
      "  --curvature-smooth-lambda <f>    per-sweep blend 0..1 (default 0.5)\n"
      "  --field-smoothness <f>   cross-field smoothness weight (default 1)\n"
      "  --curvature-weight <f>   soft curvature-alignment scale (default 1)\n"
      "  --field-keep-targets <0|1>  keep curvature/crease pull after the field solve "
      "(default 0)\n"
      "  --field-feature-length <f>  length in quad edges over which curvature and "
      "creases hold (default 0, off)\n"
      "  --crease-weight <f>      pull of a sharp edge with a feature length (default "
      "1)\n"
      "  --singularity-cancel <0|1>  cancel sub-resolution pole pairs (default 1)\n"
      "  --singularity-cancel-max-sep <f>  pair gate, quad-edge units "
      "(default 1.5)\n"
      "  --auto-density <0|1>     curvature-driven sizing field (default 0)\n"
      "  --density-min <f>        density clamp floor (default 0.25)\n"
      "  --density-max <f>        density clamp ceiling (default 4)\n"
      "  --fit-density <0|1>      fit the quad sizes to the cross field (default 0)\n"
      "  --fit-density-detail <f> pull of the fitted sizes toward the detail size "
      "(default 0.002)\n"
      "  --density-gradation <f>  bound size growth rate; 0=off (default 0.5)\n"
      "  --density-gradation-iters <int>  limiter sweep cap (default 10)\n"
      "  --pre-remesh <0|1>       field-aligned input pre-remesh (default 0)\n"
      "  --pre-remesh-target <f>  pre-pass edge length; 0=auto (default 0)\n"
      "  --pre-remesh-iters <int> outer iterations; 0=auto (default 0)\n"
      "  --pre-remesh-density <0|1>  curvature size field drives BK band "
      "(default 1)\n"
      "  --pre-remesh-gradation <f>  size-field growth cap; 0=off (default 0.5)\n"
      "  --pre-remesh-gradation-iters <int>  limiter sweep cap (default 10)\n"
      "  --pre-remesh-align <f>   smooth blend isotropic 0..1 aligned (default 1)\n"
      "  --pre-remesh-field-cadence <int>  field refresh every N iters "
      "(default 2)\n"
      "  --pre-remesh-bootstrap-iters <int>  isotropic denoise sweeps; -1=auto "
      "(default -1)\n"
      "  --pre-remesh-smooth-iters <int>  smooth sweeps per outer iter "
      "(default 5)\n"
      "  --pre-remesh-smooth-lambda <f>   smooth relaxation 0..1 (default 0.5)\n"
      "  --pre-remesh-converge-eps <f>    early-out threshold; 0=off "
      "(default 0.05)\n"
      "  --pre-remesh-preserve-features <0|1>  pin boundaries+creases "
      "(default 1)\n"
      "  --pre-remesh-sharp-angle <f>     crease dihedral, radians "
      "(default 0.785)\n"
      "  --pre-remesh-trace <0|1>  print per-iter convergence summary to "
      "stderr (default 0)\n"
      "  --pre-remesh-anchors <0|1>  transported source anchors for the "
      "reproject snap (default 0)\n"
      "  --auto-retry <0|1>       metric-driven retry from the original input "
      "(default 0)\n"
      "  --max-attempts <int>     retry attempt cap incl. the first run "
      "(default 3, max 8)\n"
      "  --fast-decimate <0|1>    decimate the working copy to solve "
      "resolution, reproject onto the original (default 0)\n"
      "  --fast-quantize <0|1>    cheap quantize tier: DIRECT rounding w/ "
      "greedy fallback, minimal cleanup (default 0)\n");
}

bool toBool(const char *s)
{
  return std::atoi(s) != 0;
}

} // namespace

int main(int argc, char **argv)
{
  std::setvbuf(stdout, nullptr, _IONBF, 0); // parent reads progress live

  std::string input, outdir = REMESH_CLI_RESULTS_DIR, name;
  remesh::RemeshParams params;
  std::string guidePath, guideDensityPath, referencePath;
  float targetScale = 1.0f;
  float guideMinConf = 0.35f;
  bool sizing_given = false; // --target or --target-quads on the command line

  // Presets pre-fill the knob vector, so apply them before the flag loop —
  // every explicit flag then overrides regardless of argument order.
  std::string preset;
  for (int i = 1; i + 1 < argc; i++) {
    if (std::strcmp(argv[i], "--preset") == 0)
      preset = argv[i + 1];
  }
  if (!preset.empty() && !remesh::applyRemeshPreset(params, preset.c_str())) {
    std::fprintf(stderr, "ERROR unknown preset %s (valid:", preset.c_str());
    for (int i = 0; remesh::remeshPresetName(i); i++)
      std::fprintf(stderr, " %s", remesh::remeshPresetName(i));
    std::fprintf(stderr, ")\n");
    return 2;
  }

  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    auto next = [&](const char *flag) -> const char * {
      if (i + 1 >= argc) {
        std::fprintf(stderr, "ERROR missing value for %s\n", flag);
        std::exit(2);
      }
      return argv[++i];
    };
    if (a == "--help" || a == "-h") {
      usage();
      return 0;
    } else if (a == "--input")
      input = next("--input");
    else if (a == "--outdir")
      outdir = next("--outdir");
    else if (a == "--name")
      name = next("--name");
    else if (a == "--guide-field")
      guidePath = next("--guide-field");
    else if (a == "--guide-density")
      guideDensityPath = next("--guide-density");
    else if (a == "--guide-min-conf")
      guideMinConf = float(std::atof(next("--guide-min-conf")));
    else if (a == "--target") {
      params.target_edge_length = float(std::atof(next("--target")));
      sizing_given = true;
    } else if (a == "--target-quads") {
      params.target_quad_count = std::atoi(next("--target-quads"));
      sizing_given = true;
    } else if (a == "--target-scale")
      targetScale = float(std::atof(next("--target-scale")));
    else if (a == "--reference")
      referencePath = next("--reference");
    else if (a == "--curvature")
      params.use_curvature = toBool(next("--curvature"));
    else if (a == "--sharp")
      params.use_sharp_features = toBool(next("--sharp"));
    else if (a == "--sharp-angle")
      params.sharp_angle = float(std::atof(next("--sharp-angle")));
    else if (a == "--feature-hysteresis")
      params.feature_hysteresis = float(std::atof(next("--feature-hysteresis")));
    else if (a == "--feature-min-chain")
      params.feature_min_chain = std::atoi(next("--feature-min-chain"));
    else if (a == "--density")
      params.use_density = toBool(next("--density"));
    else if (a == "--quant-direct")
      params.quantize_direct_rounding = toBool(next("--quant-direct"));
    else if (a == "--untangle-max-dev")
      params.untangle_field_max_dev =
          float(std::atof(next("--untangle-max-dev")) * (3.14159265358979323846 / 180.0));
    else if (a == "--reproject")
      params.reproject = toBool(next("--reproject"));
    else if (a == "--cap-odd")
      params.cap_odd_holes = toBool(next("--cap-odd"));
    else if (a == "--inj-iters")
      params.quant_inj_iters = std::atoi(next("--inj-iters"));
    else if (a == "--seam-relax-iters")
      params.quant_seam_relax_iters = std::atoi(next("--seam-relax-iters"));
    else if (a == "--local-untangle-iters")
      params.quant_local_untangle_iters = std::atoi(next("--local-untangle-iters"));
    else if (a == "--cone-lattice")
      params.quant_cone_lattice = toBool(next("--cone-lattice"));
    else if (a == "--cone-lock-plus2")
      params.quant_cone_lock_plus2 = toBool(next("--cone-lock-plus2"));
    else if (a == "--quant-eliminate")
      params.quant_eliminate = toBool(next("--quant-eliminate"));
    else if (a == "--lattice-round")
      params.quant_lattice_round = toBool(next("--lattice-round"));
    else if (a == "--ring-stretch")
      params.quant_ring_stretch = float(std::atof(next("--ring-stretch")));
    else if (a == "--cut-mode")
      params.quant_cut_mode = std::atoi(next("--cut-mode"));
    else if (a == "--cut-seed")
      params.quant_cut_seed = uint32_t(std::strtoul(next("--cut-seed"), nullptr, 10));
    else if (a == "--quant-stop")
      params.quant_stop_after = std::atoi(next("--quant-stop"));
    else if (a == "--smooth")
      params.smooth_iterations = std::atoi(next("--smooth"));
    else if (a == "--smooth-strength")
      params.smooth_strength = float(std::atof(next("--smooth-strength")));
    else if (a == "--seed")
      params.seed = uint32_t(std::strtoul(next("--seed"), nullptr, 10));
    else if (a == "--triage")
      params.triage = toBool(next("--triage"));
    else if (a == "--triage-weld-rel")
      params.triage_weld_rel = float(std::atof(next("--triage-weld-rel")));
    else if (a == "--triage-min-component-frac")
      params.triage_min_component_frac =
          float(std::atof(next("--triage-min-component-frac")));
    else if (a == "--hole-fill")
      params.input_hole_fill_max_frac = float(std::atof(next("--hole-fill")));
    else if (a == "--per-component")
      params.per_component = toBool(next("--per-component"));
    else if (a == "--curvature-smooth-iters")
      params.curvature_smooth_iters = std::atoi(next("--curvature-smooth-iters"));
    else if (a == "--curvature-smooth-lambda")
      params.curvature_smooth_lambda =
          float(std::atof(next("--curvature-smooth-lambda")));
    else if (a == "--field-smoothness")
      params.field_smoothness = float(std::atof(next("--field-smoothness")));
    else if (a == "--curvature-weight")
      params.curvature_weight = float(std::atof(next("--curvature-weight")));
    else if (a == "--field-keep-targets")
      params.field_keep_targets = toBool(next("--field-keep-targets"));
    else if (a == "--field-feature-length")
      params.field_feature_length = float(std::atof(next("--field-feature-length")));
    else if (a == "--crease-weight")
      params.crease_weight = float(std::atof(next("--crease-weight")));
    else if (a == "--singularity-cancel")
      params.singularity_cancel = toBool(next("--singularity-cancel"));
    else if (a == "--singularity-cancel-max-sep")
      params.singularity_cancel_max_sep =
          float(std::atof(next("--singularity-cancel-max-sep")));
    else if (a == "--auto-density")
      params.auto_density = toBool(next("--auto-density"));
    else if (a == "--density-min")
      params.density_min = float(std::atof(next("--density-min")));
    else if (a == "--density-max")
      params.density_max = float(std::atof(next("--density-max")));
    else if (a == "--fit-density")
      params.fit_density = toBool(next("--fit-density"));
    else if (a == "--fit-density-detail")
      params.fit_density_detail = float(std::atof(next("--fit-density-detail")));
    else if (a == "--density-gradation")
      params.density_gradation = float(std::atof(next("--density-gradation")));
    else if (a == "--density-gradation-iters")
      params.density_gradation_iters = std::atoi(next("--density-gradation-iters"));
    else if (a == "--pre-remesh")
      params.pre_remesh = toBool(next("--pre-remesh"));
    else if (a == "--pre-remesh-target")
      params.pre_remesh_target = float(std::atof(next("--pre-remesh-target")));
    else if (a == "--pre-remesh-iters")
      params.pre_remesh_iters = std::atoi(next("--pre-remesh-iters"));
    else if (a == "--pre-remesh-density")
      params.pre_remesh_density = toBool(next("--pre-remesh-density"));
    else if (a == "--pre-remesh-gradation")
      params.pre_remesh_gradation = float(std::atof(next("--pre-remesh-gradation")));
    else if (a == "--pre-remesh-gradation-iters")
      params.pre_remesh_gradation_iters = std::atoi(next("--pre-remesh-gradation-iters"));
    else if (a == "--pre-remesh-align")
      params.pre_remesh_align = float(std::atof(next("--pre-remesh-align")));
    else if (a == "--pre-remesh-field-cadence")
      params.pre_remesh_field_cadence = std::atoi(next("--pre-remesh-field-cadence"));
    else if (a == "--pre-remesh-bootstrap-iters")
      params.pre_remesh_bootstrap_iters = std::atoi(next("--pre-remesh-bootstrap-iters"));
    else if (a == "--pre-remesh-smooth-iters")
      params.pre_remesh_smooth_iters = std::atoi(next("--pre-remesh-smooth-iters"));
    else if (a == "--pre-remesh-smooth-lambda")
      params.pre_remesh_smooth_lambda =
          float(std::atof(next("--pre-remesh-smooth-lambda")));
    else if (a == "--pre-remesh-converge-eps")
      params.pre_remesh_converge_eps =
          float(std::atof(next("--pre-remesh-converge-eps")));
    else if (a == "--pre-remesh-preserve-features")
      params.pre_remesh_preserve_features =
          toBool(next("--pre-remesh-preserve-features"));
    else if (a == "--pre-remesh-sharp-angle")
      params.pre_remesh_sharp_angle = float(std::atof(next("--pre-remesh-sharp-angle")));
    else if (a == "--pre-remesh-trace")
      params.pre_remesh_trace = toBool(next("--pre-remesh-trace"));
    else if (a == "--pre-remesh-anchors")
      params.pre_remesh_anchors = toBool(next("--pre-remesh-anchors"));
    else if (a == "--auto-retry")
      params.auto_retry = toBool(next("--auto-retry"));
    else if (a == "--max-attempts")
      params.max_attempts = std::atoi(next("--max-attempts"));
    else if (a == "--fast-decimate")
      params.fast_decimate = toBool(next("--fast-decimate"));
    else if (a == "--fast-quantize")
      params.fast_quantize = toBool(next("--fast-quantize"));
    else if (a == "--preset")
      next("--preset"); // applied in the pre-scan above
    else {
      std::fprintf(stderr, "ERROR unknown arg %s\n", a.c_str());
      return 2;
    }
  }

  if (input.empty()) {
    std::printf("ERROR no --input given\n");
    usage();
    return 2;
  }

  if (!(targetScale > 0.0f)) {
    std::printf("ERROR --target-scale must be positive\n");
    return 2;
  }

  // Bare filename resolves against the assets dir.
  auto resolve = [](const std::string &p) {
    std::string alt = std::string(REMESH_CLI_ASSETS_DIR) + "/" + p;
    return !fs::exists(p) && fs::exists(alt) ? alt : p;
  };
  std::string inPath = resolve(input);
  if (name.empty())
    name = stem(inPath);

  // Checked before the run, which can take minutes, and read after it.
  if (!referencePath.empty()) {
    referencePath = resolve(referencePath);
    if (!fs::exists(referencePath)) {
      std::printf("ERROR could not open reference %s\n", referencePath.c_str());
      return 1;
    }
  }

  // No explicit sizing → the asset's recorded quad count (quad-counts.txt in
  // the assets dir) overrides the default target_quad_count.
  if (!sizing_given) {
    int rec = remesh::cli::lookupAssetQuadCount(REMESH_CLI_ASSETS_DIR, stem(inPath));
    if (rec > 0)
      params.target_quad_count = rec;
  }
  params.target_quad_count = int(std::lround(params.target_quad_count * targetScale));
  params.target_edge_length /= std::sqrt(targetScale);

  // Load with quads preserved so the manifest records the asset's real face
  // count; QuadRemesh triangulates its own internal copy anyway.
  mesh::Mesh *in = mesh::loadObj(inPath.c_str(), /*keepNgons=*/true);
  if (!in) {
    std::printf("ERROR could not open input %s\n", inPath.c_str());
    return 1;
  }
  int guideFaces = 0;
  // Both passes rebuild the mesh, and neither is known to carry the guides.
  if ((!guidePath.empty() || !guideDensityPath.empty()) &&
      (params.pre_remesh || params.fast_decimate)) {
    std::printf("ERROR --guide-field and --guide-density need --pre-remesh 0 and "
                "--fast-decimate 0\n");
    litestl::alloc::Delete<mesh::Mesh>(in);
    return 2;
  }
  if (!guideDensityPath.empty()) {
    if (!loadGuideDensity(guideDensityPath, *in)) {
      std::printf("ERROR could not read guide density %s (needs one positive number "
                  "per vertex)\n",
                  guideDensityPath.c_str());
      litestl::alloc::Delete<mesh::Mesh>(in);
      return 1;
    }
    params.use_density = true;
  }
  if (!guidePath.empty()) {
    guideFaces = loadGuideField(guidePath, *in, guideMinConf);
    if (guideFaces < 0) {
      std::printf("ERROR could not read guide field %s (needs one line per face)\n",
                  guidePath.c_str());
      litestl::alloc::Delete<mesh::Mesh>(in);
      return 1;
    }
  }

  int inVerts = in->v.count, inFaces = in->f.count;
  float3 amin, amax;
  inputAABB(*in, amin, amax);

  // Validate the input too (component + hole counts for the input/output
  // comparison in the manifest). Cheap, and QuadRemesh leaves `in` intact —
  // run it before the pipeline, which thaws/triangulates its own copy.
  mesh::RemeshReport rin = mesh::remeshValidate(*in);

  remesh::RemeshRunReport rep;
  auto t0 = std::chrono::steady_clock::now();
  mesh::Mesh *out = remesh::QuadRemesh(*in, params, progressCb, nullptr, &rep);
  auto t1 = std::chrono::steady_clock::now();
  long long durationMs =
      std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();

  std::string ts = timestamp();
  std::string base = name + "_" + ts;
  std::error_code ec;
  fs::create_directories(outdir, ec);
  // generic_string() → forward slashes, so the emitted paths are valid in JSON
  // and uniform for the parent process regardless of platform separator.
  std::string objPath = (fs::path(outdir) / (base + ".obj")).generic_string();
  std::string jsonPath = (fs::path(outdir) / (base + ".json")).generic_string();

  // Clean failure (e.g. no integer lattice): no output mesh, but still emit a
  // manifest with an empty validation block + populated run block so the corpus
  // runner records the run instead of losing it, then exit non-zero.
  if (!out) {
    mesh::RemeshReport r;
    if (writeManifest(jsonPath.c_str(),
                      ts,
                      objPath,
                      name,
                      inPath,
                      inVerts,
                      inFaces,
                      guideFaces,
                      amin,
                      amax,
                      preset,
                      params,
                      r,
                      rin,
                      rep,
                      durationMs))
      std::printf("MANIFEST %s\n", jsonPath.c_str());
    std::printf("ERROR QuadRemesh produced no mesh reason=%s\n",
                rep.failure_reason.empty() ? "unknown" : rep.failure_reason.c_str());
    litestl::alloc::Delete<mesh::Mesh>(in);
    return 1;
  }

  // Reuse the validation QuadRemesh already ran on the report path (it carries
  // the pre-extraction fold count copied in from quantize) rather than a second
  // remeshValidate pass.
  mesh::RemeshReport r = rep.validation;

  // Tier 6.7 boundary preservation: output rim verts vs the input rim polyline
  // (-1 stays when either side has no boundary).
  {
    mesh::BoundaryDeviation bd = mesh::boundaryDeviation(*in, *out);
    if (bd.ref_boundary_edges > 0 && bd.test_boundary_verts > 0) {
      r.boundary_dev_mean = bd.mean_dist;
      r.boundary_dev_max = bd.max_dist;
    }
  }

  {
    mesh::SurfaceDistance sd = mesh::surfaceDistance(*in, *out);
    r.input_dist_mean = sd.mean;
    r.input_dist_max = sd.max;
  }
  if (!referencePath.empty()) {
    mesh::Mesh *reference = mesh::loadObj(referencePath.c_str(), /*keepNgons=*/true);
    if (reference) {
      mesh::DirectionError de = mesh::directionError(*reference, *out);
      r.reference_angle_mean = de.mean_deg;
      r.reference_angle_over20 = de.over20;
      r.reference_covered = de.covered;
      litestl::alloc::Delete<mesh::Mesh>(reference);
    }
  }

  if (!mesh::writeObj(*out, objPath.c_str()))
    std::printf("ERROR could not write %s\n", objPath.c_str());
  else
    std::printf("RESULT %s\n", objPath.c_str());

  if (writeManifest(jsonPath.c_str(),
                    ts,
                    objPath,
                    name,
                    inPath,
                    inVerts,
                    inFaces,
                    guideFaces,
                    amin,
                    amax,
                    preset,
                    params,
                    r,
                    rin,
                    rep,
                    durationMs))
    std::printf("MANIFEST %s\n", jsonPath.c_str());
  else
    std::printf("ERROR could not write %s\n", jsonPath.c_str());

  const remesh::TriageReport &tg = rep.triage_report;
  std::printf("STATS verts=%d edges=%d faces=%d quads=%d tris=%d ngons=%d "
              "allquad=%d manifold=%d euler=%d inverted=%d boundary=%d "
              "spiral=%d irr=%d regular_frac=%.4g components=%d holes=%d "
              "folds=%d min_angle=%.4g area_ratio=%.4g bnd_dev=%.4g "
              "triage=%d triage_welded=%d triage_degenerate=%d "
              "triage_components=%d triage_nonmanifold_edges=%d "
              "holes_filled=%d comp_runs=%d/%d thin_frac=%.3g thin_sheet=%d "
              "derived_edge=%.4g duration_ms=%lld\n",
              r.vert_count,
              r.edge_count,
              r.face_count,
              r.quad_count,
              r.tri_count,
              r.ngon_count,
              int(r.all_quad),
              int(r.manifold),
              r.euler,
              r.inverted_faces,
              r.boundary_edges,
              r.spiral_isolines,
              r.irregular_interior_verts,
              r.regular_interior_frac,
              r.component_count,
              r.boundary_loop_count,
              r.parametrization_folds,
              r.min_interior_angle,
              r.max_adjacent_area_ratio,
              r.boundary_dev_max,
              int(tg.ran),
              tg.welded_verts,
              tg.removed_degenerate_faces,
              tg.removed_components,
              tg.non_manifold_edges,
              tg.input_holes_filled,
              rep.components_remeshed,
              rep.components_total,
              tg.thin_area_frac,
              int(tg.thin_sheet),
              rep.derived_edge_length,
              durationMs);

  // Pre-remesh A/B one-liner (only when the pre-pass ran); full record is in
  // the manifest "pre_remesh" block.
  const remesh::RemeshRunReport::PreRemeshEffect &pe = rep.pre_remesh_effect;
  if (pe.ran) {
    std::printf("PRESTATS verts=%d/%d faces=%d/%d mean_edge=%.4g/%.4g "
                "edge_cv_in=%.4g fold90=%d/%d fold180=%d/%d degen=%d/%d "
                "iters=%d/%d converged=%d coarsen=%d target=%.4g bootstrap=%d "
                "duration_ms=%lld\n",
                pe.verts_in,
                pe.verts_out,
                pe.faces_in,
                pe.faces_out,
                pe.mean_edge_in,
                pe.mean_edge_out,
                pe.edge_cv_in,
                pe.fold90_in,
                pe.fold90_out,
                pe.fold180_in,
                pe.fold180_out,
                pe.degen_in,
                pe.degen_out,
                pe.iters_run,
                pe.iters_resolved,
                int(pe.converged),
                int(pe.coarsen_bootstrap),
                pe.target_resolved,
                pe.bootstrap_resolved,
                pe.duration_ms);
  }

  litestl::alloc::Delete<mesh::Mesh>(out);
  litestl::alloc::Delete<mesh::Mesh>(in);
  return 0;
}
