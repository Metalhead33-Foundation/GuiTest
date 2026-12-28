# Planar mirrors {#doc_mirrors}

*Straight mirrors: a reflected camera, a clip plane, and the pieces already in the tree*

Status: plan note - The library path of §3 is implemented - oblique
clipping, per-view culling and the child-target recorder; the host wiring and GPU capture pair
remain open. It answers one question: **how a straight mirror — one that reflects the viewer
and the world behind the camera — is produced without ray tracing**, and which seams own each
part. Audience: whoever records the mirror passes in a host, and whoever extends
`Gfx::ForwardPass`.

## 1. Why screen space cannot answer this

SSR/SSPR (`Shaders/ssr.comp.hlsl`, `marchScreenSpaceReflection`) marches a reflected ray
against the opaque depth buffer *on screen*. Two things are outside that buffer:

- **the viewer.** A mirror facing the camera reflects the camera — the player's body, the
  first-person weapon, everything standing behind the eye. None of it is on screen when the
  mirror fragment is shaded;
- **anything off-screen** — a wider field of view, a different viewpoint, an occluder's far
  side.

The screen-space hit therefore falls back to the environment cube or the entry colour for
exactly the geometry a straight mirror exists to show. The roadmap records the boundary in
`RENDERING_ROADMAP.md` §5.4 ("screen-space effects cannot see off-screen geometry or the
back of an occluder ... not a claim of a dynamic reflection probe").

Without tracing rays, the only mechanism that shows the viewer is a **second view of the
scene from the mirrored camera**: the planar reflection. The reflection of a planar mirror is
an exact, closed-form transform — reflect the camera across the mirror plane, render the
scene from there, clip at the mirror's plane — so it shows everything in front of the mirror
including the viewer, at the cost of one scene pass per visible mirror level.

## 2. What already exists

The tree carries every piece the plan needs; the per-view recorder is in the tree and the host
still has to supply its scene callback:

| Piece | Where | What it provides |
|---|---|---|
| Mirror camera | `GFX/LteReflection.hpp` | `PlanarReflection`, `planarReflection(camera, planePoint, planeNormal)`: plane `(n, d)`, world mirror matrix, `virtualView`, `virtualProjection`, `virtualViewProjection`, `virtualEye`, `virtualForward` |
| Mirror surfaces | `Material/LteMaterialModel.hpp` | `SurfaceFlag::Portal` (`1u << 15`) and `SurfaceFlag::Mirror` (`1u << 16`), parsed from a `.lss` surface script as `portal` / `mirror` |
| Material to quad | `GFX/LtePortalConsumer.hpp` | `isMirrorSurface()`, `portalSurfaceFromMaterial(material, modelMatrix, halfExtent)` returns a `PortalSurface` whose `kind` is `Mirror` when the flag is set |
| Child views | `GFX/LteReflection.hpp` | `buildPortalViews(camera, portals, {maxDepth})` and `buildPortalPairViews(camera, pairs, {maxDepth})` return `PortalChildView` records: `viewProjection`, split `view`/`projection` plus `depthRange`, `clipPlane`, `eye`, `windingFlipped` (odd/even mirror parity; `false` for proper rigid `det = +1` `portalTransform`), `depth`, `parent`, `portal`; an ancestor list stops infinite recursion. `portalClipViewProjection` folds the plane into an oblique near plane and `portalViewFrustum`/`portalBoundsVisible` cull against it |
| Targets | `GFX/LteReflection.hpp` | `PortalViewTargets::create(factory, width, height, levels, depthFormat)`: one `RGBA16F` colour-plus-depth (or combined depth-stencil) target per slot, `colorImage(level)` |
| Binding | `GFX/LtePortalConsumer.hpp` | `PortalTargetPolicy` (`PerDepth` default or `PerView` for multiple simultaneous same-depth portals), `PortalConsumerBinding` (`targetLevel`, `targetSlot`, `viewProjection`, `colourTarget`) and `bindPortalConsumers()` |
| Culling and recording | `GFX/LtePortalConsumer.hpp`, `GFX/LteForwardPass.*` | `cullPortalScene` returns the boxes visible to one child view; `recordPortalChildViews` clears `PortalViewTargets::target(slot)` and offers each culled draw a `PortalChildPass` (oblique `viewProjection`, `targetSlot`, propagated `windingFlipped`); `portalChildFrame` derives the child `FrameUniforms` |
| General-purpose stencil & active-pass seams | `GFX/LteRenderTarget.hpp`, `GFX/LtePostChain.hpp`, `Material/LteMaterialModel.hpp`, `GFX/LteForwardPass.hpp` | `textureFormatHasStencil`, `depthAttachmentRoleFor`, `RenderTarget::hasStencil`, independent `RenderPassOptions::clearStencil`/`storeStencil`/`clearDepthValue`/`clearStencilValue`, `HdrChainDescription::sceneDepthFormat`, `Material::StencilFaceState`/`StencilState` on `RenderState` (mapped in `pipelineStateFor` and hashed/diffed automatically), and `ForwardPass::prepareBatch`/`recordPreparedBatch` for composing multiple batches inside one open `RenderPassScope` |
| Forward sampling | `GFX/LteForwardPass.cpp`, `Shaders/lambert.frag.hlsl` | sampled-texture slot 32 is the portal/mirror target (`textures.portal`, white fallback); `materialSurface.portal.x` enables the branch and `.y`/`.z` carry `1/width`, `1/height`; the fragment samples the target at its own screen position and replaces the surface colour |
| Tests | `UnitTests` | `[reflection][planar]`, `[portal][mirror]`, `[portal][teleport][targets]`, `[portal][clip][cull]`, `[portal][targets][record]`, `[portal][material]`, `[portal][consumer][forward]`, `[portal][consumer][targets]`, `[rendertarget][gfx][stencil]`, `[postchain][stencil]`, `[forwardpass][stencil][batch]` |

So the *math* (the reflected camera and proper rigid teleport), the *description* (a flagged
mirror/portal quad), the *views* (recursive, clipped, with accurate `windingFlipped`), the
*culling/recording seam* (`recordPortalChildViews`, `PortalTargetPolicy::PerView`, and the
`PortalChildPass` callback), the *general-purpose stencil and active-pass composition seams*, and
the *sampling* (a per-draw screen-space target on the mirror surface) exist and are CPU-tested.
Warp portals (RTT or stencil) remain an **opt-in special case** for mirrors or non-Euclidean
pocket spaces—never a required world foundation (see \ref doc_level_formats §5.2). The Sandbox
still never sets `textures.portal`, and the shader's portal branch has never been exercised on a
GPU; the host traversal of `GltfSceneView` and a capture pair remain the open work.

## 3. The shape of the plan

### 3.1 Three steps per frame

1. **Collect.** Every draw whose material carries `SurfaceFlag::Mirror` becomes a
   `PortalSurface` — `portalSurfaceFromMaterial` builds it from the model matrix (local `+Z`
   is the mirror normal, the translation is the centre) and the quad's half-extent.
2. **Plan.** One `buildPortalViews(camera, portals, {maxDepth})` call returns the child views
   breadth-first: depth 0 is the mirror seen directly from the camera, depth 1 is a mirror
   seen *inside* a mirror, and so on. Each view carries the `viewProjection` to render with
   and the `clipPlane` to clip against.
3. **Record and bind.** Call `recordPortalChildViews(commands, views, targets, bounds, draw)`
   (pass `PortalTargetPolicy::PerView` when multiple portals share the same depth and each needs
   its own target slot). For every view, it clears `PortalViewTargets::target(slot)`, culls the
   scene boxes against `portalClipViewProjection(view)`, and offers each visible draw a
   `PortalChildPass` (the host records the same forward pass/MRT with `portalChildFrame`, flipping
   the front face when `windingFlipped` is true). In the main pass, give each mirror draw
   `textures.portal = targets.colorImage(slot)` from its `PortalConsumerBinding::targetSlot`.

The main pass needs no new shader branch: the mirror is an ordinary material draw, and the
portal branch already replaces its colour with the sampled target.

### 3.2 The clip plane is the one real decision

Everything on the parent eye's side of the mirror plane must not be drawn into the
reflection: the mirror surface itself, and any geometry between the mirror and the eye.

- **Recommended: an oblique near plane.** Fold the `clipPlane` into the child view's
  projection by replacing the near row with the plane's clip-space form (the classic
  Lengyel construction). It is CPU-only — nothing new in the HAL, no shader change — and it
  keeps the depth buffer ordering the remaining geometry correctly. The cost is depth
  precision *inside* the reflection, which only the reflection pass itself reads.
