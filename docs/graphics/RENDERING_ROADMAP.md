# Rendering roadmap {#doc_rendering_roadmap}

*Architecture, tier dependencies, design rulings, and open work for Lotte's renderer*

Status: living roadmap — Tiers 0–5 and most of Tier 6 are implemented. This note owns
architectural policy, tier dependencies, deliberate refusals, and open work; per-header
inventories live in `\ref mod_lotte`, and deep dives live in the owning graphics notes (§2).

Audience: whoever picks the next rendering feature, checks whether one is planned or refused,
or reconciles a cross-cutting graphics contract.

## 1. Status words, and what "planned" costs

| Word | Meaning |
|---|---|
| **Ready** | Every prerequisite is in the tree; work is composition plus shader wiring. |
| **Seam** | One named interface is missing (§3). Everything else exists and is tested. |
| **Planned** | Shape is understood, but dependencies are at least one tier away (§4). |
| **Deferred** | Deliberately not planned or out of scope, with the reason recorded (§8). |

Two rules keep this honest:

1. A technique is only **Ready** when its CPU half can be tested without a GPU (for example
   light clusters, frustum/occlusion gates, frame-graph scheduling, BRDF/tonemap math).
2. This roadmap never promises a *stub*. Interfaces without an implementation and test are
   dead weight; headers state contracts someone implements, and features land with proofs (§9).

## 2. Foundation and owning notes

Rather than duplicating `Lib/Lotte/README.md`, this table points each rendering subsystem to
its owning design note and primary header family.

| Area | Owning note / module | Primary scope |
|---|---|---|
| Per-header inventory | `\ref mod_lotte` | Full `Lib/Lotte/` API surface and shader count |
| Materials & surface script | [`MATERIALS.md`](MATERIALS.md) | `MaterialDescription`, `.lss` dialect, BSDF matrix, skinning, instancing |
| Texture bindings & arrays | [`TEXTURE_SLOTS.md`](TEXTURE_SLOTS.md) | 32-slot forward layout, 29 `Material::TextureSlot`s, 14 `MaterialFeature` bits |
| Culling & occlusion | [`CULLING.md`](CULLING.md) | Frustum, anti-portals, sector-portal graph, low-poly occluders, Hi-Z pyramid/trace |
| Clustered lighting | [`CLUSTERED_LIGHTS.md`](CLUSTERED_LIGHTS.md) | Log-depth cluster grid, CPU reference, `ClusterPass` compute shader |
| Frame graph & executor | [`FRAME_GRAPH.md`](FRAME_GRAPH.md) | Linear scheduler, hazards, `FrameGraphExecutor` barriers & transient aliasing |
| Blur & bloom kernels | [`BLUR.md`](BLUR.md) | Separable/compute blur, energy-conserving bloom, DOF bokeh |
| Mirrors & portals | [`MIRRORS.md`](MIRRORS.md) | Oblique clip projection, recursive child views, `LtePortalConsumer` |
| Shaders & provenance | [`SHADERS.md`](SHADERS.md), [`OFFLINE_SHADERS.md`](OFFLINE_SHADERS.md), [`SHADER_PROVENANCE.md`](SHADER_PROVENANCE.md), [`SHADER_CACHE.md`](SHADER_CACHE.md) | HLSL authoring, `ShaderGen` offline SPIR-V embedding, five-target matrix, caches |
| Kaldi HAL & backends | [`KALDI_TUTORIAL.md`](KALDI_TUTORIAL.md), [`BACKEND_MATRIX.md`](BACKEND_MATRIX.md), [`DIRECT3D_NATIVE.md`](DIRECT3D_NATIVE.md) | Command vocabulary, render passes, barriers, ES 3.2 floor, D3D native validation |

The portability floor is five targets: **Vulkan 1.0, OpenGL 4.5, OpenGL ES 3.2 (ESSL 3.20),
Direct3D 11 SM 5.0, and Direct3D 12**. Because the ES target is 3.2 (not 3.1), image atomics,
sample variables, and tessellation stages are core rather than extension-gated.

## 3. The three foundational seams (landed)

Every family in §5 hangs off these three landed seams.

### 3.1 A camera

*Landed (`GFX/LteCamera.hpp`).* Wraps `GFX/LteClipSpaceConventions.hpp` with view/projection
matrices, near/far planes, clip depth form (`ZeroToOne` for pipelines; `MinusOneToOne` only
for CPU consumers documenting GL conventions), viewport, Gribb-Hartmann `frustum()` for the
culler, and `rayThroughPixel()` for 3D picking.

### 3.2 A pass that owns a target

*Landed (`GFX/LteRenderTarget.hpp`, `GFX/LteFrameGraphExecutor.hpp`).* `RenderTarget` owns
colour/MRT/depth-stencil/MSAA attachments, load/store policies, and `resolve`; `RenderPassScope`
brackets `OpBeginRenderPass`/`OpEndRenderPass`. `FrameGraphExecutor` lowers a `LinearFrameGraph`
plan into `OpImageBarrier`/`OpBufferBarrier` emission, physical transient aliasing, debug labels,
and dead-pass skipping.

