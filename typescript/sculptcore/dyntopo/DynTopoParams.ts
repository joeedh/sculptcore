/* Warning: auto-generated file! Regenerate with 'pnpm build' in 'tools/' folder. */
import type {DynTopoRegion} from './DynTopoRegion'
import type {DynTopoMode} from './DynTopoMode'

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

export interface DynTopoParams {
  [Symbol.dispose](): void
  l_max: float
  l_min: float
  mode: DynTopoMode
  grade: float
  region: DynTopoRegion
  graded_generation_scale: float
  graded_len_sq_factor: float
  graded_max_hops: int32
  graded_valence_relief: int32
  max_rounds: int32
  do_flips: boolean
  max_splits: int32
  max_collapses: int32
  do_smooth: boolean
  smooth_lambda: float
  reproject_uvs: boolean
  preserve_features: boolean
  pinch_thin: boolean
  pinch_ring_factor: float
  cull_max_faces: int32
  cull_size: float
  max_pinches: int32
  new (): DynTopoParams
  new (b: DynTopoParams): DynTopoParams
}
