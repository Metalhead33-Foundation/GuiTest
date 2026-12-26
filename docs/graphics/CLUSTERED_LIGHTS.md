# Clustered lights {#doc_clustered_lights}

*Projecting light volumes into a cluster grid, on the CPU and on the GPU*

Status: note - the CPU reference lives in `Lib/Lotte/GFX/LteLightClusters.hpp` and `.cpp`, and
the GPU assignment is now dispatched by `Gfx::ClusterPass` (`GFX/LteClusterPass.hpp`) from the
embedded `light_cluster.comp` WGSL module. `Sandbox/GltfSceneView` runs the compute pass every
frame, binds its count/index storage buffers at set 3 slots 2 and 4, and the forward shader reads
those lists in cluster mode 2. The CPU-packed RGBA8 map remains the fallback for a scene whose
compute pipeline is unavailable.

## 1. Start from the question

| If you are about to… | Read |
|---|---|
| understand what one "cluster" is and how a light lands in one | §2, §3 |
| port the pass to a backend or a new language | §3, §4, §5 |
| debug a light that is lit on one driver and dark on another | §4 (depth) and §5 (capacity) |
| ask why the GPU order is not the CPU order | §5 |
| know what is deliberately missing | §7 |

## 2. The scatter, and the four cases it gets wrong

The assignment is a short scatter loop: for every light, project its bounds through the camera
frustum, convert the result to tile indices, clamp them, and append the light's index to every
tile it covered. One pass over the lights, no (cluster, light) pair table. That efficiency is
the whole point of the technique.

Four edge cases are invisible until something specific goes wrong, and §3-§5 give the rule this
implementation follows for each:

| Edge case | What it looks like at run time |
|---|---|
| Depth was used raw in `z` while `x`/`y` were converted from `[-1, 1]` to `[0, 1]` | Correct on zero-to-one depth; every light in the wrong slice on a minus-one-to-one backend |
| The range end was `floor`ed and then clamped inclusively | The far edge of a light loses one cell, so a moving light flickers at cluster boundaries |
| Capacity overflow wrote `count % perCell` | The light list holds `perCell` entries while the count keeps rising; a shader that trusts the count reads past the list |
| A box crossing the eye plane divided by a `w` near zero | The light's extent explodes or becomes NaN; the light disappears, usually only when the camera is inside it |

## 3. The CPU pass

`assignLightsToClusters` is three steps per light:

1. **Project.** `projectBounds` transforms all eight corners of the world-space AABB by the
   view-projection matrix and divides each by its own `w`. Transforming all eight matters: the
   projection of two extreme corners is only the projected box for an orthographic,
   axis-aligned case.
2. **Map to a range.** `clusterRangeFor` converts the clip-space box to cell indices:
   `u = 0.5 * x + 0.5` for the screen axes, the same for `z` when the depth convention is
   minus-one-to-one, and `z` unchanged when it is zero-to-one. A start is `floor`ed and an end is
   `ceil`ed, and the range is half-open `[begin, end)`.
3. **Scatter.** For every cell in the range, append the light index to that cell's list.

The cell linearisation is `(z * gridY + y) * gridX + x`, X fastest. Every consumer — the CPU
lists and the shader — must use that order, because a mismatch is a silently shuffled light
list, not a crash.

A range that falls completely outside the grid collapses to `begin == end` after clamping, which
is why "off-screen" needs no special case: it is an empty range.

## 4. Depth is a convention, not a number

OpenGL clip space has `z` in `[-1, 1]`; Vulkan and Direct3D have `[0, 1]`. A cluster
grid is built on top of one of them, so `ClusterGrid::depthRange` states which, and the mapping
uses it. Getting this wrong does not move lights slightly: it puts every light in the wrong
half of the volume, which reads as "clustering is broken on this backend".

`ClusterGrid` supports both uniform NDC slices and **logarithmic depth slices**
(`ClusterSliceDistribution::Logarithmic`, with `nearPlane`/`farPlane` and
`clusterSliceCoordinate`, mirrored in `ClusterComputeSettings::logarithmicSlices` and
`lambert.frag.hlsl`). Logarithmic slices keep near slices thin for view-space precision while
reusing the same scatter algorithm.