**Scissor invariant:** `RenderTarget::beginPass` records a scissor covering the full target
before `OpBeginRenderPass`. The GUI and text passes leave the GL scissor test enabled with
their last clip rectangle; without resetting it, smaller targets (such as shadow maps) would
clear and draw only inside the previous rectangle.

### 3.3 A surface function

*Landed (`Material/LteShading.hpp`, `Material/LteMaterialSurface.hpp`, `GFX/LteForwardPass.hpp`,
`GFX/LteDeferredPass.hpp`).* One shading contract turns a sampled `MaterialDescription` plus
surface point into linear outgoing radiance:

```text
shade(MaterialSample, SurfaceInputs, LightSet) -> vec3
```

Forward (`lambert.frag.hlsl`), deferred (`deferred_lighting.comp.hlsl`), and GPU-driven passes
share `pbr_shading.hlsl` so deferred rendering never becomes a second shading model.

| `MaterialDescription` field | Shading input | Role |
|---|---|---|
| `baseColourFactor` x base-colour texture x vertex colour | linear albedo | diffuse term, metallic `F0` |
| `metallicFactor`, `roughnessFactor` | metallic, perceptual roughness | `F0` mix, GGX `alpha = roughness^2` |
| `normalScale` x normal texture | tangent-space normal | TBN, geometric vs shading normal |
| `occlusionStrength` x occlusion texture | AO | scales indirect diffuse; combines with SSAO (§5.4) |
| `emissiveFactor` x `emissiveStrength` | emission in reference whites of 100 nits (`EmissiveReferenceNits`) | added post-lighting, pre-fog/tonemap; `1.0` = 100 nits |
| `alphaMode` / `alphaCutoff` / `baseColourFactor.a` | coverage | discard, hashed alpha, A2C, or transparency queue (§5.6) |
| `SurfaceFlag::Unlit` | bypass | returns base colour unlit |
| `DoubleSided` | normal flip | single `gl_FrontFacing` branch |

## 4. The spine

The tiers are a **constraint graph**, not a schedule: a feature never depends on a later tier.

| Tier | Contents | Status | Depends on |
|---|---|---|---|
| **0 - Something visible** | Camera, `RenderTarget`, depth/cull state, opaque forward pass, directional light, Lambert/unlit | **Landed** | §3.1–§3.3 |
| **1 - Correct surfaces** | Cook-Torrance GGX, normal mapping, linear/sRGB pipeline, directional shadow map, alpha test | **Landed** | Tier 0 |
| **2 - HDR and post chain** | `RGBA16F` target, tonemapping, bloom, auto exposure, grain, dither/VDR, SMAA/TAA, DOF, motion blur | **Landed** *(10-bit display unvalidated)* | Tier 1 |
| **3 - Transparency** | Sorted blending, hashed alpha (screen & object space), A2C, WBOIT, layered WBOIT, moment OIT | **Landed** | Tiers 0–2 |
| **4 - Many lights & environment** | Clustered forward, LTC area lights, IBL prefilter + BRDF LUT, skybox, reflection probes, instancing | **Landed** | Tier 1 |
| **5 - Deferred & screen space** | 4-MRT G-buffer + clustered deferred, SSAO/HBAO/SAO/GTAO, stochastic SSR, decals | **Landed** *(Sandbox switch open)* | Tiers 1, 2, 4 |
| **6 - GI & advanced** | Radiance cascades, irradiance probes, chunked grass, ocean, particles, froxel fog, GPU cull, Hi-Z, scene paging | **Mostly landed** *(§10.1)* | Tier 5 + compute |

**Why transparency (Tier 3) sits above HDR (Tier 2):** linear HDR forward blending and OIT
resolves both operate in HDR space before tonemapping, so the HDR target contract must exist
first.

## 5. The families

### 5.1 Surface detail: bump, normal, parallax, shells, displacement

- **Implemented:** Normal mapping (`normalScale`, TBN), height/parallax & silhouette POM, shell
  texturing (`Gfx::ShellPass` with `VertexStepMode::Instance`), detail maps, decal mesh pass
  (`bindDecalMaterials`, `DecalMeshPass`), and Bezier patch streaming (`buildBezierPatchStream`
  turns `MeshData::patches()` into vertex/index streams).
- **Texture-slot budget:** Managed exclusively in [`TEXTURE_SLOTS.md`](TEXTURE_SLOTS.md) (all 32
  forward slots assigned; zero headroom).
- **Open:** None for core shader paths; hardware tessellation quality tiers remain optional.

### 5.2 Lighting and the BRDF ladder

- **Implemented:** Lambert, Cook-Torrance GGX with height-correlated Smith visibility, Schlick
  Fresnel, clearcoat/sheen/iridescence/specular/anisotropy/transmission/volume lobes
  (`Material/LteMaterialSurface.hpp`), multiscatter energy compensation, LTC area lights
  (`Material/LteLtc.{hpp,cpp}`, `ltc_quad.hlsl`), split-sum IBL (`Gfx::IblPrefilterPass`,
  six-layer `Texture2DArray`s + BRDF LUT at slots 12–14), and logarithmic clustered forward
  shading (`Gfx::ClusterPass`).