- **Alternative: a clip distance.** Write the plane to `SV_ClipDistance` / `gl_ClipDistance`
  in the vertex stage. It composes cleanly with several planes, but needs a clip-plane channel
  in the HAL and a vertex-shader variant, and the reflection's own depth is the thing it
  would degrade.
- **Not an option: clearing the occluded region.** It only works for the mirror's own quad,
  never for geometry that straddles the plane.

### 3.3 The winding flips with an odd number of reflections

Each mirror matrix has determinant `-1`, so a child view after an odd number of mirror bounces
(`depth` 0, 2, ...) sees every triangle with its winding reversed (`windingFlipped == true`);
an even number of bounces (`depth` 1, 3, ...) restores normal winding (`windingFlipped == false`).
Proper rigid portal-pair teleports (`portalTransform`, determinant `+1`) rotate by 180 degrees
around the exit bitangent and preserve left-right orientation and winding (`windingFlipped == false`
at every depth). When `pass.windingFlipped` is true, the child pass must declare the **opposite**
front face — `conventions().frontFace(Kld::FrontFace::Clockwise)` where the main pass declares
`CounterClockwise` — or draw two-sided. Because a front-face declaration now means the same thing
on all five backends (`GFX/LteClipSpaceConventions.hpp`), one flipped declaration covers OpenGL,
OpenGL ES, Vulkan and both Direct3D backends.

