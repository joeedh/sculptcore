/* Warning: auto-generated file! Regenerate with 'pnpm build' in 'tools/' folder. */
/** Auto-generated file */
/* eslint-disable @typescript-eslint/no-misused-new */
/* eslint-disable @typescript-eslint/no-unused-vars */

type pointer<T = any> = number
type int8 = number
type uint8 = number
type int16 = number
type uint16 = number
type int32 = number
type uint32 = number
type int64 = bigint
type uint64 = bigint
type float = number
type double = number

import type {DrawCommand} from './sculptcore/gpu/DrawCommand'
import type {AttrData} from './sculptcore/mesh/AttrData'
import type {SpatialTree} from './sculptcore/spatial/SpatialTree'
import type {float4} from './litestl/math/float4'
import type {DynTopoParams} from './sculptcore/dyntopo/DynTopoParams'
import type {BrushProgram} from './sculptcore/brush/BrushProgram'
import type {CastRayIsect} from './sculptcore/spatial/CastRayIsect'
import type {AttrGroup} from './sculptcore/mesh/AttrGroup'
import type {AttrRef} from './sculptcore/mesh/AttrRef'
import type {Multires} from './sculptcore/subdiv/Multires'
import type {Buffer} from './sculptcore/gpu/Buffer'
import type {FaceData} from './sculptcore/mesh/FaceData'
import type {Mesh} from './sculptcore/mesh/Mesh'
import type {DabSample} from './sculptcore/brush/DabSample'
import type {AABB} from './litestl/math/AABB'
import type {Brush} from './sculptcore/brush/Brush'
import type {float3} from './litestl/math/float3'
import type {EdgeData} from './sculptcore/mesh/EdgeData'
import type {DrawBatch} from './sculptcore/gpu/DrawBatch'
import type {TextureProgramParam} from './sculptcore/brush/TextureProgramParam'
import type {AttrDef} from './sculptcore/gpu/AttrDef'
import type {VdmStore} from './sculptcore/vdm/VdmStore'
import type {DrawPipeline} from './sculptcore/gpu/DrawPipeline'
import type {ShaderDef} from './sculptcore/gpu/ShaderDef'
import type {VertexData} from './sculptcore/mesh/VertexData'
import type {DynTopoStats} from './sculptcore/dyntopo/DynTopoStats'
import type {BrushScalarResult} from './sculptcore/brush/BrushScalarResult'
import type {BrushAttrManifestEntry} from './sculptcore/brush/BrushAttrManifestEntry'
import type {BrushDefFlags} from './sculptcore/brush/BrushDefFlags'
import type {UniformDef} from './sculptcore/gpu/UniformDef'
import type {SpatialNode} from './sculptcore/spatial/SpatialNode'
import type {StructProp} from './sculptcore/props/StructProp'
import type {AttrPage} from './sculptcore/mesh/AttrPage'
import type {BrushUniformManifestEntry} from './sculptcore/brush/BrushUniformManifestEntry'
import type {SculptLayerSettings} from './sculptcore/mesh/SculptLayerSettings'
import type {int4} from './litestl/math/int4'
import type {UniformBlockDef} from './sculptcore/gpu/UniformBlockDef'
import type {float2} from './litestl/math/float2'
import type {MeshBatchManager} from './sculptcore/mesh/gpu/MeshBatchManager'
import type {RemeshParams} from './sculptcore/remesh/RemeshParams'
import type {SpatialShaders} from './sculptcore/spatial/SpatialShaders'
import type {CommandExecutor} from './sculptcore/brush/CommandExecutor'
import type {MeshLog} from './sculptcore/meshlog/MeshLog'
import type {GPUManager} from './sculptcore/gpu/GPUManager'
import type {CornerData} from './sculptcore/mesh/CornerData'
import type {int2} from './litestl/math/int2'
import type {UniformBlockInstance} from './sculptcore/gpu/UniformBlockInstance'
import type {BrushMetadata} from './sculptcore/brush/BrushMetadata'
import type {BuiltinAttr} from './sculptcore/mesh/BuiltinAttr'
import type {BrushStrokeDriver} from './sculptcore/brush/BrushStrokeDriver'