- **Owning docs:** BSDF/extension matrix in [`MATERIALS.md`](MATERIALS.md) §5.1; cluster grid
  math in [`CLUSTERED_LIGHTS.md`](CLUSTERED_LIGHTS.md).

### 5.3 Shadows

- **Implemented:** Directional `ShadowPass` with `CascadeShadowAtlas` (practical splits,
  fixed-grid light-box texel snapping, radius quantisation `0.05`, split-band blending via
  `selectCascade`), perspective spot shadow map, point-light shadow atlas, skinned shadow
  casters (`shadow_skinned[_dq][_tex].vert`), instanced shadow casters
  (`shadow_instanced.vert`), `ShadowQualityTier` presets (`Low`/`Medium`/`High` = 2x2/3x3/5x5),
  and `ShadowFilterMode::Pcf`/`Pcss`/`Vsm` in `shadow_visibility.hlsl` (CPU twins
  `visibilityPcss`/`visibilityVsm`). Stencil shadow volumes stay deferred (§6).
- **Open — camera-motion stability (observed fizzing):** Shadows are stable for a static camera
  but crawl/sparkle during camera motion because (1) projected receiver lookup shifts across
  texel boundaries, (2) cascade footprints/splits change with view rotation, (3) fixed 1024
  resolution spans a variable world footprint, (4) fixed depth/slope bias lets grazing surfaces
  pop, and (5) animated casters rewrite shadow content every frame.
  - *Candidate directions (not yet selected):* receiver lattice snapping, cascade footprint
    tuning/resolution, wider Poisson/rotated PCF or VSM/ESM, normal-offset & receiver-plane
    depth bias, temporal shadow reprojection via TAA, and bounded screen-space contact shadows.
    (Box-mipmapped depth leaks across silhouettes; only min/max hierarchies are conservative.)
  - *Measurement seam (landed):* `Gfx::measureShadowStability` (`GFX/LteShadowStability.hpp`)
    plus `Sandbox --headless --fixed-dt --shadow-report` and
    `Sandbox/headless/shadow_{static,translate,rotate}.json`. Numeric capture comparison and
    final filter/bias selection remain open (§10.1).

### 5.4 Ambient occlusion and reflections

- **Implemented:** Forward MRT producer (HDR colour, world-space geometric normal, indirect-only
  ambient) feeding `Gfx::SsaoPass` with `SsaoVariant::{Ssao, Hbao, Sao, Gtao}` in world space
  (never attenuating direct sunlight); stochastic SSR pass + bounded screen-space refraction
  (`Material/LteTransmission.hpp`: `ScreenSpace`/`Cubemap`, `Solid`/`Thin`); reflection probes;
  and planar mirror/portal child views (`GFX/LtePortalConsumer.hpp`).
- **Policy boundary:** Reflections and refraction are strictly screen-space, cubemap, or planar
  child-view work — no hardware ray tracing (§8).
- **Owning docs:** Planar mirrors/portals in [`MIRRORS.md`](MIRRORS.md); depth pyramid and
  Hi-Z trace in [`CULLING.md`](CULLING.md).
- **Open:** Mirror host child-view wiring in `GltfSceneView`, `portal.w` y-flip/clamp, and a
  mirror GPU capture pair (§10.1).

### 5.5 Global illumination

- **Policy:** No baked per-level lightmaps — open worlds cannot pay a per-level pre-bake.
  Ambient GI uses dynamic probes and screen-space radiance cascades.
- **Implemented:**
  - `IrradianceProbeGrid` + `ProbeUpdatePass` (multi-light/multi-bounce compute update bound in
    forward shader).
  - `RadianceCascadeProducerPass` (`GFX/LteRadianceCascades.hpp`,
    `radiance_cascade_producer.comp.hlsl`).
  - **Deferred shading (Tier 5):** `LteDeferredPass` (`GFX/LteDeferredPass.{hpp,cpp}`,
    `gbuffer.frag.hlsl`, `deferred_lighting.comp.hlsl`, `LteDeferredDetail.{hpp,cpp}`) — 4-MRT
    G-buffer, clustered compute lighting sharing `pbr_shading.hlsl`, `recordWithWboit`, and CPU
    twins (`packGBuffer`/`unpackGBuffer`/`shadeDeferredSample`).
- **Open:** Wiring `RadianceCascadeProducerPass` into Sandbox `HdrChain` + wall-clock GPU
  profiling, and wiring Sandbox's `sRenderer=deferred` switch (`GameSystem.cpp`) to
  `LteDeferredPass` (§10.1).

### 5.6 Transparency, and whether deferred kills it

**Implemented:** `TransparencyQueue` (back-to-front sorted blend), `AlphaTestState`,
screen-space and object-space hashed alpha (`hashedAlphaObjectSpace`, `procObjectSpaceNoise`
for TAA-off stability), `BlendState::alphaToCoverage` + `coverage_probe.frag.hlsl`
(`SV_Coverage`), `WboitPass` (1-pass emit + resolve, normalized view-space weight curve
`WboitWeightRange`, shared opaque depth), layered stochastic WBOIT (1–3 layers,
`wboit_resolve_layered.comp`), and moment-based OIT (`WboitTier::Moment`, 2x `RGBA16F`,
`moment_emit.frag`, `moment_composite.frag`, `moment.resolve`).

