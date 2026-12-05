/* Warning: auto-generated file! Regenerate with 'pnpm build' in 'tools/' folder. */
import type {TextureProgramParam} from './TextureProgramParam'
import type {BrushScalarResult} from './BrushScalarResult'
import type {FalloffKind} from '../gpu/FalloffKind'
import type {FalloffShape} from '../gpu/FalloffShape'
import type {TexCoordSpace} from './TexCoordSpace'
import type {float3} from '../../litestl/math/float3'
import type {StructProp} from '../props/StructProp'
import type {float4} from '../../litestl/math/float4'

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

export interface Brush {
  [Symbol.dispose](): void
  falloffCurveSize: float
  falloff_shape: FalloffShape
  falloff_kind: FalloffKind
  strength: float
  radius: float
  spacing: float
  planeoff: float
  autosmooth: float
  invert: boolean
  mu: float
  nu: float
  unboundedExtent: float
  pinch: float
  planeHeight: float
  planeDepth: float
  rotateAngle: float
  projection: float
  rake: float
  reproject_uvs: boolean
  automask_cavity: boolean
  cavity_factor: float
  cavity_blur_steps: int32
  cavity_inverted: boolean
  cavity_use_curve: boolean
  cavityCurveSize: float
  automask_view_normal: boolean
  cull_backfaces: boolean
  view_normal_limit: float
  view_normal_falloff: float
  viewDir: float3
  enhance_rings: int32
  enhance_inner: int32
  grabFrom: float3
  grabTo: float3
  falloff_dir: float3
  falloff_extent: float3
  falloff_roundness: float
  planeSide: float
  strokeDir: float3
  strokeDirHostSet: boolean
  wingAngle: float
  wingNormalA: float3
  wingNormalB: float3
  activeGroup: int32
  brushColor: float4
  mixMode: int32
  tex_width: int32
  tex_height: int32
  coord_space: TexCoordSpace
  tex_repeat: float
  props: StructProp
  texture_script_error: string
  setNamedFloat(slot: int32, value: float): void
  getNamedFloat(slot: int32): float
  setFalloffCurveEntry(i: int32, f: float): void
  setCavityCurveEntry(i: int32, f: float): void
  replaceFalloffCurveChecked(samples: float[]): boolean
  replaceCavityCurveChecked(samples: float[]): boolean
  setTexture(width: int32, height: int32, pixels: float[]): void
  clearTexture(): void
  setTextureScript(source: int8[]): boolean
  clearTextureScript(): void
  textureParamCount(): int32
  queriedTextureParamEntry(i: int32): TextureProgramParam | undefined
  setTextureParamAt(i: int32, value: float): boolean
  setTextureRampAt(i: int32, lut: float[]): boolean
  evalTextureAt(
    px: float,
    py: float,
    pz: float,
    nx: float,
    ny: float,
    nz: float
  ): float
  textureUsesMap(): boolean
  loadProps(): void
  writeProps(): void
  writeDabProps(): void
  pushDeviceInput(type: int32, value: float): void
  clearDeviceInputs(): void
  clearPropDynamics(propId: int32): void
  addPropDynamic(
    propId: int32,
    deviceType: int32,
    mixMode: int32,
    mixFactor: float
  ): void
  setPropDynamicSample(
    propId: int32,
    deviceType: int32,
    i: int32,
    n: int32,
    value: float
  ): void
  clearPropDynamicsByName(name: string): void
  addPropDynamicByName(
    name: string,
    deviceType: int32,
    mixMode: int32,
    mixFactor: float
  ): void
  setPropDynamicSampleByName(
    name: string,
    deviceType: int32,
    i: int32,
    n: int32,
    value: float
  ): void
  setPropsParent(parentProps: StructProp): void
  clearPropsParent(): void
  replaceCommonResponseDynamicsChecked(
    propId: int32,
    scalarType: int32,
    devices: int32[],
    modes: int32[],
    factors: float[],
    enabled: int32[],
    offsets: int32[],
    samples: float[],
    kinds: int32[],
    parameters: double[]
  ): int32
  configurationGeneration(): uint64
  readCommonScalarChecked(
    propId: int32,
    scalarType: int32,
    evaluate: boolean
  ): BrushScalarResult
  writeCommonScalarChecked(
    propId: int32,
    scalarType: int32,
    value: double
  ): int32
  configureCommonDynamicChecked(
    propId: int32,
    scalarType: int32,
    device: int32,
    mode: int32,
    factor: float
  ): int32
  enableCommonDynamicChecked(
    propId: int32,
    scalarType: int32,
    device: int32,
    enabled: int32
  ): int32
  moveCommonDynamicChecked(
    propId: int32,
    scalarType: int32,
    device: int32,
    index: int32
  ): int32
  clearCommonDynamicsChecked(propId: int32, scalarType: int32): int32
  replaceCommonDynamicTableChecked(
    propId: int32,
    scalarType: int32,
    device: int32,
    samples: float[]
  ): int32
  setCommonDynamicSampleChecked(
    propId: int32,
    scalarType: int32,
    device: int32,
    index: int32,
    count: int32,
    value: float
  ): int32
  replaceCommonDynamicsChecked(
    propId: int32,
    scalarType: int32,
    devices: int32[],
    modes: int32[],
    factors: float[],
    enabled: int32[],
    offsets: int32[],
    samples: float[]
  ): int32
  new (): Brush
}