export type {DrawCommand} from './sculptcore/gpu/DrawCommand'
export type {AttrData} from './sculptcore/mesh/AttrData'
export type {SpatialTree} from './sculptcore/spatial/SpatialTree'
export type {float4} from './litestl/math/float4'
export type {DynTopoParams} from './sculptcore/dyntopo/DynTopoParams'
export type {BrushProgram} from './sculptcore/brush/BrushProgram'
export type {CastRayIsect} from './sculptcore/spatial/CastRayIsect'
export type {AttrGroup} from './sculptcore/mesh/AttrGroup'
export type {AttrRef} from './sculptcore/mesh/AttrRef'
export type {Multires} from './sculptcore/subdiv/Multires'
export type {Buffer} from './sculptcore/gpu/Buffer'
export type {FaceData} from './sculptcore/mesh/FaceData'
export type {Mesh} from './sculptcore/mesh/Mesh'
export type {DabSample} from './sculptcore/brush/DabSample'
export type {AABB} from './litestl/math/AABB'
export type {Brush} from './sculptcore/brush/Brush'
export type {float3} from './litestl/math/float3'
export type {EdgeData} from './sculptcore/mesh/EdgeData'
export type {DrawBatch} from './sculptcore/gpu/DrawBatch'
export type {TextureProgramParam} from './sculptcore/brush/TextureProgramParam'
export type {AttrDef} from './sculptcore/gpu/AttrDef'
export type {VdmStore} from './sculptcore/vdm/VdmStore'
export type {DrawPipeline} from './sculptcore/gpu/DrawPipeline'
export type {ShaderDef} from './sculptcore/gpu/ShaderDef'
export type {VertexData} from './sculptcore/mesh/VertexData'
export type {DynTopoStats} from './sculptcore/dyntopo/DynTopoStats'
export type {BrushScalarResult} from './sculptcore/brush/BrushScalarResult'
export type {BrushAttrManifestEntry} from './sculptcore/brush/BrushAttrManifestEntry'
export type {BrushDefFlags} from './sculptcore/brush/BrushDefFlags'
export type {UniformDef} from './sculptcore/gpu/UniformDef'
export type {SpatialNode} from './sculptcore/spatial/SpatialNode'
export type {StructProp} from './sculptcore/props/StructProp'
export type {AttrPage} from './sculptcore/mesh/AttrPage'
export type {BrushUniformManifestEntry} from './sculptcore/brush/BrushUniformManifestEntry'
export type {SculptLayerSettings} from './sculptcore/mesh/SculptLayerSettings'
export type {int4} from './litestl/math/int4'
export type {UniformBlockDef} from './sculptcore/gpu/UniformBlockDef'
export type {float2} from './litestl/math/float2'
export type {MeshBatchManager} from './sculptcore/mesh/gpu/MeshBatchManager'
export type {RemeshParams} from './sculptcore/remesh/RemeshParams'
export type {SpatialShaders} from './sculptcore/spatial/SpatialShaders'
export type {CommandExecutor} from './sculptcore/brush/CommandExecutor'
export type {MeshLog} from './sculptcore/meshlog/MeshLog'
export type {GPUManager} from './sculptcore/gpu/GPUManager'
export type {CornerData} from './sculptcore/mesh/CornerData'
export type {int2} from './litestl/math/int2'
export type {UniformBlockInstance} from './sculptcore/gpu/UniformBlockInstance'
export type {BrushMetadata} from './sculptcore/brush/BrushMetadata'
export type {BuiltinAttr} from './sculptcore/mesh/BuiltinAttr'
export type {BrushStrokeDriver} from './sculptcore/brush/BrushStrokeDriver'

/** Note: Does not include templates */
export type AllBoundTypes = {
  'sculptcore::spatial::SpatialNode': SpatialNode
  'sculptcore::gpu::GPUManager': GPUManager
  'sculptcore::brush::BrushAttrManifestEntry': BrushAttrManifestEntry
  'sculptcore::mesh::AttrGroup': AttrGroup
  'sculptcore::dyntopo::DynTopoParams': DynTopoParams
  'sculptcore::gpu::UniformBlockDef': UniformBlockDef
  'sculptcore::gpu::DrawBatch': DrawBatch
  'sculptcore::brush::BrushUniformManifestEntry': BrushUniformManifestEntry
  'sculptcore::remesh::RemeshParams': RemeshParams
  'sculptcore::meshlog::MeshLog': MeshLog
  'sculptcore::spatial::SpatialShaders': SpatialShaders
  'sculptcore::vdm::VdmStore': VdmStore
  'litestl::math::float2': float2
  'sculptcore::brush::TextureProgramParam': TextureProgramParam
  'sculptcore::brush::BrushStrokeDriver': BrushStrokeDriver
  'sculptcore::gpu::Buffer': Buffer
  'litestl::math::int2': int2
  'sculptcore::brush::BrushDefFlags': BrushDefFlags
  'sculptcore::brush::BrushScalarResult': BrushScalarResult
  'sculptcore::spatial::SpatialTree': SpatialTree
  'sculptcore::brush::CommandExecutor': CommandExecutor
  'sculptcore::gpu::DrawPipeline': DrawPipeline
  'sculptcore::mesh::gpu::MeshBatchManager': MeshBatchManager
  'sculptcore::brush::DabSample': DabSample
  'sculptcore::mesh::AttrRef': AttrRef
  'sculptcore::dyntopo::DynTopoStats': DynTopoStats
  'sculptcore::spatial::CastRayIsect': CastRayIsect
  'sculptcore::brush::Brush': Brush
  'sculptcore::props::StructProp': StructProp
  'sculptcore::brush::BrushProgram': BrushProgram
  'sculptcore::gpu::ShaderDef': ShaderDef
  'litestl::math::float3': float3
  'sculptcore::subdiv::Multires': Multires
  'sculptcore::mesh::Mesh': Mesh
  'litestl::math::int4': int4
  'sculptcore::mesh::CornerData': CornerData
  'sculptcore::gpu::DrawCommand': DrawCommand
  'sculptcore::gpu::AttrDef': AttrDef
  'sculptcore::mesh::VertexData': VertexData
  'sculptcore::gpu::UniformBlockInstance': UniformBlockInstance
  'sculptcore::mesh::SculptLayerSettings': SculptLayerSettings
  'sculptcore::brush::BrushMetadata': BrushMetadata
  'litestl::math::float4': float4
  'sculptcore::mesh::EdgeData': EdgeData
  'sculptcore::mesh::FaceData': FaceData
}