**Deferred vs OIT compatibility:**

| Technique | Forward | Deferred | GLES 3.2 | Why |
|---|---|---|---|---|
| Sorted blending | yes | transparents stay forward | yes | Needs per-frame ordering. |
| Alpha test | yes | forward transparent or coverage stage | yes | Single-layer G-buffer holds one fragment per pixel. |
| Hashed alpha | yes | yes (needs TAA or object-space noise) | yes | Coverage hash reads screen or object position. |
| Weighted blended OIT | yes | yes (extra accumulation targets) | yes | Pure additive sums; order-independent. |
| Layered WBOIT | yes | yes | yes (bandwidth cost) | `k` separate layer targets respect ES 3.2's 4-attachment floor. |
| Depth peeling / linked lists | yes | needs A-buffer / visibility buffer | 32-bit atomics only | No 64-bit atomics on ES 3.2; per-pixel node pools are unbounded (§8). |
| Stochastic transparency | yes | yes (MSAA target + resolve) | yes | ES 3.2 has core sample variables. |

**Decision:** Deferred costs alpha-tested foliage in the G-buffer, *not* OIT. The canonical
deferred pairing is **deferred opaque + forward transparent with WBOIT** (`recordWithWboit`),
reusing the §3.3 surface function unchanged.

### 5.7 Post-processing: HDR, tonemapping, bloom, DOF, motion blur, grain

| Pass / feature | Status | Owning header / shader |
|---|---|---|
| HDR target & chain | Landed | `GFX/LtePostChain.hpp` (`RGBA16F` scene, `RGBA8U`/`RGB10A2U` LDR) |
| Tonemapping (Reinhard, ACES, Hable, Lottes, Uchimura) | Landed | `GFX/LteColorGrading.hpp`, `grading.comp.hlsl` |
| Auto exposure (256-bin histogram, EV100 meter + readback) | Landed | `GFX/LteAutoExposure.hpp`, `exposure_*.comp.hlsl` |
| Bloom (energy-conserving mip pyramid) | Landed | `GFX/LtePostChain.hpp`, `bloom_*.comp.hlsl` (see [`BLUR.md`](BLUR.md)) |
| Ordered & blue-noise dither / 10-bit output (`RGB10A2U`) | Landed *(10-bit unvalidated)* | `GradeSettings::ditherDepth`, `HalCapabilities::presentationFormat` |
| SMAA 1x (embedded AreaTex/SearchTex) | Landed | `Gfx::SmaaPass`, `smaa_*.hlsl` |
| TAA (Halton jitter + 3x3 clamp) | Landed | `GFX/LteTaa.hpp`, `taa.comp.hlsl` |
| Depth of field (thin-lens + bokeh) | Landed | `GFX/LteDofPass.hpp`, `GFX/LteBokehDof.hpp`, `bokeh_*.comp.hlsl` |
| Motion blur (camera + rigid/skinned/morph velocity) | Landed | `GFX/LteMotionBlurPass.hpp`, `velocity_dynamic*.vert.hlsl` |
| Light shafts (god rays) & lens flare & film grain | Landed | `GFX/LteGodRays.hpp`, `lens_flare.comp.hlsl`, `GradeSettings` |
| Selection outline | Landed | `GFX/LteOutlinePass.hpp`, `outline.frag.hlsl`, `outline.comp.hlsl` |

**Exposure & emissive unit contract:** `Material::EmissiveReferenceNits = 100`. The bloom
bright-pass threshold lives in *exposed* units (`bloomPrefilter(hdr, settings, exposure)`), so
the effective scene-radiance threshold is `threshold / exposure` — stopping down suppresses
glow cleanly without magic shader constants.

**Open:** Validate the opt-in `bTenBitOutput` / `RGB10A2U` path on a real 10-bit display (§10.1).

### 5.8 Geometry, scale and picking

- **Instancing (landed, Tier 4):** Both vertex-stream (`Kld::VertexStepMode::Instance`, used by
  `ShellPass`/`GrassDraw`) and SSBO (`ForwardPass::createInstanced`,
  `ShadowPass::createInstanced`, `ForwardPass::createInstancedMorphed`, `EXT_mesh_gpu_instancing`)
  paths work across all backends.
- **GPU-driven draws (partial, Tier 6):** `GpuCullPass` (`gpu_cull.comp.hlsl`, shared
  `procClipBoxVisible`) and chunked grass (`GFX/LteGrass.{hpp,cpp}`, `grass_scatter.comp`,
  `grass_cull.comp`, `grass_compact.comp`, `GrassDraw`) are landed. General multi-mesh GPU
  compaction remains open (§10.1).
  - **Owner ruling (2026-12-24): a single draw call for the whole level is not a goal.**
    Merging a level into one mesh destroys frustum/occlusion culling, early-Z ordering,
    per-material state, and chunk streaming. The desired pattern is a static vertex buffer with
    a per-frame compacted index list (the grass pattern). Level spatial structures (BSP,
    sectors, grids) stay outside Lotte ([`CULLING.md`](CULLING.md) §6).
