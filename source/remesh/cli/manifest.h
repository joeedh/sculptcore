#pragma once

/** Declares the JSON manifest writer used by the quad-remesh CLI. */

#include "litestl/math/vector.h"

#include "mesh/utils/mesh_validate.h"

#include "remesh/remesh_params.h"
#include "remesh/remesh_report.h"

#include <string>

namespace sculptcore::remesh::cli {

/** Writes the "remesh-manifest/1" JSON record for one run to @p path. @p r is
 * the output validation and @p rin the input validation. Returns false when
 * the file cannot be opened. */
bool writeManifest(const char *path,
                   const std::string &jsonName,
                   const std::string &objPath,
                   const std::string &inName,
                   const std::string &inPath,
                   int inVerts,
                   int inFaces,
                   int guideFaces,
                   const litestl::math::float3 &amin,
                   const litestl::math::float3 &amax,
                   const std::string &preset,
                   const remesh::RemeshParams &p,
                   const mesh::RemeshReport &r,
                   const mesh::RemeshReport &rin,
                   const remesh::RemeshRunReport &rep,
                   long long durationMs);

} // namespace sculptcore::remesh::cli
