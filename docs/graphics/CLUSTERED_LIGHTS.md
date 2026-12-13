# Clustered light assignment {#doc_clustered_lights}

*Projecting light volumes into a cluster grid, on the CPU and on the GPU*

Status: revision 2 — the CPU pass is implemented in `Lotte/GFX/LteLightClusters.hpp` and `.cpp`
and is covered by `UnitTests '[lotte][clusters]'`. `Sandbox/GltfSceneView` now runs the CPU
assignment each frame, packs up to three indices and a count into an RGBA8 texel, uploads that
map, and the forward shader consumes it at sampled-texture slot 6. The bounded 32-light array
remains the fallback when no cluster map is bound. The WGSL asset
`UnitTests/shaders/light_cluster.comp.wgsl` is still the offline-compiled compute-shader half;
moving the assignment itself to that dispatch is the remaining GPU-side step.

## 1. Start from the question

| If you are about to… | Read |
|---|---|
| understand what one "cluster" is and how a light lands in one | §2, §3 |
| port the pass to a backend or a new language | §3, §4, §5 |
| debug a light that is lit on one driver and dark on another | §4 (depth) and §5 (capacity) |
| ask why the GPU order is not the CPU order | §5 |
| know what is deliberately missing | §7 |

## 2. What the legacy file did

`Buzhum/Unreal/light.cpp` was a twenty-line scatter loop inside an Unreal project: for every
light, project its bounds through the camera frustum, convert the result to tile indices, clamp
them, and append the light's index to every tile it covered. Twenty lines, one pass over the
lights, no (cluster, light) pair table. That efficiency is the whole point of the technique, and
it is why the file was worth keeping rather than rewriting from a tutorial.

It also had four defects that a tutorial would not have had, and each one is invisible until
something specific goes wrong:

| Defect | What it looks like at run time |
|---|---|
| Depth was used raw in `z` while `x`/`y` were converted from `[-1, 1]` to `[0, 1]` | Correct on Unreal's zero-to-one depth; every light in the wrong slice on OpenGL/Vulkan |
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

OpenGL and Vulkan clip space has `z` in `[-1, 1]`; Direct3D (and Unreal) has `[0, 1]`. A cluster
grid is built on top of one of them, so `ClusterGrid::depthRange` states which, and the mapping
uses it. Getting this wrong does not move lights slightly: it puts every light in the wrong
half of the volume, which reads as "clustering is broken on this backend".

The grid itself is a regular lattice in normalized device coordinates. Equal cells there are not
equal cells in world space — a production renderer uses logarithmic depth slices so the near
slice is thin — but the *assignment* algorithm is identical, so this port keeps the simple grid
and says so instead of implying the slices are uniform.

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
exceed the list, which is the legacy defect with a different mechanism. The shader therefore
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

`UnitTests/tests/graphics/LightClusterTests.cpp` fixes the four repairs: an identity projection maps the
clip volume onto the grid, a small box touches exactly one cell, a box outside the volume touches
none, the depth convention decides the slices, an eye-plane box covers everything, and a full
cluster drops instead of overwriting. `UnitTests '[shader][wgsl]'` compiles the compute shader
with `naga` and asserts that the cross-compiled GLSL keeps its workgroup size and both atomics —
the only asset in the tree that uses storage-buffer atomics.

Neither test can execute the shader; there is no headless compute backend in the gate. That is
recorded as a gap rather than hidden: the CPU pass is the executable reference, and the shader is
checked for *compilability* and for the mapping onto GLSL, not for pixels.

## 7. Deliberately not done

- **No consumer.** No material, no light buffer upload, no `OpDispatch` recording. The pass
  returns lists; a renderer still has to bind them and shade with them.
- **No logarithmic depth slices.** The grid is uniform, as §4 says.
- **No per-cell AABB refinement.** A light that overlaps a cluster's bounding box is added to
  it; testing the light against the cell's *frustum* would cull more but costs the six
  planes per candidate.
- **No sorting, no light importance metric.** A cluster holds the first `maxLightsPerCluster`
  lights that claimed a slot, and reports the rest as dropped. Selecting the *most important*
  lights is a shading decision this layer does not make.
- **No test that executes the compute shader.** Recorded above, and in the `Lotte` module page.

## References

- [`index.md`](index.md) — the graphics node of the note tree this page belongs to.
- `Lotte/GFX/LteLightClusters.hpp` — the CPU contract, documented declaration by declaration.
- `UnitTests/shaders/light_cluster.comp.wgsl` — the GPU half, compiled offline by the same rule
  as the other test shaders.
- `UnitTests/tests/graphics/LightClusterTests.cpp` — the executable specification of the repairs.
- Git history of the `AssetStreamingMkII` branch — the commits that ported `light.cpp`.
- [`SHADERS.md`](SHADERS.md) — why a shader is compiled offline by a host tool rather than at
  run time, which is why the GPU half lives as an asset instead of as a string in the library.