- **LOD (seam landed; producer open):** `screenSpaceError`, `selectLod`, `LodChain`, and
  `LodSelector` (with hysteresis/debounce) are landed and used by `GrassDraw`. The planned
  mesh producer is **automatic offline LOD generation** (QEM edge-collapse / clustering
  preserving open boundaries, UV seams, normals/tangents, material/submesh splits, cutout
  silhouettes, vertex colours, skin weights, and morph boundaries, with deterministic error
  bounds) plus optional artist overrides for hero assets. Runtime generation is only a later
  option if offline caching cannot cover dynamic geometry.
- **Scene graph & streaming (landed):** `Lib/Lotte/Scene/` implements `SceneGraph` (double-precision
  TRS, `FloatingOrigin`, traversal masks, `SceneCullVisitor`, `ScenePickVisitor`,
  `SceneDrawList`, `SceneAnimationManager`, `SceneTerrainNode`, `SceneParticleNode`,
  `SceneVolumeNode`, `SceneTransformManipulator` + undo/redo, `ScenePager`, and async
  `StreamingScenePageProvider` in `LteSceneStreaming.hpp` wired to `GpuAssetStreamer`). All
  five Sandbox views feed `SceneGraph`.
- **3D picking & selection outline (landed):** `Elv::Util::Ray`, `Camera::rayThroughPixel`,
  `GltfSceneView::pick`/`select`, and `OutlinePass` (pre-bloom, post-exposure).
- **Large worlds:** `FloatingOrigin` and `FrameUniforms::worldOrigin` / `ShadowPass::setWorldOrigin`
  are landed; local-space geometry upload and a scene origin manager remain open (§10.1).
- **Other open items:** terrain height-field generation & LOD, editor ray projection (§10.1).

### 5.9 Sky, water and particles

- **Implemented:** Analytic/cubemap `SkyboxPass` (`GFX/LteSkybox.hpp`), FFT ocean & analytic
  water shaders (`GFX/LteOcean.hpp`, `GFX/LteWater.hpp`), GPU particle compute update +
  `DrawIndexedIndirect` billboards (`GFX/LteParticles.hpp`), cluster-grid 3D froxel fog
  (`Gfx::FroxelFogPass`, `fog.fill`/`fog.comp`), and box-bounded homogeneous volume
  (`GFX/LteVolume.hpp`, `volume.comp.hlsl`).
- **Open:** 3D sky-view atmospheric LUT, production particle emitter authoring/wiring, and
  world-box `FogVolumeScene` GPU fill (§10.1).

### 5.10 Colour grading (the CLUT)

*Landed (`GFX/LteColorGrading.hpp`, `Euph::Media::Image::Clut`).* Loads standard 2D tile-atlas
LUT PNGs (blue-major, `fromAtlas`) into a GPU 3D texture sampled trilinearly in the final
exposure -> tonemap -> CLUT composite (`GradeSettings::shade` CPU twin). Colour space is the
LUT's contract (log-encoded tables require log-encoded input).

**Two deliberate refusals:** no per-material grading of a deferred G-buffer (grading is a
screen-space operation), and no grading *before* bloom (bloom operates on linear light).

### 5.11 Occlusion culling: queries against a low-poly depth pyramid

*Landed and live in all five Sandbox scene views.* Low-poly occluders rasterize into
`OccluderDepthPass` (`kMaxVertices = 3072`), feeding `DepthHierarchyPass` and GPU
`HiZTracePass`/`HiZOcclusionConsumer` (`hiz_trace.comp.hlsl`, `hiz_trace_mip.comp.hlsl`)
alongside `QueryOcclusionGate` / `CompositeOcclusionGate`, `AntiPortalGate`, and
`SectorPortalGraph`. Full details, polarity rules, and culling boundaries live in
[`CULLING.md`](CULLING.md) §4.

## 6. The era checklist

Mapping a late-1990s engine feature list to its modern Lotte replacement:

| Then (1996-2003) | Now | Status |
|---|---|---|
| Software T&L, fixed-function | Vertex shaders + `VertexDescriptor` + `MaterialDescription` | **Done** |
| Baked per-level lightmaps | Dynamic `IrradianceProbeGrid` / `ProbeUpdatePass` + Radiance Cascades (§5.5) | **Partial** (RC Sandbox wiring & GPU timing open) |
| BSP tree + precomputed PVS | Frustum culling + anti-portals + sector-portal graph + Hi-Z occlusion ([`CULLING.md`](CULLING.md)) | **Done** |
| Portals and mirrors | GPU Hi-Z trace (all 5 Sandbox views) + planar reflection child views ([`MIRRORS.md`](MIRRORS.md)) | **Partial** (mirror host wiring & capture pair open) |
| Stencil shadow volumes | Cascaded/spot/point shadow maps, PCF/PCSS/VSM (§5.3) | **Done** (volumes deferred; stability tuning open) |
| Sphere/cylinder env maps | Cubemap IBL (`Texture2DArray`s) + split-sum BRDF LUT (§5.2) | **Done** |
| 8-bit framebuffer + ordered dither | HDR `RGBA16F`, filmic tonemap, ordered/blue-noise dither, `RGB10A2U` opt-in (§5.7) | **Done** (10-bit display unvalidated) |
| Fixed-function fog | Cluster-grid 3D froxel fog, `LteVolume`, screen-space light shafts `LteGodRays` (§5.7, §5.9) | **Partial** (`FogVolumeScene` GPU fill open) |
| Multitexture (D3D7) | Unified material model + `.lss` surface script ([`MATERIALS.md`](MATERIALS.md)) | **Done** |
| Sprites & CPU particles | GPU compute particles + `DrawIndexedIndirect` billboards (§5.9) | **Partial** (production emitters open) |
| Alpha-tested foliage | Hashed alpha (screen/object), A2C, TAA, WBOIT, moment OIT (§5.6) | **Done** |
| Per-model LOD chains | `screenSpaceError`, `LodChain`/`LodSelector` (§5.8) | **Partial** (offline `.lmesh` LOD producer open) |
| Keyframe vertices | Matrix/DQ joint palettes (`SSBO` + `RGBA32F`), full PBR skinned & shadow passes | **Done** |
| Backend clip-space quirks | `LteClipSpaceConventions` across all 5 targets | **Done** |
| `glBegin`/`glEnd` | Batched `GfxOp` streams + persistent buffers | **Done** |

## 7. Historical milestone: the initial five-PR bring-up

The initial bring-up that proved the §4 spine landed in five sequential PRs (details and full
current API live in `\ref mod_lotte`):

| Step | Milestone | Key files |
|---|---|---|
| 1 | `Camera`, `RenderTarget`, `RenderPassScope` | `GFX/LteCamera.hpp`, `GFX/LteRenderTarget.hpp` |
| 2 | `Material::shade` CPU twin + 9-op `ForwardPass` + HLSL `lambert.{vert,frag}` | `Material/LteShading.hpp`, `GFX/LteForwardPass.hpp` |
| 3 | Cook-Torrance GGX, tangent-space normal mapping, linear/sRGB pipeline | `Shaders/lambert.frag.hlsl`, `Material/LteShading.hpp` |
| 4 | Directional shadow map + PCF reference + slot-0 shadow binding | `GFX/LteShadowMap.hpp`, `GFX/LteForwardPass.hpp` |
| 5 | `HdrChain`: bloom, tonemap + CLUT, SMAA 1x, `LinearFrameGraph` plan | `GFX/LtePostChain.hpp`, `GFX/LteColorGrading.hpp` |

Subsequent batches added MSAA, cascades, spot/point/skinned/instanced shadows, TAA, DOF/bokeh,
motion blur + dynamic/morph velocity, auto exposure, SSAO variants, SSR, WBOIT/moment OIT,
IBL prefilter, clustered forward/deferred, `FrameGraphExecutor`, GPU culling/grass/particles,
radiance cascades, Hi-Z occlusion, `SceneGraph` + async paging, and 10-bit output opt-in.

## 8. Refused or deferred, with the reason

These are not "planned but far away"; they are decisions, and they follow from the five-target
promise (Vulkan 1.0, GL 4.5, GLES 3.2, D3D11 SM 5.0, D3D12) and from the engine's stated scope
— rasterisation, compute and screen-space work, with no hardware ray tracing and no path
tracing — rather than from taste.

| Not planned | Why | What replaces it |
|---|---|---|
| Hardware ray tracing (DXR/VK_KHR_ray_tracing) | **Rejected outright**, and not for lack of hardware: no hardware ray tracing, no full path tracing, and no software scene ray tracer or BVH secondary-ray system. Ray-*adjacent* techniques are welcome only when they are bounded screen-space or local compute/fragment work (SSR/SSPR reflection and refraction, SSAO, parallax/POM, local volume/thickness marching, radiance cascades and compute probes); they are not a second renderer. | Screen-space reflection/refraction, SSAO, radiance cascades (§5.5) and compute probes. Offline tracing only in tooling, and never as a per-level bake. |
| Mesh shaders | No GLES 3.2 or D3D11 SM 5.0 counterpart, and the geometry they replace is not our bottleneck. | Compute-based culling and `OpDrawIndexedIndirect`. |
| Bindless / descriptor indexing (bindless textures included) | **Rejected as a feature** (owner ruling, 2026-12-24) and for the HAL reason: Kaldi's design is an explicit pipeline layout with a fixed binding model, so bindless would change the contract for every backend rather than add a Lotte feature. | Explicit bindings, batched by pipeline (already the convention); per-instance culling and a compacted index list (§5.8) instead of per-instance material lookups. |
| Variable-rate shading, work graphs, sparse resources | Backend- or extension-specific; a feature that three backends cannot express is a portability trap. | Stable per-target quality tiers. |
| Volumetric/voxel GI | Screen-space and bounded local compute work is in scope; a full voxel-GI volume is not. The 3D texture plumbing (`OpCreateTexture3D`, `OpCreateTexture3D::usage`, `StorageTexture3D`) exists on GL, GLES, Vulkan and both D3D backends and the froxel fog pass now uses it (§5.9, §5.10). | Froxel volumetrics on the existing cluster grid (§5.9); screen-space GI/probes (§5.4, §5.5). |
| Cloth, hair strands, fluids as *simulation* | A physics engine is not part of this project, and a `PhysicsWorld` interface with no implementation would be a stub with a longer name (§1 refuses stubs). What the renderer owes a simulation is a **seam, not an API**: dynamic vertex/index buffers and SSBOs (present), instancing (tier 4), and a frame-graph pass the application owns (present). | The application plugs in its own solver and writes buffers, exactly as the procedural material library is consumed by writing pixels. |
| Stereo/multiview VR rendering | A swapchain and projection-matrix change per backend plus per-eye culling; valuable, but it is a platform project. | The camera abstraction (§3.1) is the prerequisite, and it is already in place. |
| Per-pixel-list A-buffers and compute sprite OIT | Shader-side 32-bit atomics exist (`InterlockedAdd` is already used by the grass compaction and the exposure histogram), but no 64-bit atomics exist on GLES 3.2, so a list head and its count must share one `uint`, and the per-pixel node pool has a worst case no forward pass can bound. | Weighted blended OIT, its layered/stochastic variant and the moment tier of §5.6. |