### 3.4 One convention the screen-space sampling still owes

`lambert.frag.hlsl` samples the portal target at `input.position.xy * materialSurface.portal.yz`:
the fragment's own pixel over the target size. Because the child target and the main target are
rendered on the same backend, `input.position.xy` already matches the child target's row
orientation on both OpenGL (Y-up) and Vulkan/Direct3D (Y-down), so no Y-flip is required for
same-backend sampling. One detail remains open:

- **Sampler.** The branch samples with `environmentSampler` (slot 6) rather than
  `materialSampler`. A dedicated clamp-to-edge, non-mipmapped reflection sampler (or a
  one-level target) remains the clean finish for screen-space sampling.

### 3.5 Opt-in stencil and active-pass composition seams

The same general-purpose seams that make optional stencil portals possible also support
selection masks, interior masking, decals, and multi-camera or split-viewport composition inside
one render pass:

1. **Combined depth-stencil targets.** `RenderTarget::create` picks
   `Kld::FramebufferAttachmentRole::DepthStencil` automatically for `DEPTH24_STENCIL8` and
   `DEPTH32F_STENCIL8` (and `Stencil` for `STENCIL_INDEX8`), and `HdrChainDescription::sceneDepthFormat`
   lets callers opt `HdrChain::sceneTarget()` into hardware stencil without replacing the chain.
2. **Independent clear/store control.** `RenderPassOptions::clearStencil`, `storeStencil`,
   `clearDepthValue`, and `clearStencilValue` decouple stencil from depth while keeping legacy
   positional aggregate initializers unchanged when omitted.
