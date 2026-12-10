# DynaLink Voxel data structure and operators

A DynaLink Voxel volume stores 8×8×8 blocks, the same size as the default OpenVDB leaf node, but it is **not a tree**. There is a single level of blocks, and a page table maps a block coordinate directly to the block's slot in the buffers.

This page is an English overview of the draft spec in [volume.md](volume.md). The spec is authoritative. This repository contains the design only.

## Looking up a voxel

```mermaid
flowchart LR
    A["voxel ijk"] --> B["block B = floor(ijk / 8)<br/>offset l inside the block"]
    B --> C{"page table<br/>B → slot s"}
    C -- found --> D["attribute buffer<br/>[s × 512 + l]"]
    C -- "not active" --> E["background value"]
```

1. Block coordinate: `B = floor(ijk / 8)`. Voxel coordinates are int32 and may be negative.
2. Offset inside the block: `l = x + 8 × (y + 8 × z)`, where `(x, y, z) = ijk − 8B`.
3. Look up `B` in the page table to get the slot `s`. If the block is not active, the read returns the background value.
4. The value is at `s × 512 + l` in the attribute buffer.

Reads outside the bounds, when bounds are set, follow the attribute's border mode first (see below).

Blocks are activated and freed as a whole. The first version has no per-voxel active mask. A dense volume is just a state: bounds are set, every block inside them is active, and nothing is pruned.

## Storage

| Part | Content |
| --- | --- |
| Block table | slot → block coordinate |
| Page table | block coordinate → slot. A flat array when the volume has bounds, an open-addressing hash table on the GPU when it has none |
| Free slots | freed blocks, reused by the next activation |
| Attribute buffers | one buffer per attribute, indexed by `slot × 512 + offset` (structure of arrays across attributes) |

All attributes of a volume share one set of active blocks.

## Transform and bounds

- `transform` maps voxel coordinates to world coordinates. It can be affine or a frustum transform.
- `bounds` is optional: a half-open box `[lo, hi)` in voxel coordinates.

## Attributes

| Field | Values | Meaning |
| --- | --- | --- |
| name | e.g. `density`, `vel` | |
| type | `float`, `float2`, `float3`, `float4`, `int` | |
| `background` | same as the type | value read where no block is active |
| `border` | `constant`, `repeat`, `streak`, `sdf` | how reads behave outside the bounds |
| `at` | `center`, `faces` | values at voxel centers, or at face centers (MAC grid) |

Border modes:

- `constant` returns the background value.
- `repeat` wraps the coordinate around the bounds.
- `streak` clamps to the nearest position inside.
- `sdf` clamps, then adds the world-space distance to the clamped position.

With `at = faces`, component `a` sits on the low face of voxel `ijk` along axis `a`. The outermost high face belongs to the voxel at index `hi`, so face attributes are valid on `[lo, hi]` along their axis.

Sampling is trilinear over 8 neighbors, and each neighbor follows the read rules above. A center value of voxel `ijk` sits at `ijk + ½`.

## Compared with OpenVDB

| | OpenVDB (default configuration) | DynaLink Voxel |
| --- | --- | --- |
| Hierarchy | root → 32³ internal → 16³ internal → 8³ leaf | page table → 8³ block |
| Finding a block | walk down the tree | one page table lookup |
| Active state | one bit per voxel | per block |
| Constant regions | tile values, no leaf allocated | none; the block is still allocated |
| Several attributes | one tree per grid | shared blocks, one buffer per attribute |
| Bounds and border modes | not part of the grid | built in, taken from dense volumes |

The cost: over very large extents a flat page table uses more memory than a tree. The gain: one lookup locates a block on the GPU.

## Operators

Kernels visit voxels in active blocks only. Before a kernel runs, the host dilates the write target by the kernel's read radius.

| Operator | Effect |
| --- | --- |
| Activate | activate the bounds, another volume's active region, or blocks near geometry |
| Dilate | grow the active region by n voxels, rounded up to whole blocks |
| Prune | free blocks whose attributes all equal the background within a tolerance |
| Auto Prune | per-volume switch; off keeps the volume dense |
| Set Bounds / Clear Bounds | add or remove bounds; without them every border is `constant` |
| Resample | resample attributes to another transform or resolution |
| Combine | merge two volumes (union, intersection, or A's region), then compute per voxel |

The planned operator set also covers what Houdini's dense volume and VDB nodes do:

| Group | Operators |
| --- | --- |
| Creation | Create, Rasterize Mesh, Rasterize Points |
| Per voxel | DLK kernels ([kernel-language.md](kernel-language.md)), Combine, Merge |
| Filtering | mean, Gaussian, median, arbitrary convolution |
| Calculus | gradient, divergence, curl, Laplacian, curvature, length |
| Flow | advect, trail, Poisson solve (FFT or conjugate gradient), FFT |
| Level sets | renormalize, reshape, smooth, morph, extrapolate, segment, SDF booleans |
| Output | isosurface mesh, spheres, 2D slice, reduce (min, max, mean, sum) |

The [coverage table in volume.md](volume.md) maps each Houdini node to an operator.