Two entries that used to sit in this table were **withdrawn** when the ES target was corrected
to 3.2: per-sample shading and hardware tessellation are available on all five targets, so they
are not refused — tessellation is implemented (§5.1) and stochastic transparency is a quality
tier (§5.6).

## 9. How a family becomes tested

Nothing in §5 lands without one of the three proofs this tree recognises:

1. **A CPU reference with a Catch2 test.** Every shader has a mathematical twin (BRDF, tonemap,
   cascade split, cluster assignment, occlusion, bloom, SMAA, OIT) tested without a GPU.
2. **An op-stream test.** Records a pass into a `Kld::GfxOp` batch and asserts attachment
   formats, load/store ops, barrier order, bindings, and draw ranges in headless CI.
3. **A Sandbox pixel capture.** `Sandbox --headless --steps <script.json>` drives any of the
   five 3D/level scene views with deterministic `--fixed-dt`, captures PNG/JSON outputs, and
   supports `--shadow-report` for stability metrics.

`[docs]` checks note-tree invariants and `[provenance]` re-derives shader-producer
capabilities across the five targets.

## 10. Open work

### 10.1 Open rendering and integration items

| Item | Section | Detail |
|---|---|---|
| Shadow camera-motion stability tuning | §5.3 | Run static/translate/rotate `--shadow-report` comparisons and pick final filter/bias/resolution strategy. |
| Radiance Cascade integration & profiling | §5.5 | Wire `RadianceCascadeProducerPass` into Sandbox `HdrChain` and collect wall-clock GPU timings. |
| Sandbox deferred renderer switch | §5.5 | Wire `[Graphics] sRenderer=deferred` (`Sandbox/GameSystem.cpp`) to `LteDeferredPass`. |
| Mirror host wiring & capture pair | §5.4 | Wire `textures.portal` / `PortalChildPass` in `GltfSceneView`, fix `portal.w` y-flip/clamp ([`MIRRORS.md`](MIRRORS.md) §4), add GPU capture pair. |
| General multi-mesh GPU compaction | §5.8 | Generalize the grass compaction pattern (`vote -> scan -> compact -> DrawIndexedIndirect`) to arbitrary multi-mesh instancing. |
| Offline `.lmesh` LOD simplifier/producer | §5.8 | Deterministic QEM/clustering generator preserving seams, materials, silhouettes, skin weights, and morphs, with optional artist overrides. |
| Large-world local-space upload & origin manager | §5.8 | Upload geometry relative to sector/chunk local origins and manage dynamic floating-origin rebasing. |
| Terrain height-field generation & LOD | §5.8 | Procedural height-field authoring and LOD selection on top of `SceneTerrainNode`. |
| Editor ray projection | §5.8 | Viewport-to-world manipulation ray projection feeding `SceneTransformManipulator`. |
| 3D sky-view atmospheric LUT | §5.9 | Precomputed scattering LUT complementing the analytic/cubemap skybox. |
| Production particle emitters | §5.9 | Authoring/host wiring feeding `Gfx::ParticlesPass` / `SceneParticleNode`. |
| World-box `FogVolumeScene` GPU fill | §5.9 | Populate volumetric fog densities from scene-placed world boxes. |
| Material-slot texture-array planner | §5.1 | Optional slot-pressure mitigation beyond the current 32-slot forward layout ([`TEXTURE_SLOTS.md`](TEXTURE_SLOTS.md)). |

### 10.2 Deferred / non-rendering follow-ups

- **10-bit output hardware validation (§5.7):** `RGB10A2U` / `DitherDepth::TenBit` /
  `bTenBitOutput` path is implemented; live visual validation awaits a 10-bit display.