## 5. The GPU pass, and where it may differ

The compute shader is a **scatter**, not a gather: one invocation per light, exactly like the
CPU pass, so the two implementations stay readable side by side. A gather (one invocation per
cluster, looping over every light) is the other classic form; it is deterministic in ordering
but costs `clusters * lights` tests, which is what this technique exists to avoid.

| CPU | GPU |
|---|---|
| `projectBounds` | `projectBounds` (same eight corners, same `w` guard) |
| `clusterRangeFor` | the same `floor`/`ceil`/clamp expressions inline |
| `ClusterLightLists::add` | `reserveSlot`: a compare-exchange that only raises the count after the slot is claimed |
| `dropped` counter | the same counter, incremented when the slot claim fails |

The count invariant is the part that costs something on the GPU. A plain `atomicAdd` would give
every invocation a unique slot, including the ones past the capacity — and then `counts` would
exceed the list, which is the capacity defect of §2 with a different mechanism. The shader therefore
loops on `atomicCompareExchangeWeak` until it either claims a slot or finds the cluster full.

**Order is not part of the contract.** The CPU pass appends in light-index order; the GPU
appends in whatever order the invocations complete. The *set* of lights per cluster and the
counts are deterministic — with a fixed grid, projection and light list, both halves agree on
which lights touch which cell — but a renderer must not depend on `lights(cluster)[0]` being the
same index on both sides. Nothing in the pass sorts, and sorting would cost more than it buys.

A volume that crosses the eye plane is the one case where the answer is deliberately
conservative: `w` changes sign inside the box, so the projected extent is unbounded. Both halves
answer "the whole grid" rather than clamping a NaN, because every light in every cell is a
correct-but-slow frame, while a missing light is a visible bug.

## 6. What the checks pin down

`UnitTests/tests/graphics/LightClusterTests.cpp` pins the four rules: an identity projection maps the
clip volume onto the grid, a small box touches exactly one cell, a box outside the volume touches
none, the depth convention decides the slices, an eye-plane box covers everything, and a full
cluster drops instead of overwriting. `UnitTests '[shader][wgsl]'` compiles the compute shader
with `naga` and asserts that the cross-compiled GLSL keeps its workgroup size and both atomics —
the only asset in the tree that uses storage-buffer atomics.

Neither test can execute the shader; there is no headless compute backend in the gate. That is
recorded as a gap rather than hidden: the CPU pass is the executable reference, and the shader is
checked for *compilability* and for the mapping onto GLSL, not for pixels.

## 7. Deliberately not done

- **No per-cell AABB refinement.** A light that overlaps a cluster's bounding box is added to
  it; testing the light against the cell's *frustum* would cull more but costs the six
  planes per candidate.
- **No sorting, no light importance metric.** A cluster holds the first `maxLightsPerCluster`
  lights that claimed a slot, and reports the rest as dropped. Selecting the *most important*
  lights is a shading decision this layer does not make.
- **No headless compute execution in `UnitTests`.** The CPU pass is the executable reference;
  live GPU dispatch runs through `Gfx::ClusterPass` in `Sandbox/GltfSceneView` (and the
  forward shader reads the count/index storage buffers at set 3 slots 2 and 4 in cluster mode 2).

## References

- [`index.md`](index.md) — the graphics node of the note tree this page belongs to.
- `Lib/Lotte/GFX/LteLightClusters.hpp` — the CPU contract, documented declaration by declaration.
- `Lib/Lotte/GFX/LteClusterPass.hpp` — the GPU `ClusterPass` compute dispatcher.
- `Lib/Lotte/Shaders/light_cluster.comp.wgsl` — the shipped compute shader embedded by `ShaderGen`.
- `UnitTests/shaders/light_cluster.comp.wgsl` — the standalone WGSL test copy compiled with `naga`.
- `UnitTests/tests/graphics/LightClusterTests.cpp` — the executable specification of the rules.
- [`SHADERS.md`](SHADERS.md) — why a shader is compiled offline by a host tool rather than at
  run time, which is why the GPU half lives as an asset instead of as a string in the library.