3. **First-class stencil state.** `Material::RenderState::stencil` (`StencilState` /
   `StencilFaceState`, reusing Kaldi's `StencilOp` and `CompareOp`) maps cleanly through
   `pipelineStateFor`, `pipelineStateHash`, `RenderStateCache`, and `MaterialPipelineCache`.
4. **Active-pass batch composition.** `ForwardPass::prepareBatch` resolves pipelines, samplers,
   fallbacks, and uploads dedicated per-batch uniform buffers outside any render pass, and
   `ForwardPass::recordPreparedBatch(target, batch, setViewport)` emits only viewport (optional),
   binds, and draws into the caller's already-open `RenderPassScope` — safe on Vulkan and
   Direct3D 12. Destroy each `PreparedBatch` outside any active render pass.

### 3.6 Resolution, recursion and budget

- **Resolution.** `PortalViewTargets` takes its own extent. A mirror is usually a fraction of
  the screen; half resolution per level is the plan's default, and it halves the fill cost of
  the extra scene pass.
- **Recursion.** `PortalViewSettings::maxDepth` defaults to 3. Depth 0 covers a mirror facing
  the camera; depth 1 pays one more scene pass per reflecting mirror; depth 2 and beyond exist
  for a corridor of facing mirrors and belong to per-scene authoring, not to the default.
- **Budget.** A frame with `k` visible child views costs `k + 1` scene renders. A host that
  wants a hard bound should cap the mirrors entered at depth 0 (nearest or largest on
  screen), not the depth.
- **What is shared.** Shadow maps, the environment cube and the cluster light map are
  view-independent and are reused untouched. A mirror view does not need its own SSAO,
  transmission resolve or temporal AA history: those are screen-space passes over the main
  view.

### 3.7 Where the passes sit, and what they must not see

- The mirror passes render the **opaque** scene into the portal target and must not recurse
  into the post chain: the reflection is sampled linearly by the mirror surface and goes
  through the main frame's own bloom, tonemap, AA and grading exactly once.
- A mirror surface is drawn twice: in a child view (reflecting *another* mirror) and in the
  main pass. The ancestor exclusion in `buildPortalViews` already bounds recursion and
  removes the mirror's own entry.
- **SSR and planar mirrors are alternatives for one surface, not layers.** The portal branch
  replaces the surface colour, so a mirror does not also run the SSR march. A mirror with no
  child view (off-screen, or beyond the depth budget) should fall back to the SSR result or
  the environment cube instead of the white placeholder — a branch choice, not a new pass.
- **Transmission** is a screen-space refraction over the main view and is unaffected. A
  transmissive surface seen *in* a mirror appears only if the child view runs its own
  resolve; it does not, and that limit belongs in the material notes rather than in a
  workaround.

### 3.8 What the plan explicitly does not do

- **No ray tracing** (`RENDERING_ROADMAP.md` §8): no BVH, no secondary rays, no hardware ray
  pipeline.
- **No curved mirrors.** A non-planar reflective surface stays SSR plus the environment
  cube; planar reflection is a property of a plane.
- **No dynamic reflection probes** for non-planar environments — a separate question (a
  captured cube per probe volume) with its own note.
- **No blurred planar reflection** in the first cut: the child target is one mip, sampled
  linearly. A rough mirror would need a blurred copy (@ref doc_blur is the family) and a
  roughness-to-mip mapping.

## 4. Work list

| # | Item | Seam | What would pin it |
|---|---|---|---|
| 1 | Oblique near-plane projection from `PortalChildView::clipPlane` | `GFX/LteReflection.hpp` | **Done**: `portalClipViewProjection`; pinned by `[portal][clip][cull]` (behind the plane is outside, in front is inside) |
| 2 | Child-view recording: traverse the scene per view, cull against the child `viewProjection`, draw into `PortalViewTargets::target(slot)` with `windingFlipped` propagated | `GFX/LtePortalConsumer.*`, `Gfx::ForwardPass`, host (`Sandbox/GltfSceneView.cpp`) | **Seam done**: `cullPortalScene`/`recordPortalChildViews`/`portalChildFrame`/`PortalTargetPolicy::PerView` (`[portal][targets][record]`, `[portal][consumer][targets]`); the Sandbox scene traversal and GPU colour comparison remain open |
| 3 | Bind `textures.portal` per mirror draw from `PortalConsumerBinding::colourTarget`; the `portal.y/z` scale is already set by `ForwardPass::record` | `Gfx::ForwardPass` | **Recorded, not GPU-pinned**: `[portal][consumer][forward]` records the binding; the GPU half needs a captured frame |
| 4 | Dedicated clamp-to-edge sampler for the portal branch (same-backend `input.position.xy` already aligns on GL and VK/D3D) | `Shaders/lambert.frag.hlsl`, `LteForwardPass.cpp` | the GL/Vulkan capture pair that pins the screen-space passes |
| 5 | Host mirror budget: visible mirrors at depth 0, half resolution, fallback to SSR or the environment on bail | host | a `--headless` capture with two facing mirrors |
| 6 | Document the `mirror` / `portal` surface flags in the `.lss` surface-script notes | `docs/graphics/MATERIALS.md` | the surface-script reference matrix in `MATERIALS.md` |

Item 1 and the library half of item 2 (plus the general-purpose stencil/active-pass seams of §3.5
and the proper rigid `portalTransform` fix) are implemented; items 3-4 need a GPU capture, item 5 is
a host policy choice, and host traversal/capture wiring for item 2 remains.

## 5. Alternatives considered and refused

| Alternative | Why not |
|---|---|
| Screen-space reflection only (today's `ssr.comp.hlsl`) | It cannot see the viewer or anything off-screen — the case a straight mirror exists for |
| Ray tracing / path tracing | Ruled out by the roadmap §8: no hardware ray pipeline and no BVH |
| Cube-map capture per mirror at load time | Static; a mirror that shows the viewer needs a per-frame view, and a cube per mirror is six passes instead of one |
| A second, mirrored copy of the scene geometry | Doubles every mirror's geometry and breaks for dynamic objects; the reflected camera is one matrix |
| A per-mirror projection matrix in the material block instead of a screen-space uv | More uniform data per mirror draw; the child view shares the parent's pixel grid, so the screen uv is free |

## 6. References

- `GFX/LteReflection.hpp` / `.cpp` - `PlanarReflection`, `PortalSurface`, `PortalChildView`,
  `buildPortalViews`, `buildPortalPairViews`, `portalClipViewProjection`, `portalViewFrustum`,
  `portalBoundsVisible`, `PortalViewTargets`, `marchScreenSpaceReflection`,
  `ScreenSpaceReflectionPass`.
- `GFX/LtePortalConsumer.hpp` / `.cpp` - `isMirrorSurface`, `portalSurfaceFromMaterial`,
  `PortalConsumerBinding`, `bindPortalConsumers`, `cullPortalScene`,
  `recordPortalChildViews`, `PortalChildPass`.
- `GFX/LteForwardPass.hpp` / `.cpp` - `MaterialTextureHandles::portal`, `portalChildFrame`, the
  `portal.y/z` scale the pass writes, and sampled-texture slot 32.
- `Shaders/lambert.frag.hlsl` - the `materialSurface.portal.x` branch and the screen-space
  sample.
- `GFX/LteClipSpaceConventions.hpp` - the front-face declaration that the mirrored view flips.
- `Material/LteMaterialModel.hpp` - `SurfaceFlag::Mirror`, `SurfaceFlag::Portal`.
- [`RENDERING_ROADMAP.md`](RENDERING_ROADMAP.md) - §5.4 (reflections and the screen-space
  boundary), the portals-and-mirrors rows of the status tables (what is Partial and what is
  open), §8 (ray tracing refused).
- [`SHADERS.md`](SHADERS.md) - the fullscreen-pass and y-flip conventions that §3.4 reuses.
- [`MATERIALS.md`](MATERIALS.md) - the material model and the `.lss` surface script.
- `UnitTests/tests/graphics/ReflectionTests.cpp`, `UnitTests/tests/graphics/RendererGeometryTests.cpp`,
  `UnitTests/tests/EngineServicesTests.cpp`, `UnitTests/tests/RendererAdvancedTests.cpp` -
  the `[reflection][planar]` and `[portal]` tests named in §2, including
  `[portal][clip][cull]` and `[portal][targets][record]`.
- Lengyel, *Oblique View Frustum Depth Projection and Clipping* - the near-plane construction
  §3.2 recommends.