- **Cross-platform native validation:** Windows, macOS, Android, and Wayland live rendering
  validation are tracked in [`../SDK_ROADMAP.md`](../SDK_ROADMAP.md).

## References

- [`index.md`](index.md) — graphics note-tree index.
- [`MATERIALS.md`](MATERIALS.md) — material model, `.lss` dialect, skinning, instancing.
- [`TEXTURE_SLOTS.md`](TEXTURE_SLOTS.md) — forward slot budget and texture-array study.
- [`CULLING.md`](CULLING.md) — frustum, anti-portals, sector-portal graph, occluders, Hi-Z.
- [`CLUSTERED_LIGHTS.md`](CLUSTERED_LIGHTS.md) — clustered light assignment and compute pass.
- [`FRAME_GRAPH.md`](FRAME_GRAPH.md) — frame-graph scheduler and `FrameGraphExecutor`.
- [`BLUR.md`](BLUR.md) — blur, bloom, and bokeh DOF kernels.
- [`MIRRORS.md`](MIRRORS.md) — planar mirrors and portal child views.
- [`SHADERS.md`](SHADERS.md), [`OFFLINE_SHADERS.md`](OFFLINE_SHADERS.md), [`SHADER_PROVENANCE.md`](SHADER_PROVENANCE.md), [`SHADER_CACHE.md`](SHADER_CACHE.md) — shader pipeline, provenance, and caching.
- [`../SDK_ROADMAP.md`](../SDK_ROADMAP.md) — cross-module SDK completion status.
- [`../REUSE.md`](../REUSE.md) — reuse-before-invention policy.
- `\ref mod_lotte` — authoritative per-header inventory for `Lib/Lotte/`.
- Khronos, *Physically Based Rendering in glTF* — <https://www.khronos.org/gltf/pbr/>
- J. F. Blinn, *Simulation of Wrinkled Surfaces*, SIGGRAPH 1978.
- T. Kaneko et al., *Detailed Shape Representation with Parallax Mapping*, ICAT 2001.
- N. Tatarchuk, *Dynamic Parallax Occlusion Mapping with Approximate Soft Shadows*, SIGGRAPH 2006.
- S. Jeschke, S. Mantler, M. Wimmer, *Interactive Smooth and Curved Shell Mapping*, EGSR 2007.
- Y. Chen et al., *Shell Texture Functions*, SIGGRAPH 2004.
- R. Cook, K. Torrance, *A Reflectance Model for Computer Graphics*, TOG 1982; B. Walter et al., *Microfacet Models for Refraction through Rough Surfaces*, EGSR 2007 (GGX).
- B. Burley, *Physically Based Shading at Disney*, SIGGRAPH 2012; B. Karis, *Real Shading in Unreal Engine 4*, SIGGRAPH 2013.
- E. Heitz et al., *Real-Time Polygonal-Light Shading with Linearly Transformed Cosines*, SIGGRAPH 2016.
- O. Olsson, M. Billeter, U. Assarsson, *Clustered Deferred and Forward Shading*, HPG 2012.
- L. Bavoil, M. Sainz, R. Dimitrov, *Image-Space Horizon-Based Ambient Occlusion*, SIGGRAPH 2008; M. McGuire et al., *Scalable Ambient Obscurance*, HPG 2012.
- T. Stachowiak, *Stochastic Screen-Space Reflections*, SIGGRAPH 2015.
- M. McGuire, L. Bavoil, *Weighted Blended Order-Independent Transparency*, JCGT 2013; C. Münstermann et al., *Moment-Based Order-Independent Transparency*, I3D 2018.
- C. Wyman, M. McGuire, *Hashed Alpha Testing*, I3D 2017; C. Wyman, *Stochastic Layered Alpha Blending*, SIGGRAPH 2016.
- A. Sannikov, *Radiance Cascades* (2024) — <https://radiance-cascades.com/>
- J. Tessendorf, *Simulating Ocean Water*, SIGGRAPH 2001.
- E. Reinhard et al., *Photographic Tone Reproduction*, TOG 2002; J. Hable, *Uncharted 2: HDR Lighting*, GDC 2010; T. Lottes, *Advanced Techniques and Optimization of VDR Color Pipelines*, GDC 2008.
- B. Karis, *High-Quality Temporal Supersampling*, SIGGRAPH 2014; J. Jimenez et al., *SMAA*, CGF 2012; J. Jimenez, *Next Generation Post Processing in Call of Duty: Advanced Warfare*, SIGGRAPH 2014.
- M. McGuire et al., *A Reconstruction Filter for Plausible Motion Blur*, I3D 2012; U. Haar, S. Aaltonen, *GPU-Driven Rendering Pipelines*, SIGGRAPH 2015.
- A. J. Preetham, P. Shirley, B. Smits, *A Practical Analytic Model for Daylight*, SIGGRAPH 1999; E. Bruneton, F. Neyret, *Precomputed Atmospheric Scattering*, EGSR 2008.
- Garrett Gunnell, *AcerolaFX*, *Water*, *Shell-Texturing*, *Grass*, *Post-Processing* — <https://github.com/GarrettGunnell/AcerolaFX>
