# Rendering roadmap {#doc_rendering_roadmap}

*A feature list, a modern API, and the order in which Lotte grows into it*

Status: roadmap note (revision 10 — 2026-12-20). **Documentation only.** It plans the feature
families, the order they can be built in, and how each one is proved; it ships no code and no
stub. Every technique below is written against the API that exists today, names the seam it
waits for (§3), and says which of the five shader targets constrains it. Revision 4 recorded the
skinned draw, the shadow map's CPU/pass half, the frame graph's barrier/alias/cull plan and the
sRGB/alpha-test surface work; revision 5 recorded the forward shader's shadow binding and the
tier-2 HDR chain (bloom, tonemap + CLUT, one-pass AA) as built; revision 6 was the seam sweep:
every non-rejected family in §5 now has a named home in the tree, placed as a header with a CPU
reference and a test or - where a seam would be a promise nobody can keep yet - written down as
"named, not placed" with the reason. Revision 7 recorded the render-pass scissor reset that keeps
shadow-map clears whole when the GUI/text pass leaves a window-sized clip rectangle behind, plus
the Sandbox's scene picker across the mounted glTF sample assets. Revision 8 records the
bilinear-weighted PCF shift, transparent render-queue ordering, sampled node/material animation
and the CPU/GPU budget eviction path. Revision 9 documents the shadow-stability candidates, the
automatic-LOD direction, the full glTF PBR extension coverage matrix and the KTX2 /
`KHR_texture_basisu` gate. **Revision 10 is the status audit**: every per-family status line in
§5 that still said "planned" or "deferred" for something the tree already renders was corrected
(shell shadows, POM march, tessellation, DOF/bokeh, motion blur, grass compaction, floating
origin, atmosphere, particles, ocean foam/SSR/capture, occluder pass, ray casting), and the
seam inventory (§10) is now the **single** open-items table - it absorbed the former §11 pickup
list as its "Still open" and "Owner" columns, and §11 is only a pointer to it. §5's status lines
name the §10 row they belong to, so a feature's state is stated once. In the same revision the
§10 rows for the motion-blur velocity producer (`VelocityPass`), the forward probe binding
(`ForwardPass::setProbeBuffer`, slot 5), the IBL cube/LUT upload (`setEnvironmentIbl`, slots
12..14), the froxel-fog Sandbox stage (`bFog`), the shell bent normals (`shellBentNormal`), the
`MeshData::patches()` stream (`buildBezierPatchStream`) and the Sandbox water SSR target were
closed, and the §5.4 SSAO status was corrected (CPU variants in, GPU shader still the base
estimate).
Audience: whoever picks the next rendering feature, or asks whether one is planned at all.

The three seams §3 names are now all in the tree, and §7 records what each one owns: a camera
that carries the clip-space conventions, the depth form and the frustum; a render target with a
scoped pass; and a surface function - `Material::shade` - whose first rung (Lambert) the forward
pass draws (`GFX/LteForwardPass.hpp`). That is a renderer that can show one lit quad, which is
tier 0 of §4. Everything else in this note hangs off those three, which is why §4 is a spine and
not a list.

## 1. Status words, and what "planned" costs

| Word | Means |
|---|---|
| **Ready** | Every piece is in the tree; the work is composition plus one shader module. |
| **Seam** | One named interface is missing (§3). Everything else exists and is tested. |
| **Planned** | The shape is understood, but the dependencies are at least one tier away (§4). |
| **Deferred** | Deliberately not planned, with the reason written down (§8). |

Two rules keep this honest. First, a technique is only **Ready** when its CPU half can be
tested without a GPU, because that is how everything in this tree is proved: the light
clusters have a CPU reference that the WGSL shader is checked against, the culler and the
occlusion gate are CPU code with tests, and the frame graph is a scheduler that runs. Second,
this note never promises a *stub*: an interface with no implementation and no test is dead
weight that no suite can see - `[docs]` checks the note tree's shape and `[kaldi]` checks the
HAL's additive rules, and neither would notice a contract nobody implements. The tree's
convention is that a header states a contract someone implements, so where a seam is named
below, the point is that the first pull request for a feature is small - not that a
placeholder should be committed.

## 2. What a technique can already stand on

This table is inventory, not intent. Each row is a measured fact about the tree today.

| Existing piece | What a rendering feature gets from it |
|---|---|
| `Lotte/Material/LteMaterialModel.hpp` | One `MaterialDescription` with glTF's metallic-roughness inputs (`baseColourFactor`, `metallicFactor`, `roughnessFactor`, `emissiveFactor`, `emissiveStrength`, `normalScale`, `occlusionStrength`), the alpha mode and cutoff, double-sidedness, `unlit`, a render queue, and a fully resolved `RenderState` (blend, depth, stencil, cull, polygon offset). A PBR shader's inputs are **already parsed**; nothing has to be re-derived from an asset. |
| `Material/LteSurfaceScript.hpp` | A text dialect producing the same description, including a render queue and a bias, so a forward or deferred pipeline reads one queue model, not two. |
| `GFX/LteMeshData.hpp`, `GFX/LteMeshUpload.hpp` | Vertices, indices, submeshes and `Kld::VertexDescriptor`s; upload records buffer creations and yields `MeshDrawRange`s. |
| `GFX/LteSkinPalette.hpp` | A joint palette as an SSBO (and the `RGBA32F` texel form): the skinned vertex and shadow shaders read it (`lambert_skinned.vert`, `shadow_skinned.vert`). |
| `GFX/LteLightClusters.hpp` | Light-to-cell assignment: a CPU reference pass **and** a compute shader compiled offline, with capacity and drop accounting. A clustered forward or deferred renderer consumes the same grid. |
| `GFX/LteOcclusion.hpp` | A conservative depth pyramid over a previous depth image with the polarity rule for reverse-Z, plus the gate seam a renderer culls through. `GFX/LteOccluderPass.*` (`OccluderDepthPass`) fills it from a low-poly occluder stream; SSAO, SSR and a depth-aware upsampler want exactly this input. |
| `GFX/LteFrameGraph.hpp` | Passes, reads/writes, producer binding, hazard reporting, cycle refusal. A post-processing chain is a graph; this is the scheduler that proves it. |
| `GFX/LtePostChain.hpp` | The tier-2 chain, as passes: an `RGBA16F` scene target plus an `RGBA8U` display intermediate, the bloom mip chain (energy-conserving by construction, with a CPU reference), the tonemap + CLUT composite it reuses from `LteColorGrading`, and a one-pass morphological AA. `HdrChain::buildPlan` hands the four passes to `LinearFrameGraph`, so the post chain is a plan rather than a sequence of calls. |
| `GFX/LteShadowMap.hpp` | The directional shadow map: the light camera, the world-to-shadow projection, the bilinear-weighted PCF reference and the depth-only pass - plus `applyTo(FrameUniforms&)`/`applyTo(FrameUniforms&, cascade)`, which are the halves the forward fragment shader reads. The sandbox renders three cascade maps and one perspective spot map. |
| `GFX/LteShadowCascades.hpp` | Cascades as a seam (§5.3): the practical split scheme, the per-slice frustum corners, the light box with fixed-grid texel snapping, radius quantisation and split-band selection/blending, plus `LteShadowStability.hpp` for camera-motion metrics. |
| `GFX/LteScreenSpace.hpp` | The screen-space seams (§5.4, §5.7): the `DepthNormalSource` contract, the SSAO depth-difference reference, the thin-lens circle of confusion, screen-space motion vectors, the Halton TAA jitter and the grain hash. |
| `GFX/LteInstancing.hpp` | The geometry seams (§5.8): the per-instance record in its `RGBA32F` texel form, screen-space error and LOD selection, and the floating origin a large world renders relative to. |
| `Material/LteMaterialSurface.hpp` | The core material surface reference (§5.2): `shadeMaterial`, `MaterialSurfaceSample`, `MaterialTextureSamples`, clearcoat/sheen/transmission/volume/iridescence/specular/anisotropy lobes, thin-film tint and Beer-Lambert transmittance; `Material/LteTransmission.hpp` holds the bounded screen-space refraction reference. |
| `Material/LteLighting.hpp` | The lighting seams (§5.2, §5.5, §5.9): punctual lights with a range window and a spot cone, a rectangle light's solid angle and representative-point radiance, the split-sum BRDF fit, and the `EnvironmentLight`/`IrradianceField` contracts with their constant implementations. |
| `Material/LteTransparency.hpp` | The transparency seams (§5.6): the back-to-front queue, hashed alpha with coverage equal to alpha, and the weight-blended OIT accumulate/resolve pair. |
| `GFX/LteClipSpaceConventions.hpp` | Projection builders for y-up `[0,1]` depth, adapted per backend, the front-face declaration and the top-left pixel rectangle. A camera is a small class on top, not new portability work. |
| `Kaldi/KaldiOperation.hpp` | `OpBeginRenderPass`/`OpEndRenderPass` with colour and depth-stencil attachments, load/store ops, `FramebufferAttachmentRole`, blend/compare/stencil ops, cull and polygon modes, and `OpBufferBarrier`/`OpImageBarrier` with stage/access masks. The pass and barrier vocabulary a renderer needs **exists at the HAL**. |
| `Kld::TextureFormat` (= `Euph::Media::Image::Format`) | `RGBA16F`/`RGBA32F` (HDR targets), `DEPTH_COMPONENT24/32F`, `DEPTH24_STENCIL8`, `STENCIL_INDEX8`. HDR and stencil techniques are expressible today, not blocked on a format. |
| `KaldiGLCommon/GlContext.hpp`, `GlSpirvShader.hpp` | The ES target is a **3.2** context: `defaultContextConfig()` and the config defaults both say 3/2, `EglContext` passes the `MAJOR`/`MINOR` pair (only the pre-`KHR_create_context` fallback can say just "3.x"), and `defaultGlslOptions()` hands the ES dialect `#version 320 es`. So ESSL 3.20 is the floor for the ES backend, not 3.10: image atomics, the sample variables and the tessellation stages are core there rather than `#extension`-gated, which is what several families in §5 rely on. |
| `ShaderGen` + `docs/graphics/SHADER_PROVENANCE.md` | An offline compiler step and a measured matrix of what each producer emits for Vulkan 1.0, GL 4.5, GLES 3.2, D3D11 SM 5.0 and D3D12. Every "is this shader feature available?" question has a recorded answer. |
| `Euphemy/Util/EuphNoise.hpp` | Structured noise patterns and fBm on the CPU - the reference an FFT ocean or a cloud texture is compared against. |
| `Elvavena/Util/Math/ElvBounds.hpp`, `ElvFrustum.hpp` | AABB/sphere volumes, the Gribb-Hartmann frustum and an ADL `classify` extension point the culler uses without knowing the world representation. |
| `Elvavena/Util/Math/ElvRay.hpp` | `Ray`, `RayHit`, `intersects`/`intersect` against the bounds primitives - the seam 3D picking (§5.8) and the Sandbox picker sit on. |

## 3. The three missing seams

Every family in §5 names one of these, or a seam a previous tier introduced.

### 3.1 A camera

*(Landed: `GFX/LteCamera`, §7.1.)* `GFX/LteClipSpaceConventions` supplies the projection; what
was missing was an object that holds a view matrix, a projection, a near/far pair, the clip depth
form, a viewport and the frustum built from them, and can answer "which of these bounds are
visible". The culler already takes a span of volumes and finds `classify` by ADL, so the camera is
the thing that *supplies the plane set* - it does not replace the culler. It came first because
nothing else can be seen without it.

### 3.2 A pass that owns a target

*(Landed: `GFX/LteRenderTarget`, §7.1.)* `OpBeginRenderPass` exists; `LteKld` deliberately has no
RAII for it, and the GUI renderer records into the swapchain through raw ops. A 3D renderer needed
the next step: a `RenderTarget` (colour, optional depth-stencil, clear values, size policy) plus a
scoped pass, so the frame graph has a resource description to bind, alias and barrier. This single
seam unlocks tiers 0-2 **and** the frame graph's deferred features
([`FRAME_GRAPH.md`](FRAME_GRAPH.md) §5): transient aliasing needs sizes and formats, and
barrier emission needs the resources a pass declares - the HAL's `OpImageBarrier` is waiting
for exactly that description. The same seam owns antialiasing: Kaldi already has a multisampled
image creation op and `OpResolveImage2D`, but no Lotte pass records either, so "does the scene
target resolve to a texture or straight to the swapchain?" is a `RenderTarget` decision rather
than a shader one (§5.7).

The pass also owns its clip rectangle: `RenderTarget::beginPass` records a scissor covering the
whole framebuffer before the render pass begins. The GUI renderer and text pass leave the GL
scissor test enabled with their last clip rectangle, so a shadow-map target of another size would
otherwise clear and draw only inside that window-sized rectangle; `[rendertarget][gfx]` pins the
ordering (scissor before `BeginRenderPass`).

### 3.3 A surface function

*(Landed: `Material/LteShading`, `GFX/LteForwardPass`, §7.2.)* The material model is data. What
did not exist is the one function that turns a `MaterialDescription` sample plus a surface point
into outgoing radiance:

```text
shade(MaterialSample, SurfaceInputs, LightSet) -> vec3
```

Everything from Blinn-Phong to Cook-Torrance is a *variant of this one function*, and the
forward and deferred paths must call the same one - otherwise deferred rendering becomes a
second shading model with its own bugs, which is the duplication
[`MATERIALS.md`](MATERIALS.md) refuses. The inputs are already fixed by the model, so §5.2
can specify the mapping without a shader:

| `MaterialDescription` field | Shading input | Where it goes |
|---|---|---|
| `baseColourFactor` × base-colour texture × vertex colour | albedo (linear) | diffuse term, and `F0` when metallic |
| `metallicFactor`, `roughnessFactor` | metallic, perceptual roughness | F0 mix, GGX alpha (`alpha = roughness²`) |
| `normalScale` × normal texture | tangent-space normal | TBN, geometric vs shading normal |
| `occlusionStrength` × occlusion texture | AO term | multiplies indirect diffuse; composites with screen-space AO (§5.4) |
| `emissiveFactor` × `emissiveStrength` | emission (HDR) | added after lighting, before tonemap |
| `alphaMode` / `alphaCutoff` / `baseColourFactor.a` | coverage | discard, hashed alpha, or the transparency queue (§5.6) |
| `SurfaceFlag::Unlit` | bypass | the surface function returns base colour |
| `DoubleSided` | normal flip | one `gl_FrontFacing` branch, not a second pipeline |

## 4. The spine

The tiers are a **constraint graph**, not a schedule. Two features on the same tier are
independent; a feature never depends on a *later* tier. If a technique appears to, it is
either mis-tiered or it needs its own CPU-only proof (which is how the light clusters were
built before any renderer existed).

| Tier | What it contains | Waits for | Unblocks |
|---|---|---|---|
| **0 - Something visible** | Camera, `RenderTarget`, scoped pass, depth test, face culling, one opaque pass, one directional light, a Lambert (or unlit) surface | §3.3 (landed: `Material/LteShading`, `GFX/LteForwardPass`); the depth and cull state come from the material and wait for a renderer that keys pipelines on it | Every later tier, the Sandbox's first 3D frame, picking |
| **1 - Correct surfaces** | Cook-Torrance GGX, normal mapping, an sRGB-correct pipeline (linear working space, gamma at the edges), directional shadow map, alpha test | Tier 0; the material model's PBR fields | Bloom's HDR reasoning, PBR IBL, SSAO's normal buffer |
| **2 - HDR and the post chain** | `RGBA16F` target, tonemapping, bloom, film grain, dither/VDR quantisation, one AA (SMAA or TAA) | Tier 1 (a tonemap needs HDR radiance to be worth anything) | SSR and hashed alpha (both want a TAA-ish resolve), DOF, motion blur |
| **3 - Transparency** | Sorted blending, hashed alpha testing, weighted blended OIT (+ layered variants) | Tiers 0-2 | Glass and water rendering, the deferred-vs-OIT decision (§5.6) |
| **4 - Many lights and environment** | Clustered forward shading, area lights (LTC), diffuse irradiance + specular IBL, skybox and cubemaps, reflection probes | Tier 1; `LteLightClusters` already assigns lights | The deferred comparison, PBR parity tests |
| **5 - Deferred and screen space** | G-buffer, clustered deferred, SSAO, stochastic SSR, visibility buffer | Tier 1 (a G-buffer stores what `shade()` produces), tier 2 for the resolve, tier 4 for the light grid | Bandwidth comparisons, decals, more lights |
| **6 - Global illumination and the rest** | Radiance cascades (2D, then probes), DDGI-style probes, FFT ocean, particles, tessellation/LOD, GPU-driven draws | Tier 5 (screen-space signals to compare against) and a compute-heavy budget | "Does it look right?" instead of "does it run?" |

The one ordering that surprises people: **transparency (tier 3) is above HDR (tier 2)**, not
next to the material model. A blended surface is composited *after* tonemapping only if the
pipeline is 8-bit LDR; an HDR forward renderer blends in the HDR target and tonemaps the
result, and an OIT resolve is a post pass. Both answers require the target of tier 2 to exist
before the question is even well-posed.

## 5. The families

Each subsection states what the technique is, what it reuses from §2, the seam it waits for,
the constraint our five targets impose, and what is deliberately left out. The status word is
from §1.

### 5.1 Surface detail: bump, normal, parallax, shells, displacement

- **Normal mapping** - *Rendered (tier 1).* Tangents are already in the vertex vocabulary
  (`VertexChannel::Tangent`/`Bitangent`; glTF's `TANGENT` and Assimp's tangent/bitangent sets
  both land there), and `normalScale` is already in the material model. `lambert.frag` builds the
  TBN, samples the normal map and uses the *shading* normal for the BRDF while the *geometric*
  normal keeps facing the camera. Sponza ships a normal map for nearly every material and the
  sandbox binds it; the derivative-based fallback is retained for meshes without tangents.
- **Texture sampling and texture quality** - *Rendered.* Scene textures upload through the
  decode-target path with a backend-generated full mip chain (`TextureUploadOptions` requests up
  to 16 levels; `GpuAssetStreamer` clamps to the decoded dimensions; Kaldi GL and Vulkan both
  generate the chain) and the forward material sampler is `LINEAR_MIPMAP_LINEAR` for trilinear
  filtering. `[Graphics] uTextureSize` caps the decoded extent (512/1024/2048) before upload and
  raises the scene CPU/GPU budgets for the 2K tier. This removes the shimmer/aliasing of the
  former single-level bilinear path without adding any post-process grain or dither.
- **Bump mapping** - *Ready, free*. A height field differentiated in the fragment shader is the
  same TBN with a different source; there is no reason to ship it separately, and the uniform
  "bump" is a normal map that a tool generated.
- **Parallax mapping and silhouette POM (SPOM)** - *Bounded POM march rendered; the SPOM extras
  remain (§10).* The description carries both inputs (`TextureSlot::HeightMap` and `heightScale`);
  `Material::parallaxOffset` is the single-step reference and `ParallaxSettings` /
  `parallaxOcclusion` (`Material/LteMaterialSurface.hpp`) the bounded-march reference, with
  silhouette clipping, self-shading and a convergence tolerance already in the CPU struct.
  `lambert.frag.hlsl` runs the 8-step lerp-refined march over the height map (slot 5) - the
  shipped march, not a next rung. **Plain POM is not the target, though.** It moves the shading and
  leaves the silhouette where the triangles are, so relief that should overhang clings to its
  base outline and reads as a decal the moment the view gets grazing. The intended technique -
  SilPOM in the games that shipped it, SPOM in the shader references - adds four
  things on top of the march:

  - **Silhouette clipping.** A ray whose landing UV leaves the surface's allowed region clips the
    fragment (through the alpha-test / alpha-to-coverage path, so MSAA or A2C decides how smooth
    the carved edge is). An open plate then carves its outline along the height field instead of
    ending in a straight edge.
  - **Curved-surface horizon clipping.** The height field is bent with the geometry's curvature -
    a constant, a per-axis pair that is exact for a cylinder, or a function of UV - and a ray that
    marches past the horizon never intersects it and clips. The reference implementations are
    explicit that this is a *per-material* switch, not a mode: flat faces want silhouette clipping
    with curvature off, closed curved surfaces want curvature on with clipping off, and a nearly
    edge-on view with curvature on is exactly where the artefacts live.
  - **Self-shading.** A second, shorter march from the hit toward the light gives a penumbra
    factor. That is the part a baked AO map cannot do: the relief moves with the view and still
    occludes itself.
  - **A depth answer.** The fragment has to report the marched hit's depth (pixel depth offset),
    or the carved relief intersects its neighbours at the wrong place and the effect collapses as
    soon as something stands next to it. In a shadow pass the same coverage march can be re-run
    from the light's camera so that cast shadows follow the relief too.

  A loop with a `#define`d bound compiles on all five targets; step count and the four switches
  above are quality tiers and material options, not feature flags. **A G-buffer cannot defer it**
  unless it stores the UV and the height - the argument §5.6 makes about deferred in general: an
  effect that changes *where the surface is* belongs in the forward surface function. The exact
  form of the same idea is *shell mapping*, which ray-casts a volume inside prisms extruded from
  the triangles and gets correct parallax, self-occlusion and silhouettes - SPOM is its
  single-layer approximation with one height map instead of a volume, and naming it matters
  because it is the escape route when a silhouette artefact cannot be tuned away.
- **Shell textures** - *Done (tier 6)*. `Material::LteShell.hpp` owns the model: `ShellSettings`
  (extended with the Acerola fields, defaults preserved), `shellLayerHeight`, `shellLayerOffset`
  (normal extrusion plus curvature displacement), `shellStrandSeed` (the Euphemy cell hash),
  `shellStrandCoverage` (a continuous radial strand mask), `shellAmbientOcclusion`,
  `shellLayerCountForDistance` and `shellShade` (`shadePbr` with only the ambient half scaled by
  the AO). `Gfx::ShellPass` (`GFX/LteShellPass.hpp`) records **one instanced draw** of the mesh:
  `shell.vert.hlsl` extrudes each instance along the normal by the layer height, `shell.frag.hlsl`
  evaluates the strand coverage (discard, or hashed alpha when `alphaTestParameters.x` is on) and
  lights the layer through `pbr_shading.hlsl`. The shell index rides a per-instance vertex
  attribute (location 3, `TEXCOORD3`), which is what the new `Kld::VertexStepMode::Instance` and
  `Kld::VertexDescriptor::instanceStride` stream exist for; the pass sets `Cull Off` through
  `RenderStateCache`. Pinned by `[shell][material]`, `[shell][pass]` and `[shell][shader]`; the
  shadow extrusion (`ShellPass::recordShadow`, `shell_shadow.vert/.frag`) is in as well. The
  strand bent normals (`shellBentNormal` / `ShellSettings::bentNormalStrength`, shader twin in
  `shell_common.hlsl`, used by `shell.frag.hlsl`) are in as well. It is fill-rate bound, not feature
  bound - a content decision on top of `ShellSettings` - so it does not grow the chain.
- **Displacement and tessellation** - *Pass, shaders and patch topology rendered; the
  `MeshData` patch-stream wiring remains (§10).* All five targets have the tessellation stages:
  GL 4.5 and D3D11 by core, Vulkan 1.0 through the `tessellationShader` feature, and GLES
  through **3.2**, where `EXT_tessellation_shader` became core - ESSL 3.20 accepts
  `layout(vertices = 3) out` with no `#extension` line, which was verified against the same
  glslang the provenance study uses (ESSL 3.10 rejects it unless the extension is requested).
  Kaldi carries `ShaderStage::TessControl`/`TessEvaluation`, `OpDrawPatches` runs them on
  patch-list topology, and `OpCreatePipeline::patchControlPoints` states the patch size where
  Vulkan needs it (pipeline creation) rather than only where OpenGL does (per draw); the GL and
  Vulkan executors both translate the draw, and `HalCapabilities::supportsTessellation` (HAL 1.3)
  lets a renderer ask before it records. In the tree: `BezierPatch`/`evaluateBezierPatch`/
  `recordBezierDraw`/`bezierPatchLevel`/`tessellateBezierSurface` (`GFX/LteBezier.hpp`),
  `TessellationPass` + `bezier.{vert,hull,domain,frag}.hlsl`, `MeshPatch` + `MeshData::patches()`
  (`GFX/LteMeshData.hpp`), the `LBP1` patch file (`writeBezierTopology`/`readBezierTopology`,
  `GFX/LteMeshFormat.*`) and the `gpu-tessellation.json` capture template.
  `buildBezierPatchStream` (`GFX/LteBezier.hpp`) turns `MeshData::patches()` into the
  control-point vertex and patch-index streams the pass draws (16 vertices / 16 indices per
  patch), and `TessellationPass::record` binds the vertex stream at vertex binding 0. What is
  still **ours** is whether displacement is the right look for a level - an art decision; the
  cheaper alternative remains baking subdivision into the `.lmesh` pipeline.

### 5.2 Lighting and the BRDF ladder

The material model is **already** glTF metallic-roughness, so the ladder below is about the
*shader* and its CPU reference, not about the data. Shipping Phong as a product feature would
be a detour; implementing it in the reference is cheap and makes the GGX step testable.

1. **Unlit + one directional Lambert** - *Done (tier 0)*. `Material/LteShading.hpp`
   (`SurfaceInputs`, `LightSet`, `shade`) is the reference and `GFX/LteForwardPass.hpp` plus
   `Shaders/lambert.frag.hlsl` draw it; `UnitTests '[shading]'` pins the arithmetic on both sides.
2. **Blinn-Phong** - tier 1 CPU reference only. Directional, point and spot on top of it;
   no normalization, so it is not the shipping model.
3. **Cook-Torrance GGX** - tier 1 shader; the shipping model. `alpha = roughness²`, Smith
   visibility, Schlick Fresnel, and the metallic/roughness convention already in the model.
   The CPU reference implements the same equations in double precision where it matters, so
   energy conservation, the `F0 = 0.04` dielectric default and the `metallic` mix can be
   asserted without a GPU.
4. **Point, spot and directional lights** - *Seam placed (§10).* `Material/LteLighting.hpp`
   has the record the model was missing - `PunctualLight` (type, position, direction, colour,
   intensity, range, spot angles) - plus `rangeAttenuation` (inverse square with a smooth
   cut-off at the range), `spotConeFactor` and `incidentLight` (direction and radiance towards a
   surface point). `LteLightClusters` assigns *bounds* to cells and stores no colour, so the
   light record plus the cluster index is what turns the grid into lighting; `GFX/LteClusterPass`
   now dispatches that assignment and the forward shader consumes the resulting list. Nothing
   about it is backend-specific. `shadePunctual` and `shadePunctualLights` are the CPU twins of
   the forward shader's punctual loop (`[material][lighting][punctual]`).
5. **Area lights (LTC)** - tier 4; *representative-point diffuse + specular rendered, the compact
   analytic LTC table pair landed; the offline 64x64 tables are still open.* `AreaLight`, `rectangleSolidAngle` (the exact solid angle of a
   rectangle), `areaLightRadiance` (diffuse) and `areaLightSpecular` (GGX at the closest emitter
   point) are the CPU reference, and `Material/LteLtc.hpp` adds the compact analytic
   `LtcTable`/`LtcMatrix`/`areaLightLtc` seam (`[material][lighting][ltc]`); the forward shader consumes up to eight rectangular lights from
   `PunctualLightBlock` and evaluates the same closest point, solid-angle and GGX terms. Linearly
   transformed cosines then need a `64 x 64` table pair (`LTC_M`/magnitude), which is a texture
   lookup and a form factor - available on every target, including GLES 3.2. The table is *data*,
   generated offline like the shader modules and can replace the representative point without
   changing the block or callers.
6. **Image-based lighting** - tier 4; *skybox-backed runtime IBL rendered.* `EnvironmentLight` is
   the two-lookup contract (irradiance, prefiltered radiance), `integrateBrdf` is the split-sum
   fit and `ConstantEnvironment` is the tested degenerate case. The forward pass binds the scene's
   skybox cubemap (`environmentParameters.x`), samples a high mip along the shading normal as the
   diffuse irradiance proxy and the reflection vector at a roughness-selected mip with the
   split-sum fit for specular; the constant ambient term is only the no-sky fallback. The CPU
   preprocessing product is now in `Material/LteEnvironment.hpp/.cpp`: `CubemapImage`,
   `convolveIrradiance` (clamped-cosine, stored `E(n)/pi`), `prefilterRadiance` (GGX mip chain),
   `generateBrdfLut`/`BrdfLut`, and `CubemapEnvironment` implementing `EnvironmentLight` with the
   table lookup (`EnvironmentLight::brdf` defaults to `integrateBrdf`; `shadeEnvironment` uses the
   override). Pinned by `[ibl][prefilter]`: white-furnace irradiance/prefilter, BRDF LUT endpoints,
   and `CubemapEnvironment` in `shadeEnvironment`. The asset pipeline/GPU upload of these maps and
   the forward shader's LUT fetch remain open.
7. **BSDF beyond metallic-roughness** - *core material surface, plus bounded screen-space
   transmission.* Transmission, sheen, clearcoat, iridescence, volume, IOR, anisotropy,
   dispersion and specular are glTF *extensions* only at the importer boundary; in Lotte they
   are core fields of `MaterialDescription`/`SurfaceScript`:

   - `MaterialDescription` carries the fields directly (no `MaterialExtensions` member), with a
     `MaterialFeature` bit per family derived from the values so a renderer can key variants.
   - `Material::shadeMaterial` is the single material surface reference: base `shadePbr` plus
     clearcoat (with its normal frame), sheen, transmission reduction, volume tint, iridescence,
     specular/IOR F0, anisotropic GGX and dispersion IOR helpers.
   - `.lss` carries the same core directives plus `textureSlot` blocks; `LteGltfIO` is the only
     place that reads `KHR_materials_*` names into those fields.
   - `GFX::TransmissionPass` and `Shaders/transmission.comp.hlsl` perform the bounded
     screen-space refraction/dispersion/volume resolve over scene colour, depth, normal and two
     forward MRT records; the CPU contract is `Material/LteTransmission.hpp`.
   - The complete core and extension matrix (fields, texture channels, import/reference/shader
     status, and the no-ray-tracing policy) is in [`MATERIALS.md`](MATERIALS.md) §5.1.

### 5.3 Shadows

- **One directional shadow map** - *Done.* `GFX/LteShadowMap` owns the light orthographic camera,
  world-to-shadow projection, normal/slope bias and the bilinear-weighted PCF tap, and `ShadowPass` records the
  depth-only draw into a `DEPTH_COMPONENT24`/`32F` target. The forward pass binds that depth image
  at texture slot 0 (with a 1x1 "fully lit" fallback when a frame has no map) and reads the light
  matrix and the biases from the frame block, so `lambert.frag.hlsl` performs the same lookup the
  CPU reference does. The polarity rule is already written down for the occlusion pyramid
  ([`CULLING.md`](CULLING.md)): y-up `[0,1]` depth compares one way, reverse-Z the other, and a
  shadow test that silently inverts is the most common way to spend an afternoon. The light
  projection is `orthoRH_ZO` (`[0, 1]`) for the same reason: the GL backend rewrites clip Z to
  `[-1, 1]` inside the vertex shader, so a `glm::ortho` matrix would be rewritten twice while the
  fragment lookup still decoded `[0, 1]`; `[0, 1]` is the one form that works on every backend.
  What is **not** here: a skinned caster (the shadow pipeline has no palette binding) and cascades
  (§ below).
- **Cascaded shadow maps** - *Rendered.* Three splits driven by the camera's frustum, selected by
  view distance, with per-cascade texel-snapped light cameras and three separate depth targets.
  The three CPU pieces are `GFX/LteShadowCascades`: `cascadeSplits` (the practical scheme,
  blending uniform and logarithmic with one lambda), `cascadeCorners` (the slice's eight
  world-space corners) and `computeCascades` (one box, one light camera and one texel-snapped
  centre per split). `[cascades]` pins the split endpoints, the coverage and the snapping; the
  sandbox renders all three targets and binds them at slots 0/7/8.
- **Point and spot shadows** - *First spot and six-face point shadows rendered.* A spot light uses
  one perspective `SpotShadowMap` and the same depth-only `ShadowPass`; the forward shader samples
  it for the first spot light, selected by `spotShadowParameters.w`. `PointShadowMap` now builds
  the six 90-degree face cameras, the sandbox renders the first point light's faces into the 3x2
  tile atlas one 1536x1024 depth target holds (`Gfx::PointShadowAtlasColumns` x
  `PointShadowAtlasRows`, `Gfx::pointShadowAtlasTile`), and the shader picks the face by the
  largest component of `world - lightPosition`, sampling slot 11. One binding instead of six
  faces at slots 11..16 is what keeps the forward fragment shader inside the 32-sampler ceiling a
  GL fragment stage enforces (`ForwardPassSampledTextureSlotCount` is 29; `lambert.frag.hlsl`
  would otherwise declare 34 combined samplers and NVidia refuses the program with *profile
  doesn't support more than 32 samplers*). Remaining: per-light spot arrays (beyond the first
  spot), cube arrays, culling the face passes by the light volume, and the quality tiers below.
- **Stencil shadow volumes** - *Deferred, kept for the era table (§6)*. `DEPTH24_STENCIL8`
  exists and `glStencilOpSeparate`-style face ops are in the HAL, so shadow volumes are
  implementable; they lose to shadow maps on fill rate once a scene has more than a couple of
  casters, and they need watertight geometry. If they ever ship, it will be because a scene
  wants a hard, alias-free silhouette, not because they are cheap.
- **Percentage-closer soft shadows, variance shadow maps** - *Deferred quality tiers.* Both are
  extra taps and extra targets over the same geometry; they are a resolution/bias discussion,
  not a new pass, and they wait until tier 1's shadow map exists to be measured against.

**Stability: the observed fizzing.** The current shadows are stable for a still camera but
*visibly turbulent* while the camera moves: edges crawl, sparkle and break into flickering
pixels. That is a presentation property of the existing sampler, not a failed matrix or depth
range; it needs a measured fix later, not a guess now.

What changes when the camera moves:

- **The lookup lattice moves under the receiver.** Each frame's view-projection changes the
  receiver's projected UV; the bilinear PCF weights and the depth comparison switch between
  texels at texel boundaries. Bilinear weighting makes the transition continuous *within* a
  texel, but the depth values themselves are point samples of moving geometry, so a one-texel
  silhouette still toggles coverage as the projection sweeps across it.
- **The light camera follows the view.** Cascades are recomputed from the camera frustum with
  texel snapping, but camera rotation and split changes alter the cascade footprint and can
  change which texels are compared even when the world is static. The cascade boundary is also
  a hard switch in the far-distance selection; no blend exists yet.
- **Fixed resolution over a variable footprint.** One 1024 cascade covers an auto-framed sample
  scene; as the camera pulls back, the world-space texel grows and the silhouette becomes a
  staircase. No anisotropic resampling, no hierarchical coverage and no temporal history
  compensate for the changing texel footprint.
- **Bias is fixed in depth units.** Normal/slope bias is tuned for the current geometry; at
  grazing angles, moving normals and sub-texel cranking, a receiver can cross the bias threshold
  and pop between lit and shadowed.
- **Moving casters change the map.** Animated nodes update their baked vertex buffers, so the
  shadow-map content changes every frame as well. A dynamic caster needs the same stability work
  as a moving camera, and a shadow LOD/bias policy eventually has to agree with §5.8.

**Directions to evaluate, not selected yet:**

- **Lookup stability:** snap/quantize receiver lookup to a stable texel lattice, or keep a
  consistent texel origin across frames; evaluate whether this trades shimmer for crawl.
- **Cascade stability:** blend the last cascade, widen or tighten the single generic cascade,
  split the fixed 1024 target into a tighter region, and test a higher-resolution target for
  small scenes; measure fizzing against memory cost.
- **Filtering:** a wider Poisson/rotated PCF kernel, hardware comparison sampling where the
  backend supports it, variance/moment shadow maps (VSM/ESM) or a min/max depth hierarchy for
  coarse rejection; each changes bias, bleed and storage requirements.
- **Bias and geometry:** normal-offset shadow bias, slope-scaled bias tied to texel footprint,
  receiver-plane depth, and caster silhouette/depth bias; measure popping and peter-panning
  together.
- **Temporal/spatial amortisation:** dithered PCF taps accumulated through TAA with motion
  vectors, screen-space contact shadows, or reprojected shadow history. **Dithering alone is
  not a fix** - it converts stable staircase into per-frame noise; it only helps if a temporal
  filter or a sufficiently dense sample pattern follows it.
- **Contact/visibility alternatives:** screen-space contact shadows or ray-marched local
  contact darkening can cover the sub-texel near field where a shadow map has no resolution;
  they are bounded screen-space raymarches (§5.4), not ray tracing.

A **mipmapped/hierarchical shadow map** is not an automatic answer. Box-filtering depth mixes
neighbouring depths across a silhouette (an occluder blended with a receiver) and produces
light leaks; a mip hierarchy of *minimum* or *maximum* depth is useful for culling and for a
coarse conservative first test, while variance/moment maps are a different representation
altogether. Any hierarchy needs a defined filter and bias contract before it can be called a
shadow filter.

**What must be measured before choosing:** a static-camera vs translating-camera vs
rotating-camera capture set on `ABeautifulGame`/a small Sample Asset and Sponza, with shadow
edge flicker area, min/max coverage over time, and frame time; the result should select the
combination of resolution, bias, filter and optional temporal accumulation. The CPU metric half
is placed as `Gfx::measureShadowStability` (`GFX/LteShadowStability.hpp`, `[shadow][stability]`):
it turns a luma frame sequence into edge flicker pixels/area, min/max/mean shadow coverage and
mean temporal range, so the capture comparison has one checked definition. `Sandbox --headless`
now supports deterministic `--fixed-dt`, a `camera` step and `--shadow-report <frame-dir>`
writes the JSON report; the capture scripts are in `Sandbox/headless/shadow_{static,translate,
rotate}.json`. The first mitigations are also in the tree: `computeCascades` snaps the light box
on a fixed light-space grid and quantises its radius, and the shader blends adjacent cascades
across a split band (`selectCascade`, `shadowCascadeSplits.w`). The numeric capture comparison
and any further filter/bias selection remain measured work, not assumptions.

### 5.4 Ambient occlusion and reflections

- **SSAO family** - *Rendered with MRT normals; the HBAO/SAO/GTAO CPU references are in, the
  shader still runs the base estimate.*
  `DepthNormalSource` is the normal source and `computeOcclusion` is the Crytek-style reference;
  `Gfx::SsaoPass` records the post pass before bloom. The forward pass is an MRT producer:
  attachment 0 is linear HDR colour, attachment 1 stores the world-space **geometric normal**
  (encoded `normal * 0.5 + 0.5`; the geometric normal keeps normal maps from self-occluding the
  pass), and attachment 2 stores the **ambient/indirect contribution only**. `RenderTarget`
  supports extra colour attachments, `SsaoPass` reads depth, normal and ambient, and multiplies
  AO into attachment 2 before adding the direct remainder back; direct sunlight is never scaled by
  AO. The hemisphere test runs over a 24-tap spiral in world space - `SsaoSettings::worldRadius`
  sets the falloff radius and `bias` is a world-space near separation, with the pixel tap radius
  projected from the centre depth - because a fixed NDC depth bias is unusable against the
  camera's large near/far ratio. The forward pass can additionally scale the ambient term by the
  main-light shadow visibility (`FrameUniforms::ambient.w`) so roof-shadowed recesses lose sky
  fill. The variants - horizon-based (HBAO), scaled-obscurance (SAO) and ground-truth-based
  (GTAO) - replace that estimate rather than a caller; `SsaoVariant`,
  `computeSsaoVariant`/`computeHbaoOcclusion`/`computeSaoOcclusion`/`computeGtaoOcclusion`
  (`GFX/LteScreenSpace.hpp`) are the CPU references, and `ssao.comp.hlsl` still implements the
  base estimate (§10).
- **The depth pyramid is the multi-resolution one.** `LteOcclusion` builds a mip chain that
  stores the *farthest* depth per level (conservative for occlusion testing). SAO's
  multi-resolution variant wants exactly such a chain to test coarse neighbourhoods first, so
  the pyramid built for culling gets reused rather than duplicated. The same chain also carries
  the *nearest* depth per texel (`HierarchicalDepthBuffer::nearestDepth`), which is the channel a
  reflected ray skips the tiles it passes in front of with; `Gfx::DepthHierarchyPass`
  (`GFX/LteDepthHierarchy.*`, `depth_hierarchy.comp`) is the pair's GPU twin: one dispatch per
  level writes both `R32F` mip chains, the nearest one at `nearestImageHandle()` and the farthest
  at `farthestImageHandle()`. The refraction march reads the *farthest* channel - a hit needs a
  background behind the entry plane, and no depth in a tile exceeds its farthest value, so a tile
  whose farthest depth is not behind the plane cannot hold one (`[transmission][screenspace][hiz]`).
  Two traps the GPU chain had to have fixed, both pinned by the capture diff against the bounded
  march: each level's constants live in their own uniform buffer (a recorded update stores a
  pointer read at submit time, so one shared block gave every dispatch the last level's values
  and left the chain almost entirely zero), and a `Load` into the chain goes through the same
  y-flip as the sampled reads on a y-up backend (`hierarchyTexel` in `ssr.comp.hlsl` and
  `transmission.comp.hlsl` - the raw top-left uv read mirrored rows on OpenGL).
- **Reflections and refractions** - *Policy: screen-space only; bounded transmission/refraction
  is placed (`GFX/LteTransmission.hpp/.cpp`, `Shaders/transmission.comp.hlsl`), planar-reflection
  math and a bounded screen-space reflection reference/pass are placed
  (`GFX/LteReflection.hpp/.cpp`, `Shaders/ssr.comp.hlsl`), whose Hi-Z traversal skips the empty
  tiles of `Gfx::DepthHierarchyPass`'s nearest-depth chain (`[reflection][ssr][hiz]`), and the
  transmission resolve walks the refraction twin the same way - `transmission.comp.hlsl`
  (`traceHierarchy`) over the chain's farthest channel, recorded from `Material::marchScreenSpaceRefraction`'s
  Hi-Z path (`[transmission][screenspace][hiz]`); `HdrChain` owns the one chain per frame
  (`recordDepthHierarchy`, `depthHierarchyNearestImage`/`depthHierarchyFarthestImage`), so the
  reflection resolve and the transmission pass share a single build.* Reflection and
  refraction of any kind use the opaque scene colour and depth buffer; hardware ray tracing
  and full path tracing are forbidden (§8). **SSR/SSPR** marches a ray against the opaque depth
  buffer with a hit test in screen space, uses dithered starts and temporal accumulation, and
  samples the scene colour for reflection (or a screen-space offset/refracted colour for
  transmission and volume). A Hi-Z trace reuses the depth pyramid and TAA hides the stochastic
  noise; both are prerequisites, which is why this stays tier 5. Screen-space effects cannot
  see off-screen geometry or the back of an occluder: the static sky/IBL environment is the
  fallback for the missing background, not a claim of a dynamic reflection probe or a
  ray-traced image. Bounded raymarching in compute/fragment shaders is allowed for the
  screen-space trace, local thickness/volume integration, refraction and parallax/POM; it is
  not a general scene ray tracer, a BVH traversal, secondary visibility or a hardware ray
  pipeline. See [`MATERIALS.md`](MATERIALS.md) §5.1 for the glTF transmission/volume/dispersion
  mapping onto this policy. Straight planar mirrors - the one case screen space cannot answer,
  because the mirror reflects the viewer - have their own plan in @ref doc_mirrors (a reflected
  camera and a clip plane, still without ray tracing).

### 5.5 Global illumination

**Deferred shading is deliberately after forward+.** The current renderer is not "a texture
pass": it already evaluates GGX, normal maps, three cascaded sun maps, one spot map, six-face
point shadows, clustered point lights and rectangular area lights in the forward shader. The first
deferred step - a **normal/depth prepass** - has landed as an MRT producer: `RenderTarget` now
supports multiple colour attachments and the forward pass writes its world-space geometric normal
into attachment 1 for SSAO and the ambient/indirect contribution into attachment 2. A full G-buffer is still deferred: albedo plus material flags in one
target; roughness and metallic in the unused channels; and **depth**, from which the lighting pass
reconstructs position with the inverse view-projection. Alpha-tested opaque geometry writes the
G-buffer, and blended transparency stays in the forward path because a G-buffer has one value per
pixel.

- **Radiance cascades** - *Planned (tier 6), the flagship experiment; the consumer contract is
  placed (§10)* as `IrradianceField`, so a cascade implementation has a caller to satisfy
  before it has a pass. The idea is a hierarchy
  of *cascades* over the screen or the world, each storing radiance for an interval of
  directions and distances, merged bottom-up until the intervals widen enough to cover the
  whole scene; the merge is what makes it cheaper than tracing every ray. It is compute-only
  (no ray-tracing hardware, which we do not have), and it composes with what exists here: the
  light cluster grid answers "which light touches which cell" with the same kind of
  interval bookkeeping, `LteLightClusters` is the precedent for shipping a CPU reference
  *beside* a WGSL compute pass, and the provenance matrix already says which producers can
  emit the required compute features for all five targets.
- **Constraints, honestly.** The pass is bandwidth-bound, and the ES side is *not* the obstacle:
  ESSL 3.20 makes `imageAtomicAdd` core (3.10 needed `GL_OES_shader_image_atomic`, verified
  with glslang), so the accumulation stage can target an image on every backend. What limits it
  is memory and traffic - the working set scales with screen area times interval count - so the
  first implementation should be the public 2D case (a flat canvas, visible noise and cascades)
  before any 3D probe grid, and it should land after tier 5 has produced a frame-cost baseline;
  otherwise "GI costs a frame" has no denominator.
- **Probe grid landed, compute update and forward binding included:** `Material/LteProbeGrid.hpp/.cpp`
  provides `IrradianceProbeGrid`, a bounded world-space probe grid implementing the existing
  `IrradianceField` contract. Probes are written through `setProbe`, sampled with trilinear
  interpolation and bounds clamping, and an empty/invalid grid returns its configured fallback;
  `[gi][probes]` pins interpolation, clamping and fallback. `ProbeUpdatePass` (`GFX/LteProbeUpdate.hpp`,
  `probe_update.comp`) fills the grid on the GPU into a `float4`-per-probe storage buffer, and
  the forward shader reads that buffer at storage-buffer slot 5 (`ForwardPass::setProbeBuffer`):
  `sampleProbeIrradiance` in `lambert.frag.hlsl` mirrors `Material::sampleTrilinearGrid` and
  replaces the diffuse ambient term when `FrameUniforms::probeBoundsMin.w`/`probeCounts.x` are
  set, with the constant `ambient` (or the sky cube) as the fallback. Sandbox `bProbes` +
  `gpu-probes.json` exercise it. Radiance-cascade multi-bounce quality stays the open GPU work;
  the grid is a data seam, not a baked level asset.
- **The alternatives, and why they are not first:** probe grids with octahedral depth (DDGI) and
  L2 spherical harmonics from a cubemap. Baked lightmaps are **not** on the list: the project
  targets open worlds, and a per-level bake that has to run before a level can ship is exactly
  the workflow an open world cannot afford. That removes the usual "just bake the static part"
  escape hatch, which is why radiance cascades (or probes) have to carry the ambient term
  rather than complement a bake. The material model still carries an occlusion input
  (`occlusionStrength` plus an occlusion texture, §3.3) - it is simply produced by a tool per
  *asset*, not by a lighting bake per *level*.

### 5.6 Transparency, and whether deferred kills it

The material model already resolves `AlphaMode` into a `RenderState` (blend/depth-write) and
carries an `AlphaTestState` with a reference value, plus a render queue with bias. So the
*contract* is written; what is missing is the pass that consumes it and a decision on how
transparent fragments find an order.

- **Sorted blending** - *Ready at tier 3; the ordering half is placed (§10)* as
  `TransparencyQueue`. Queue by render queue, sort back-to-front per object (per triangle if a mesh is genuinely intertwined), depth-write off, blend on. Correct
  for the common cases, wrong for anything intersecting, and it re-sorts every frame.
- **Alpha testing** - *Ready (state exists)*. `AlphaTestState` with a reference value is
  already resolved from `alphaCutoff`; it writes depth, needs no order, and aliases badly on
  thin detail because a binary accept/reject destroys sub-pixel coverage.
- **Hashed alpha testing** - *Hashed forward path and temporal resolve landed (§10).*
  `hashedAlpha` and `interleavedGradientNoise` are the reference, with coverage equal to alpha;
  the forward shader opts into the hash behind `[Graphics] bHashedAlpha`, and `TaaPass`
  (`GFX/LteTaa.hpp/.cpp`, `Shaders/taa.comp.hlsl`) provides the pre-bloom history/jitter resolve
  with a 3x3 neighbourhood clamp. The weighted-blended OIT pass remains open; hashed alpha still
  wants a temporal quality tier in its caller (not every pipeline enables TAA).
- **Weighted blended OIT** - *Seam placed (§10), and the default answer.*
  `WeightedBlendedBuffer` with its `accumulateWeightedBlended`/`resolveWeightedBlended` pair is
  the reference the pass transcribes, asserted order-independent. Two extra targets: one
  accumulating `colour * alpha * weight` (premultiplied, HDR), one accumulating `alpha *
  weight`; a resolve divides and composites. Order-independent, one geometry pass, no
  atomics, no per-pixel lists - which is why it is the only OIT technique that fits all five
  targets as-is. Its weakness is depth perception: a purely weighted blend cannot show a
  nearer object occluding a farther one unless the weight function encodes distance.
- **Layered weighted blended OIT and stochastic layered blending** - *Deferred quality tiers.*
  Both keep a small number of layers per pixel instead of one accumulated bucket (`k` render
  targets, or a fixed-size per-pixel array), trading bandwidth for order fidelity;
  stochastic coverage in layers removes the banding a hard layer count produces. They are the
  honest upgrade path *after* the two-target version is measured, not an alternative to it.

**Does deferred shading kill order-independent transparency?** For one technique, yes; for the
others, no - the conflict is narrower than it looks, and it is about *where coverage is
resolved*, not about deferred itself.

| Technique | Forward | Deferred | GLES 3.2 | Why |
|---|---|---|---|---|
| Sorted blending | yes | yes, transparents stay forward | yes | Needs a per-frame order; a G-buffer has no order to give. |
| Alpha test | yes | **only** with a forward transparent pass, or a visibility/coverage stage | yes | A single-layer G-buffer stores one fragment per pixel, so a discard has nothing to discard *from*: the classic deferred renderer simply cannot draw foliage. This is the real conflict, and why 2011-era engines went forward+ for vegetation. |
| Hashed alpha | yes | yes, if the coverage hash is evaluated in the resolve/coverage stage | yes | The hash needs screen position, which exists in both paths; the noise needs TAA. |
| Weighted blended OIT | yes | yes - it is a resolve over two extra targets | yes | It never asks for order; it asks for *sums*. Transparent geometry can be shaded forward into the two targets while opaque geometry stays deferred. |
| Layered WBOIT | yes | yes | yes, at a bandwidth cost | `k` targets is a memory decision, not a pipeline decision. |
| Depth peeling / per-pixel lists | yes | needs an A-buffer or a visibility buffer | yes, if packed to 32 bits | Depth peeling itself needs no atomics, only extra geometry passes. A linked-list A-buffer needs atomics that **do** exist in ES 3.2 (32-bit image atomics, ESSL 3.20), but no 64-bit atomics exist anywhere in ES, so index and count have to share one `uint` - which caps the list length per pixel. |
| Stochastic transparency | yes | yes, with a multisample target and a resolve | yes | ES 3.2 has the sample variables in core (`gl_SampleID`, `gl_SamplePosition`, `gl_SampleMask`, per-sample execution), so it no longer needs `OES_sample_variables`; what it still needs is the multisample path of the `RenderTarget` seam (§3.2). |

So the answer to "or does it?" is: **deferred costs us alpha-tested foliage, not OIT.** Three
viable combinations exist, and the choice is a tier-5 measurement rather than a design
commitment today: (a) all-forward with WBOIT, (b) deferred opaque plus forward transparent
with WBOIT, (c) deferred opaque plus a visibility/coverage stage, which restores alpha test
and makes hashed alpha natural because coverage is *computed* rather than stored. Option (c)
is the modern one and the most expensive; option (b) is what this roadmap expects to ship
first, because it reuses the forward surface function of §3.3 unchanged.

### 5.7 Post-processing: HDR, tonemapping, bloom, DOF, motion blur, grain

- **HDR pipeline** - *Done (tier 2, the hinge).* Every effect below assumes the scene target is
  `RGBA16F` and that colour stays linear until the very end. `Gfx::HdrChain`
  (`GFX/LtePostChain`) owns that target: `RGBA16F` colour plus depth for the scene, an `RGBA8U`
  intermediate for the display-referred image, and three recorders - bloom, the tonemap
  composite, and the AA resolve. `Kld::TextureFormat` already had `RGBA16F`/`RGBA32F`, so this
  was a target-creation choice plus the discipline of doing every composite in linear space.
- **Tonemapping** - *Done (tier 2, one curve choice).* Reinhard, ACES and Hable's Uncharted 2
  curve live in `Gfx::GradeSettings` (`GFX/LteColorGrading`, §5.10), which is a *separate pass*
  after the HDR target, so the choice is data (a quality tier) and not a rewrite. The CPU
  reference implements the same curve, which makes "this pixel should be grey 0.5" testable -
  `UnitTests '[grading]'` and `'[postchain]'` pin the curve at fixed inputs.
- **Auto exposure** - *Done (tier 2, histogram).* `Gfx::AutoExposurePass` (`GFX/LteAutoExposure`)
  logs luminance into a 256-bin histogram per tile (`exposure_histogram.comp`, 2x2 box-averaged
  half-resolution samples, a `groupshared uint[256]` per 8x8 group), merges the tiles with a
  256-thread reduction (`exposure_adapt.comp`), adapts the weighted log average with
  `1 - exp(-dt / tau)` and writes a 1x1 `RGBA32F` state image (`r` adapted luminance, `g` derived
  exposure). `HdrChainDescription::autoExposure` opts the chain in: the passes measure the final
  pre-bloom colour (they never modify it) and `ColorGradingPass` multiplies the derived exposure
  into `GradeSettings::exposure` through its optional slot-2 exposure image; `GradeSettings::shade`
  takes the same multiplier as an optional argument, so the CPU twin stays exact.
  `AutoExposurePass::recordReadback`/`HdrChain::recordExposureReadback` read the 1x1 state back
  through `OpReadImage2D` and `decodeExposureReadback` decodes `r`/`g` (`ExposureState`) for a HUD
  or eye-adaptation readout. `luminanceBin`,
  `buildExposureHistogram`, `weightedLogAverageLuminance`, `adaptExposure` and
  `exposureForLuminance` are pinned by `[exposure]`, the chain wiring by `[postchain][exposure]`;
  disabled leaves every grade number unchanged. The method is AcerolaFX's
  (<https://github.com/GarrettGunnell/AcerolaFX>, <https://bruop.github.io/exposure/>,
  <https://alextardif.com/HistogramLuminance.html>), with our single
  `targetLuminance`/`exposureScale` pair replacing the camera-model calibration.
- **VDR and quantisation** - *Ordered and blue-noise dithering wired; 10-bit output landed as an
  opt-in, unvalidated on an 8-bit device.* HDR content stored in an 8-bit target bands; the fixes are dithering against the
  output bit depth and, where the display supports it, a 10-bit swapchain. Lottes' VDR talk treats
  the whole chain - HDR render, filmic curve, dither, display encoding - as one pipeline, which is
  why the tonemap, the dither and the output encoding are specified *together* here rather than as
  three unrelated passes. `Elv::Util::OrderedDither` is the 4x4 quantiser and
  `Elv::Util::BlueNoiseDither` is the deterministic interleaved-gradient threshold; `GradeSettings`
  selects them with `DitherMode::Ordered`/`BlueNoise`/`Off` (`dither` remains the master switch),
  `ColorGradingPass` mirrors the choice in its shader and `GradeSettings::shade` mirrors it on the
  CPU. `[grading][dither]` pins both modes, switching and the depth rule. 10-bit output landed as
  an opt-in and stays unvalidated on this 8-bit device: `Format::RGB10A2U` (packed R10G10B10A2,
  `Euphemy/Media/Image/EuphImageType.hpp`) is the enumerator, `DeviceConfig::tenBitOutput`
  (`[Graphics] bTenBitOutput`, forwarded as `MhRenderingDeviceCreationInfo::tenBitOutput`) asks
  for it, and HAL 1.4 reports `HalCapabilities::presentationFormat` (what the default framebuffer
  presents with, `INVALID` = 8-bit) and `supportsTenBitStorageImage` - the post chain writes its
  targets through storage images, and Vulkan strips the storage usage for a format without
  `VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT`. Vulkan selects `VK_FORMAT_A2B10G10R10_UNORM_PACK32` with
  `SRGB_NONLINEAR` through `Vk::chooseSurfaceFormat` when the surface offers it and the opt-in is
  set; the GL family and both Direct3D backends translate the format (`GL_RGB10_A2` with
  `GL_UNSIGNED_INT_2_10_10_10_REV`, `DXGI_FORMAT_R10G10B10A2_UNORM`) but report an 8-bit
  presentation (a GL visual belongs to the window; the Direct3D 11 chain is bit-blt).
  `GradeSettings::ditherDepth` (`DitherDepth::TenBit`) quarters the dither offset to the ten-bit
  LSB - `ditherScale`/`noiseStep` in the 80-byte grade block, the CPU twin on
  `OrderedDither<std::uint16_t, 1023>` and `BlueNoiseDither::stepForBits` - and
  `HdrChainDescription::outputFormat` selects an `RGB10A2U` LDR target. The Sandbox gates on both
  capabilities (`bTenBitOutput` off by default) and decodes its X11 capture through the visual's
  channel masks.
- **Bloom** - *Done (tier 2, cheap and enormous).* `Gfx::BloomPass` records the bright pass into a
  half-resolution `RGBA16F` level and halves from there, then walks back up with a 0.5/0.5
  combine per level. The construction is deliberately energy-conserving - an area average down, a
  normalised tent up, a convex pair between - so a bright square's total output does not depend on
  the level count; `Gfx::BloomPyramid` is the CPU reference that proves it
  (`UnitTests '[bloom]'`). The "physically based" refinement of §5.7 (a mip chain weighted by
  exposure) is a tuning change, not a new structure; the primitives it is assembled from -
  separable box/Gaussian, Kawase downsampling, and the ping-pong buffer every multi-pass blur
  needs - are worked through in [`BLUR.md`](BLUR.md).
- **Depth of field with bokeh** - *Rendered: bounded DOF and near/far bokeh gather (§10).*
  `circleOfConfusion`, `DofSettings`, `BokehSettings`, `bokehCocSplit`, `bokehKernelOffsets` and
  `bokehFill`/`bokehGatherPixel`/`bokehDofImage` are the CPU references
  (`GFX/LteScreenSpace.hpp`); `Gfx::DofPass` (`dof.comp.hlsl`) and `Gfx::BokehDofPass`
  (`bokeh_coc.comp`, `bokeh_fill.comp`, `bokeh_gather.comp`, `bokeh_composite.comp`) are the
  compute recorders, optional stages of `HdrChain` after TAA (`[postchain][dof]`,
  `[postchain][dof][bokeh]`). Both read the full-resolution depth after transparency, which is
  why they sit where they do. Production-quality bokeh reconstruction stays a quality tier.
- **Motion blur** - *Rendered: bounded per-pixel blur plus the velocity producer (§10).*
  `Gfx::MotionBlurPass` (`motion_blur.comp.hlsl`) filters the scene colour along the
  screen-space velocity texture it is handed (clamped segment, up to 32 samples), and
  `Gfx::motionBlurPixel` is the CPU twin (`[postchain][motionblur]`). The velocity texture is
  produced by `Gfx::VelocityPass` (`velocity.comp.hlsl`): it unprojects the scene depth through
  the shared `reprojection_common.hlsl` helpers (`worldAt`/`sampleUvOf` are the same ones TAA
  uses), reprojects through the previous view-projection and writes `currentUv - previousUv`
  into an `RG16F` target; `Gfx::screenVelocity` is its CPU twin, and `Gfx::velocityOf` the
  underlying reprojection reference. `HdrChain::resolve` uses a caller-supplied velocity texture
  when one is passed and otherwise records `VelocityPass` itself, skipping the stage on a first
  frame (`previousViewProjection` identity). Sandbox `bMotionBlur` + `gpu-motionblur.json`
  expose it. Per-object blur still needs per-object velocities in the buffer; the seam is the
  same texture.
- **Lens flare (image-space)** - *Rendered as an optional look pass; the visibility half is
  `Gfx::LteFlares` (§10).* `LensFlare`/`resolveScreenFlares` answer "is this light visible, where,
  how big and how occluded" against the depth pyramid; `Gfx::LteLensFlare`
  (`GFX/LteLensFlare.hpp`, `Shaders/lens_flare.comp.hlsl`) is the *look* over that list: per visible
  `ScreenFlare`, `ghostCount` soft discs mirrored along the light-to-centre axis, a halo ring around
  the screen centre and a horizontal anamorphic streak, all through Acerola's cubic window
  (`flareWindow`, the `WindowCubic` of `AcerolaLensFlare.shader`) and added to the scene in HDR.
  `LensFlareLookSettings` holds the look, `lensFlareLayer`/`lensFlarePixel` are the CPU reference and
  `LensFlarePass` is the compute recorder; `HdrChain` records it as the optional `lensflare` node
  between the exposure measurement and bloom (the flare layer moves neither the exposure nor
  escapes the bloom). It is deliberately not part of the bounded core: it consumes the
  `ScreenFlare` list `resolveScreenFlares` already returns, so it adds no new visibility machinery
  and stays off by default (`HdrChainDescription::lensFlareEnabled`). The reference's angular noise
  mask for the streak and its per-ghost chromatic aberration are not implemented -
  `[occlusion][flare][lensflare]` pins the window, the zero cases, linearity, the ghost axis, the
  halo ring and the streak band.
- **Film grain** - *Rendered in the composite.* The hash is `Gfx::filmGrain` over
  `Material::interleavedGradientNoise`, and `GradeSettings::grain` / `grainFrame` feed it through
  `ColorGradingPass` after the sRGB curve and before the ordered dither. It is luminance-scaled
  (`1 - luma`) so shadows get more grain than highlights, and it is the cheapest way to hide
  8-bit banding and hashed-alpha noise. `GradeSettings::shade` is the per-pixel CPU reference and
  `[grading][grain]` pins the amplitude, animation and zero-strength bypass.
- **Anti-aliasing** - *FXAA opt-in, plus the existing one-pass morphological resolve.* The chain
  can record `AntialiasMode::None`, `AntialiasMode::Smaa` (the original morphological pass:
  `Gfx::SmaaPass`, `Shaders/smaa.comp.hlsl`, CPU reference `Gfx::smaaResolve`) or
  `AntialiasMode::Fxaa` (`Gfx::FxaaPass`, `Shaders/fxaa.comp.hlsl`, CPU reference
  `Gfx::fxaaResolve`). FXAA is the requested cheap luma-edge filter: it compares the centre with
  its four cardinal neighbours, classifies the edge axis from the second difference and blends
  toward the stronger neighbour by `clamp01(difference / range) * maxBlend`; flat or sub-threshold
  neighbourhoods are preserved bit for bit. It is selectable from the Sandbox Graphics page as
  `[Graphics] sAntiAliasing` (`off`/`fxaa`/`smaa`/`taa`; `taa` enables the pre-bloom temporal
  resolve with Halton camera jitter and history reset). TAA has landed as `Gfx::TaaPass` in
  `HdrChain`: ping-pong `RGBA16F` history targets, reprojection through the previous unjittered
  view-projection, 3x3 neighbourhood clamping and `resolveTemporal`/`haltonJitter` references
  (`[screenspace][taa]`, `[postchain][taa]`). MSAA/SSAA remain deferred: Kaldi has the
  multisample image and resolve ops, but Lotte has no multisampled `RenderTarget` pass yet
  (§3.2); 10-bit output is an opt-in (§5.7) that remains unvalidated on an 8-bit device.

### 5.8 Geometry, scale and picking

- **Instancing** - *Ready at the draw level (tier 4); the record is placed* as `InstanceRecord`/`instanceTexels` (§10), and the HAL now has a **per-instance vertex step mode**: `Kld::VertexStepMode::Instance` on an `AttributeDescriptor` reads the per-instance stream at vertex binding 1 (`Kld::VertexDescriptor::instanceStride`, bound with `OpBindVertexBuffer{ binding = 1, instanceDivisor = 1 }`), implemented on Vulkan, GL/GLES, D3D11 and D3D12. `Gfx::ShellPass` is its first consumer (the per-instance shell index); the `InstanceBuffer` SSBO path stays because a GPU-driven renderer wants per-instance data readable inside a shader, which a vertex stream is not. glTF's `EXT_mesh_gpu_instancing` and the importer's `GltfNode::instanced` flag already say which nodes are candidates.
- **Batching** - *Partly there.* The GUI renderer already batches by pipeline and flushes on
  texture change; the 3D equivalent is per-material and per-mesh merges, which is a *content
  pipeline* task (`.lmesh` stores one vertex/index pair per mesh with submeshes) more than a
  renderer task. Merging draw calls by material is the first win and needs no new vocabulary.
- **GPU-driven draws** - *Vote and grass compaction landed (tier 6); general multi-instance
  compaction open (§10).* Indirect draws exist in the
  HAL (`OpDrawIndexedIndirect`), and `GpuCullPass` (`GFX/LteGpuCulling.hpp`) now performs the
  compute vote: `gpu_cull.comp.hlsl` uses the shared `procClipBoxVisible` rule
  (`clip_volume.hlsl`, the GPU twin of `Elv::Util::clipBoxVisible` in `ElvFrustum.hpp`) with an
  optional NDC margin (`CullOptions::ndcMargin`, `0.2` -> `-1.2..1.2`) and an optional
  box-to-camera distance limit, writes the visibility list and one
  `DrawIndexedIndirectCommand` per instance, and `recordDraw` emits the indirect draw. The CPU
  twin `cullInstances(viewProjection, camera, instances, CullOptions)` applies the same rules
  through `clipBoxVisible`/`squaredDistance` and matches it (`[culling][gpu]`). Local instance
  base addressing is still missing on the Vulkan 1.0 baseline (`firstInstance` is not available),
  so a GPU-driven *multi-instance* draw is either one command over a compacted index list or a
  vertex-stage visibility test. The grass field below is the compaction consumer
  (`grass_cull.comp` votes and scans, `grass_compact.comp` compacts into one index list per
  LOD, `GrassDraw` emits one `DrawIndexedIndirect` per LOD); the same shape for general
  multi-mesh instancing is the recorded follow-up.
- **Chunked grass field** - *Done (tier 6).* `GFX/LteGrass.hpp/.cpp` is the §5.8 content
  producer: `GrassFieldSettings`, the 32-byte `GrassInstance`, the grid-ordered `GrassChunk`
  table with `Elv::Util::Aabb` bounds, the deterministic CPU scatter
  (`initialiseGrassField`, `EuphNoise` gradient jitter + `cellRandom2D` hash, height maps through
  `Elv::Util::bilinearSample`), `grassChunkIndex`/`buildGrassChunks`,
  `grassChunkCullInstances`/`cullGrassInstances` (the `GpuCullPass` vote with the margin and the
  distance limit), `grassLodForDistance`/`grassLodChain` (`screenSpaceError`, `LodChain`,
  `LodSelector` hysteresis), `grassWindOffset` (root pinned, scrolling `latticeGradient2D`
  field) and the blade/quad mesh builders. The GPU path is `GrassScatterPass`
  (`grass_scatter.comp.hlsl`), the chunk vote through `GpuCullPass`, and `GrassDraw`
  (`grass.vert.hlsl`/`grass.frag.hlsl`): one instanced draw per LOD mesh over the whole scatter
  buffer, with the vertex stage collapsing hidden chunks and the other LOD's distance half and the
  fragment stage using `shadeDirectionalPbr` (`pbr_shading.hlsl`) plus hashed alpha. Pinned by
  `[grass][scatter]`, `[grass][cull]`, `[grass][lod]`, `[grass][wind]`, `[grass][mesh]`,
  `[grass][pass]`.
- **LOD** - *Selection seam and a content producer landed (tier 6); the mesh generator is still
  open.* `screenSpaceError` and `selectLod` are keyed on the projected size of a mesh's bounding
  sphere, `LodChain`/`LodSelector` add hysteresis/debounce and `GrassDraw` is the first consumer
  (`grassLodForDistance` for the shader predicate, `grassLodChain` for the selector). The visible problem is the same one mipmapping solved for textures:
  as the camera recedes (especially at a small window), subpixel triangles, normal and
  specular detail break into fizzing geometry instead of resolving to a stable silhouette. MSAA
  only affects edge coverage and TAA only temporally reuses shading; neither replaces a lower
  geometric complexity.

  The intended producer is a multiple-mesh LOD chain in `MeshData`/`.lmesh` (several meshes
  sharing one node/material source, each with its own error/triangle metadata), selected per
  instance with hysteresis so the threshold does not oscillate while the camera jitters.
  Transitions need a policy: dithered/stipple crossfade or geomorphing hide the swap, and the
  shadow pass uses its own LOD bias so a distant caster does not pop from the shadow map before
  it pops on screen.

  **Artist-authored vs automatic.** Hero assets may supply hand-authored LODs as overrides, but
  level geometry should not require an artist to author three copies of every wall. The planned
  path is automatic LOD generation with optional artist overrides: an offline build/import step
  (or equivalent import-side simplifier) generates chains with a content-aware simplifier -
  quadric error metric / edge collapse and/or vertex clustering - preserving open boundaries,
  UV seams, normals/tangents, material and submesh boundaries, alpha-test/cutout silhouettes,
  vertex colours, skin weights and morph-target boundaries, with a geometric error bound per
  level. Level geometry generated from brushes/BSP-style sources is the primary target because
  it is numerous and procedural; hero characters and props can author explicit chains where
  automatic simplification damages their silhouette. The generator runs offline first so its
  output is deterministic and testable; a runtime generator is a later option only if the
  cache/build step cannot cover dynamic geometry.

  The CPU proof for this family is a simplifier invariant/error test and a selection test
  feeding `selectLod`; the GPU proof is a capture comparing near/far silhouettes and shadow
  stability. Nothing here changes the current renderer: today one mesh is drawn with one
  bounds-based culling test and no LOD swap.
- **Scene graph** - *Deferred on purpose.* [`FRAME_GRAPH.md`](FRAME_GRAPH.md) states the
  distinction already: a frame graph is not a scene graph, and the culler takes a span of
  volumes with an ADL `classify` rather than assuming a hierarchy. A scene graph is an
  *application* layer (transforms, parent-child, dirty flags) - useful, well understood, and
  not something the renderer should own before there is a renderer.
- **3D picking** - *Seam placed and Sandbox hookup landed (§10).* `Elv::Util::Ray` and `intersect` (against `Aabb`
  and `Sphere`) live in `Elvavena/Util/Math/ElvRay.hpp`, `Camera::rayThroughPixel` already builds the
  world-space ray from a screen point, and `[ray][picking]` pins the slab test and the
  inside-the-volume cases. `GltfSceneView::pick` now maps a pixel ray to the nearest primitive
  bound and reports its node/material; no selection outline is rendered.
- **Large worlds** - *Floating origin rendered; local-space geometry upload and a scene origin
  manager remain (§10).* `FloatingOrigin`/`floatingOrigin` (`GFX/LteInstancing.hpp`) are the
  CPU seam; `FrameUniforms::worldOrigin` is re-added in the forward and skinned shaders and
  `ShadowPass::setWorldOrigin` carries the origin into the shadow cascades, so a world far from
  the origin renders correctly relative to the camera (`[instancing][largeworld]`,
  `[world][large]`). The clip-space conventions already hold one depth convention across
  backends, which is the part that usually breaks first.

### 5.9 Sky, water and particles

- **Skybox and cubemaps** - *Sky pass and skybox-driven IBL rendered.* The
  sandbox mounts the skybox packs under `/skybox/{cloudy,planet,seamless}`, decodes
  `Cubemap_Sky_21-512x512.png` as a 4x3 cross, uploads the six faces and their mip chain, and
  `Gfx::SkyboxPass` draws a fullscreen triangle before opaque geometry by reconstructing each
  view ray with the inverse view-projection. The same cubemap feeds the forward pass's runtime
  IBL at texture slot 10: the diffuse term samples a high mip along the shading normal and the
  specular term samples the reflection vector at a roughness-selected mip with `integrateBrdf`.
  The offline clamped-cosine convolution and GGX prefilter remain the asset pipeline's job.
- **Atmosphere** - *Single-scattering LUT rendered; a full multi-scattering model remains
  (§10).* `AtmosphereSettings`, `atmosphereScattering` and `AtmosphereLut`
  (`Material/LteAtmosphere.hpp`) build the sky LUT on the CPU, and `SkyboxPass` takes an
  optional atmosphere LUT texture at slot 1 (`atmosphereParameters`: enabled, sun direction) so
  the sky and the directional light share one scattering function (`[atmosphere]`). It is the
  one place where "physically based" changes the *look* of the whole scene rather than one
  surface; the sky-driven IBL upload has since landed (see §10 row "IBL"), the full Bruneton
  multi-scattering is the remainder.
- **FFT ocean** - *Rendered (tier 6).* `GFX/LteOcean.hpp/.cpp` holds the reference pair
  (`buildOceanSpectrum`, `inverseDftHeights`, `forwardDft`, `OceanComputePass`) and, alongside it,
  the production FFT ocean of Acerola's `FFTWater.compute` (MIT): the JONSWAP + TMA spectrum with
  a Donelan-Banner / `cos²` spread (`OceanSpectrumSettings`, `jonswapSpectrum`, `tmaCorrection`,
  `directionalSpread`, `shortWavesFade`), the box-Muller initial spectrum `h0(k)` from
  `EuphNoise::cellRandom2D` (`initialSpectrumCoefficient`), the conjugate-pair evolution with a
  dispersion quantised to `2π / repeatTime` (`evolveSpectrum`, periodic at `repeatTime`), the
  radix-2 inverse FFT (`Elv::Util::fft2D` from `Elvavena/Util/Math/ElvFft.hpp`) and the
  Jacobian/slope/foam/buoyancy assemble step (`assembleOceanMaps`). The inverse is
  **unnormalised** - the parity oracle `inverseDftHeights` is too - while `forwardDft` keeps its
  `1/N²`. `OceanFftPass` records six dispatches (`ocean_spectrum.comp`, `ocean_evolve.comp`,
  `ocean_fft.comp` twice - rows then columns, one group per line, `float4[2][256]` groupshared at
  8 KiB - `ocean_assemble.comp` over layered storage images and the `ocean_foam.comp` diffusion)
  into a `RGBA32F` displacement array, a `RG32F` slope array and an `R32F` buoyancy target, which
  needed the array-texture path in Kaldi and Lotte (`createTexture2DArray`, `StorageTextureArray`,
  array `usage`, layer-aware `OpBindStorageImage`). The six dispatches read five `OceanFftBlock`
  copies, one uniform buffer each (`kBlockCount`, bound at offset 0): a recorded
  `UpdateBufferObject` carries a pointer the backend reads at submit time, so one shared block
  mutated before each dispatch uploaded the last values to all of them and the column FFT ran as
  a second row pass - the cascade arrays then held the spectrum transformed along one axis only,
  which is what the viewer showed as the k-space stripe, lobes and rings. (Packing the copies as
  ranges of one buffer is not an option either: `glBindBufferRange` needs the offset to be a
  multiple of `GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT`, 64 on Mesa hardware and 256 on NVIDIA.)
  `OceanFftPass::spectrumBuffer()` exposes the transform output so a readback can compare the GPU
  against `Elv::Util::fft2D` (it matches to 1e-6 relative error); `Gfx::WaterPass`
  (`water.vert`/`water.frag`,
  `Material/LteWater.hpp`, `water_common.hlsl`) samples the arrays by layer, applies the distance
  fade, meso normal, Schlick Fresnel, GGX sun specular, environment reflection, subsurface
  scatter and foam, and shares `shadow_visibility.hlsl` with the forward shader. Pinned by
  `[elvavena][fft]`, `[kaldi][facade][array]`, `[rendertarget][array]`, `[ocean][fft]`,
  `[ocean][assemble]`, `[ocean][pass]`, `[ocean][material]`, `[ocean][water]`. Foam diffusion
  (`ocean_foam.comp`, `diffuseOceanFoam`), the reflection slot (`WaterPass` slot 17) and the
  Sandbox `bWater` capture (`gpu-water.json`) have since landed (§10); the reference
  `CS_AccumulateFoam` stays a stub, and the Sandbox water binds the `ScreenSpaceReflectionPass`
  target at slot 17 as well as the sky cube.

  Against Acerola's reference the water was then corrected on four fronts (§10 water row):
  `OceanWindSea` + `oceanCascadeSpectra` partition one wind sea across the cascades (peaks at
  `peakFactor * omega(2 pi / patch_c)`, short-wave fade at `shortWavesFade / k_nyquist`) instead
  of all four cascades sharing one gale spectrum; the cascade arrays carry a mip chain
  (`StorageTextureArray::generateMipmaps`, `OpGenerateTextureMipmaps`, `[ocean][pass]`) which the
  vertex stage reads at `cascade + WaterDrawOptions::vertexLodBias` and the fragment stage
  through `Sample`; the fragment stage samples the cascade fields at the *undisplaced* parameter
  coordinates (`surfaceXZ`, `water.vert`), so the choppy horizontal displacement no longer warps
  the slopes and foam; and the sky reflection is linearized (`srgbToLinear`, as the skybox pass
  does) and takes the larger of the roughness mip and a derivative-based mip for the reflection
  vector, which keeps the sky cube's compact sun from aliasing on the ripples.
  `WaterPass::recordSurface` (`water_surface.frag.hlsl`) writes the encoded meso normal and the
  surface depth into a small target so `ScreenSpaceReflectionPass` can march from the water
  pixels against the opaque scene (`ssr.comp.hlsl` surface slots 3/4).

  Foam was the last piece: the reference's thresholds (`foamBias` 0.85, `foamThreshold` 0) assume
  a far gentler sea - on the Sandbox's alpha 0.0162 chop 35 % of texels dip below a Jacobian of
  0.85, the per-cascade equilibrium `foamAdd * biased / (1 - exp(-foamDecay))` saturates, and
  summing the four cascades' foam (`water.frag`) pushed 88 % of texels over 1, so the sea turned
  to solid foam colour within ~2 s. The Sandbox now uses `foamBias` 0.55 / `foamThreshold` 0.05
  (only Jacobians below 0.5 foam, ~5 % of texels) and `water.frag` folds the cascades in as a
  **coverage union** (`waterFoamCombine`, `1 - (1 - a)(1 - b)`, twin `Material::waterFoamCombine`)
  instead of a sum: a long headless capture went from 99 % whitish pixels to 7 %.
- **Particles** - *Compute update and indirect billboard draw rendered (§10).* `Particle` /
  `ParticlePool` (`GFX/LteParticles.hpp`) integrate on the CPU as the reference,
  `softParticleFade` softens the against-depth edge, and `ParticlesPass` is the HLSL compute
  update + `DrawIndexedIndirect` billboard draw (`particles.comp/vert/frag`, `[particles]`).
  A production spawn/emitter system and material integration stay open (additive blending is
  inherently order-independent; alpha-blended smoke is what WBOIT's weight function exists for).
- **Volumetric fog and light shafts** - *Bounded fullscreen composite and CPU froxel seam landed;
  cluster-grid compute remains open.* `Gfx::FroxelFogPass` (`GFX/LteFroxelFog.hpp/.cpp`,
  `Shaders/fog.comp.hlsl`) integrates extinction and the Henyey-Greenstein directional phase along
  each bounded view ray; `integrateFogSegment`, `fogTransmittance`, `henyeyGreenstein` and the
  trilinearly sampled `FroxelVolume` are the CPU reference (`[fog]`). The fog stage is optional
  and ordered before TAA in `HdrChain`; Sandbox exposes it as `bFog` (`gpu-fog.json`). The
  cluster-grid compute volume that fills per-cell froxels remains the next step; the
  clustered-light code is the direct ancestor for it.

### 5.10 Colour grading (the CLUT, and why 3D textures are already fine)

A colour lookup table is the cheapest "make the picture look like a film" tool there is: one
3D texture fetch in the final composite, indexed by the tonemapped colour, returns the graded
colour. It is listed here rather than under "post-processing" because its *data* path is
already done, and because it is the project's first real consumer of a 3D texture.

- **The data path exists.** `Euph::Media::Image::Clut` (Euphemy) holds a blue-major
  `PixelRGBA_U8` cube, loads the common 2D **tile atlas** layout (one tile per blue slice,
  tiles filled left to right and top to bottom, so a 64-cube is that familiar 512x512 image),
  writes it back out, and samples it trilinearly with `Elv::Util::TrilinearWeights` as the CPU
  reference. `Kaldi` has had the other half all along: `OpCreateTexture3D`,
  `TextureBindingType::Texture3D` and a `maxTexture3DSize` capability on every backend.
- **The pass exists.** `Lotte::Gfx::ColorGradingPass` (`GFX/LteColorGrading`) is the composite: exposure -> tonemap -> CLUT, a fullscreen triangle from `SV_VertexID`, the scene at slot 0 and the table as a `sampler3D` at slot 1. `GradeSettings::shade` is its CPU reference, so the look is asserted without a GPU. The scene handle may be a **render target image**: Kaldi's `bindTexture` falls through to the image table when the texture table misses, which is what lets render-to-texture feed a post chain without a copy.
- **Why the tile atlas and not a 3D image format.** Every LUT tool ships a PNG, because an
  image viewer can show it and the file is small. `Clut::fromAtlas` exists to make that a load
  step rather than a shader trick: the GPU still samples a cube, and nothing reconstructs a
  slice from two fetches.
- **Colour space is the LUT's business, not the loader's.** `Clut::sample` interpolates the
  stored values and does nothing else; a table built for log-encoded input must be fed
  log-encoded values, and the pass that samples it is where that convention is documented.

Two things this rules out, deliberately: grading a **deferred** G-buffer per material (the
grade is a screen-space operation, not a surface property), and doing it *before* bloom (bloom
operates on light, not on graded colour).

### 5.11 Occlusion culling: queries against a low-poly depth pyramid

Frustum culling rejects what is off screen ([`CULLING.md`](CULLING.md) §3). The occlusion
method this project settles on rejects what is on screen but already hidden, and it is **one
method with three parts** - the depth source, the hierarchy, and the test:

1. **The depth image comes from an ultra-low-poly rendition of the level.** A separate occluder
   set - the level's floors, walls, ceilings and large props, decimated to a few thousand
   triangles - is rendered depth-only into a small image (typically a quarter or an eighth of the
   target's resolution, `[0, 1]` depth), by the GPU in a depth-only pass *or* by a small software
   rasteriser that produces the same image. It is deliberately not the scene: a complex 3D entity
   is never drawn to fill it, which is the point - testing whether an entity is hidden must not
   cost more than drawing it.
2. **That image is reduced into a hierarchical depth buffer** whose levels store the *farthest*
   depth in each tile (the nearest under reverse-Z). Averaging, the usual mip reduction, would
   store a depth no pixel had and could hide something visible.
3. **Candidates are tested against the hierarchy**, not against individual depth samples: one
   projection of the candidate's bounds plus a handful of tile reads says "behind every tile it
   covers, therefore occluded", and anything else says "draw it". The GPU form of the same test is
   an occlusion query per candidate proxy; the CPU form is the pyramid read. Both answer through
   the same `OcclusionGate`, so a renderer never asks which one it holds.

This is also the honest way to describe it in the 1990s vocabulary of §6: it is a **primitive
conservative depth prepass**. One depth-only pass over a decimated occluder set, a reduction that
only ever errs towards drawing, and a per-candidate test that is cheaper than the draw it
replaces.

| Piece | Where it stands |
|---|---|
| The pyramid, its polarity rule and the reduction | **Done** - `GFX/LteOcclusion.hpp`, `UnitTests '[lotte][occlusion]'` |
| The gate seam and frustum-then-gate composition | **Done** - `OcclusionGate`, `cullBoxes` |
| Rendering the low-poly depth image (GPU pass or software rasteriser) | **CPU software rasteriser landed** - `rasterizeOccluderDepth` clips near-plane triangles, fills pixel centres and initialises the far plane, feeding `HierarchicalDepthBuffer::build` (`[lotte][occlusion]`). A GPU depth-pass/readback path is still open |
| The query-pool half (`QueryOcclusionGate`) | A documented stub that answers `Unknown`, which means "draw" |

The software path needs no readback and is testable headless; a GPU occluder pass can replace it
through the same image contract (row 0 at NDC `y = +1`) once a renderer owns the depth pass. Once
before it.

## 6. The era checklist

The framing the project actually cares about: a late-1990s engine's feature list, executed with
a modern API and modern shaders. Each row is a technique that shipped then, the technique that
replaced it, and where it lives in this note.

| Then (1996-2003) | Now | Where |
|---|---|---|
| Software transform and lighting, fixed-function pipeline | Vertex shaders driven by a vertex descriptor and a material | **Done** (`LteMeshData`, `Kld::VertexDescriptor`, `MaterialDescription`) |
| Vertex-coloured lightmaps baked per level | **Not replaced by a bake**: open worlds cannot pay a per-level pre-bake, so the ambient term moves to radiance cascades or probes | §5.5 (CPU `IrradianceProbeGrid` + `ProbeUpdatePass` compute update landed; forward-shader probe binding open) |
| BSP tree with a precomputed PVS | Frustum culling plus a hierarchical occlusion gate | **Done** ([`CULLING.md`](CULLING.md)) |
| Portals and mirrors | Occlusion queries and Hi-Z against a low-poly occluder depth (§5.11); planar reflections for a floor | **Partial**: software occluder rasterizer, planar-reflection math, bounded SSR reference/pass and the recursive portal/mirror child-view builder landed; GPU Hi-Z trace, a mirror material consumer and GPU occluder/query path open (§5.11, §5.4) |
| Stencil shadow volumes (Doom 3) | Shadow maps, cascades, point maps | §5.3 (volumes deferred) |
| Sphere/cylinder environment maps with texgen | Cubemap IBL, split-sum specular | §5.2, §5.9 (**landed**: CPU convolution/prefilter/LUT, uploaded to cubes + LUT texture and sampled by the forward shader; a GPU prefilter pass is the next quality step) |
| 8-bit framebuffer with ordered dithering | HDR `RGBA16F`, filmic tonemap, blue-noise dither, 10-bit output | §5.7 (ordered + blue-noise dither landed; 10-bit output opt-in landed, unvalidated on this 8-bit device) |
| Fixed-function fog | Froxel volumetrics and light shafts | **Partial**: bounded fullscreen volumetric fog + CPU froxel seam landed; cluster-grid compute open (§5.9) |
| Multitexture (D3D7 era) | A material graph with a surface script dialect | **Done** ([`MATERIALS.md`](MATERIALS.md)) |
| Sprite billboards and CPU particle updates | GPU particles with a compute update | §5.9 (**landed**: CPU reference + HLSL compute upload + `DrawIndexedIndirect` billboard seam, `[particles]`) |
| Alpha-tested foliage and fences | Hashed alpha testing with a temporal resolve | **Partial**: hashed forward opt-in + TAA history/jitter landed; sorted transparent pass/open caller tiers remain (§5.6) |
| Per-model LOD chains (two or three levels per mesh) | Screen-space-error LOD chains | §5.8 (abstract `LodChain`/`LodSelector` with hysteresis/debounce landed; `.lmesh` producer open) |
| Per-vertex keyframe animation and boneless hacks | A joint palette in an SSBO | **Done** (`Gfx::SkinPalette`, `lambert_skinned.vert`, skinned forward draw, `shadow_skinned.vert` skinned shadow caster) |
| Glide and software-raster clip-space quirks | One clip-space convention, adapted per backend | **Done** ([`LteClipSpaceConventions`](../../Lotte/GFX/LteClipSpaceConventions.hpp)) |
| Per-frame `glBegin/glEnd` calls | Batched opcode streams with persistent buffers | **Done** (`GfxOp`, `GuiGeometryBatch`) |

The interesting column is the last one: everything in the "Then" list either already exists in
modern form or has a *named* replacement above. Nothing about the 1990s feature set is
mysterious; what is expensive is the middle of the pipeline - a correct BRDF, a shadow
cascade, and a tone curve - which is exactly what tiers 1-2 are.

## 7. The first five pull requests

The order is fixed by §4, and each step is small enough to be reviewed as one change. Each one
lands *with its test*, or it does not land.

1. **Camera + `RenderTarget` + scoped pass.** **Done** (`GFX/LteCamera`, `GFX/LteRenderTarget`,
   `UnitTests '[camera]'`, `'[rendertarget]'`). A `Camera` holding view/projection/near-far, the
   clip depth form and the frustum built from them (the culler already accepts the plane set); a
   `RenderTarget` (colour, optional depth, clear values) and a `RenderPassScope` that records
   `BeginRenderPass`/`EndRenderPass` with the right load/store ops. The recorded op stream is
   asserted - attachment formats and usage, load ops with and without a clear, the depth clear,
   the framebuffer extents - and the projection under both depth conventions, checked against
   `glm::perspectiveRH_NO`/`orthoRH_NO`.
2. **The `shade()` CPU reference with Lambert, plus the forward pass that calls its shader
   twin.** **Done** (`Material/LteShading.hpp`, `GFX/LteForwardPass.hpp`, `Shaders/lambert.*.hlsl`,
   `UnitTests '[shading]'` and `'[forwardpass]'`). A `shade()` that is the definition rather than an
   approximation of one, the shipped transcription it is checked against, and a pass that records
   the documented nine-command sequence into a `RenderTarget`. §7.2 records what is in place, the
   four decisions the plan had left open, and what the pass deliberately does not own.
3. **GGX, normal mapping and a linear pipeline.** **Done.** `Material::shadePbr` is the
   reference (GGX with `alpha = roughness²`, height-correlated Smith visibility, Schlick Fresnel,
   `F0 = mix(0.04, albedo, metallic)`, the `(1 - F)` diffuse split), `Shaders/lambert.frag.hlsl`
   is its transcription - the module keeps its name because the pass that binds it is named after
   the pass - and `shadingNormal` implements the tangent-space path with `normalScale` honoured.
   The linear pipeline is the `linearToSrgb`/`srgbToLinear` pair, called once by the composite
   pass. `[shading][ggx]` holds the white-furnace check, the normal-map flip on a symmetric
   surface, the distribution's unit normalization, the Fresnel endpoints and the sRGB anchor
   points; the shader is checked for both new constants. The camera position joined the frame
   block (128 bytes at the time; 448 since the light matrix, cascades, spot shadow and fog were added)
   parameters) and metallic/roughness/normalScale joined `SurfaceConstants` (48 bytes; the
   material-map and emissive step grew it to 64).
4. **One directional shadow map.** **Done.** `DirectionalShadowMap` provides the orthographic
   light camera, world-to-shadow coordinates, normal/slope bias and the bilinear-weighted PCF reference;
   `ShadowPass` records the depth-only pipeline/uniform/draw; and the forward pass now binds that
   depth image at texture slot 0 and carries the light matrix and the biases in its frame block
   (`DirectionalShadowMap::applyTo`), so `lambert.frag.hlsl` performs the reference lookup. A frame
   with no map binds a 1x1 "fully lit" texture and leaves the enable flag clear, which is why the
   pipeline could gain the binding without a second shader variant.
5. **HDR target, tonemap, bloom, SMAA - and the CLUT fetch of §5.10.** **Done.** `Gfx::HdrChain`
   (`GFX/LtePostChain`) owns the `RGBA16F` scene target and the `RGBA8U` display intermediate, and
   records bloom -> tonemap + CLUT -> AA into the caller's target; `buildPlan()` hands the same
   frame to a `LinearFrameGraph` as four passes, so the ordering is a plan and not a comment. The
   tests are the two the plan asked for: the tonemap curve at fixed inputs (`[postchain]` freezes
   ACES + sRGB at 0.5 -> 0.80743) and bloom energy (`[bloom]`: a bright square's total output does
   not grow from one level to eight, the peak drops and the footprint widens). The AA pass is a
   one-pass morphological resolve rather than full SMAA, and §5.7 says so.

After those five, the tree has a *renderer* - a camera, a target, a surface function, a shadow,
and an HDR post chain - and every family in §5 becomes an addition to a working pipeline
rather than a new one. That is the whole point of the ordering.

### 7.1 What step 1 left in place

| Piece | Contract | Pinned by |
|---|---|---|
| `Camera` | `lookAt`/`setPerspective`/`setOrthographic`, clamped so a resize storm cannot produce NaNs; `viewMatrix()`/`projectionMatrix()`/`viewProjection()`; `position()`/`forward()`; `frustum()` for the culler; `rayThroughPixel` for picking; `depthRange()` for the two clip depth forms | `UnitTests '[camera]'` |
| `RenderTarget` + `RenderPassScope` | Images, framebuffer and the pass bracket, with clear choices and load/store ops; descriptors are pinned by the factory's `retain()`, so the scope may be dropped on the spot | `UnitTests '[rendertarget]'` |
| `ClipSpaceConventions` | The y mirror, the front-face declaration (the same on every backend) and the HAL viewport rectangle - unchanged by step 1, now consumed by the camera | `UnitTests '[clips]'` |

Three things step 1 deliberately does **not** own, so step 2 does not expect them: a resize
policy (the caller recreates the target), MSAA (Kaldi has the ops, no Lotte pass records them -
§3.2), and the translation from a `FrameGraph` plan to recorded passes (`FRAME_GRAPH.md` §5).
A forward pass records into a target handed to it; that is enough for a first frame.

### 7.2 What step 2 left in place

| Piece | Contract | Pinned by |
|---|---|---|
| `Material::shade`, `SurfaceInputs`, `LightSet`, `DirectionalLight` (`Material/LteShading.hpp`) | Lambert in linear space: `albedo * (1/pi * pow(clamp(N.L, 0, 1), 1) * lightColour + ambient)`, with `unlit` returning `albedo` unchanged. Header-only and device-free | `UnitTests '[shading]'` - eight frozen rows plus the properties |
| `Material::SurfaceConstants` | The surface function's per-draw constants - base-colour factor, flags, metallic/roughness/normal scale, alpha cutoff and emissive factor/strength - in the 64-byte std140 layout the shader's `b1` block declares, plus `inputs()`, which builds the reference's `SurfaceInputs` the way the shader builds its interpolants | a `static_assert`, `[shading]`, `[forwardpass]` |
| `Shaders/lambert.vert.hlsl`, `Shaders/lambert.frag.hlsl` | The transcription of `shade`, compiled by `ShaderGen` into the library (`embeddedShader("lambert.frag")`). `column_major` is stated so the uploaded bytes are glm's `mat4` on every backend | `[shader][embedded]` (valid SPIR-V, cross-compiles) and `[shading]` (its constants agree with the header's) |
| `Gfx::ForwardPass`, `FrameUniforms`, `frameUniformsOf` (`GFX/LteForwardPass.hpp`) | The pass: `BeginRenderPass` -> `SetViewport` -> `BindPipeline` -> `BindVertexBuffer` -> `BindIndexBuffer` -> `BindUniformBuffer(0)` -> `BindUniformBuffer(1)` -> `DrawIndexedTriangles` -> `EndRenderPass`, into the `RenderTarget` it is handed | `UnitTests '[forwardpass]'` |

The sequence is nine commands, not eight, because the surface constants are their own block (decision
2 below). Both uniform buffers are created **before** the pass opens - a buffer cannot be created
inside a render pass - which is why a frame that changes its lights prepends two
`CreateBufferObject` ops and the steady state does not.

**Four decisions the plan above left open, now made:**

1. **One shader source, HLSL, in `Lotte/Shaders/`.** The first draft put a WGSL twin under
   `UnitTests/shaders/`, because the test tree was the place a shader could be compiled without
   `dxc`. But Lotte already compiles its own manifest at build time, and a WGSL twin would be a
   second transcription of the one function [`REUSE.md`](../REUSE.md) §1 refuses. So the shader
   ships once, and the parity test reads the module the renderer actually binds
   (`embeddedShader("lambert.frag")` -> SPIR-V -> GLSL). Nothing is lost: a host without `dxc`
   cannot build Lotte at all.
2. **Two uniform blocks: one per frame, one per draw.** The plan had camera and lights in one
   buffer and no home for the albedo. The split is the honest one - the camera changes per frame,
   the material per draw - and it is also what lets a batching renderer (§5.8) rebind only slot 1
   between draws that share a camera. `SurfaceConstants` is that second block.
3. **The albedo is `baseColourFactor` x vertex colour.** §3.3 defines albedo as the product of the
   factors, the textures and the vertex colour; with no textures in this step, the factor is
   `SurfaceConstants::baseColour` and the vertex colour is `COLOR_0`, so the reference's `albedo`
   and the fragment's `albedo` are the same quantity. A block that also carries metallic and
   roughness arrives with step 3, when something reads it.
4. **The Sandbox quad is not wired yet.** The pass and its shader exist and are tested; the demo
   scene still draws only the GUI. Putting a 3D quad under it is §9's proof 3 - a pixel test behind
   an opt-in flag, on the one machine with a swapchain - and it is its own change. Nothing in the
   pass depends on it, and this note does not claim a picture it has not shown.

**What step 2 deliberately does not own**, so step 3 does not expect it: depth, blend and rasterizer
state (those are `MaterialDescription::RenderState`, and the renderer that keys pipelines on it is a
later step - so the first frame is one opaque draw with the backend's default state), MSAA and the
resize policy (§7.1), and the frame graph translation (§7.1). What the pass does own is the
*ordering*, because ordering is the part a backend cannot fix for you.

**Traps, and which of them is now a test:**

- draw with `depthRange() == ZeroToOne`; `MinusOneToOne` exists only for the CPU consumers that
  document the OpenGL convention (`ClusterGrid`, `HierarchicalDepthBuffer`), never for a pipeline;
- the viewport rectangle is top-left pixels and goes through `ClipSpaceConventions::halRect` -
  `[forwardpass]` asserts the rectangle the pass records;
- gamma is applied **once**, at the output; the reference works in linear radiance and an `RGBA8U`
  target stores what the output transform produced - neither the reference nor the surface shader
  contains a gamma;
- clamp `N.L` before scaling, and normalize the interpolated normal per fragment - the reference
  normalizes both vectors, and `[shading]` reads the `normalize(` out of the shader's GLSL;
- a `Pipeline` and its shader binaries must outlive submission (the factory retains what it is
  given, but the `ShaderBinaryDescriptor` array is the caller's) - `ForwardPass` owns both and says
  so in its header.

**Where the honesty is.** The reference is numeric (`[shading]`: eight frozen rows plus the
properties), the op stream is asserted command by command (`[forwardpass]`), and the shader is
checked *structurally*: it validates as Vulkan 1.0 SPIR-V and cross-compiles (`[shader][embedded]`),
and `[shading]` parses the cross-compiled GLSL and compares `1/pi` and the exponent on the cosine
with the constants the header exposes, so editing one side without the other fails. Nothing in the
gate can *execute* a fragment shader (`CLUSTERED_LIGHTS.md` §6 records the same gap for the compute
one), so the claim stays **"a checked shared transcription"**, not "pixels match" - the pixel
comparison is §9's proof 3 and waits for decision 4 above.

### 7.3 What steps 4 and 5 left in place

| Piece | Contract | Pinned by |
|---|---|---|
| `DirectionalShadowMap::applyTo(FrameUniforms&)` | Writes the light camera and the four lookup parameters (`x` enabled, `y` one texel, `z` normal bias, `w` slope bias) into the forward frame block; an unconfigured map writes `x = 0`, which is the shader's "no map" | `UnitTests '[shadow]'` |
| `ForwardPass`'s shadow binding | One `Texture2D` at slot 0 of set 0 and one sampler at slot 0 of set 1, declared for the fragment stage on every pipeline; a 1x1 `R32F` texture holding `1.0` is bound when the caller passes no map, and a nearest-filter sampler is what the depth comparison needs | `UnitTests '[forwardpass][shadow]'` |
| `Gfx::BloomSettings`, `bloomPrefilter`, `Gfx::BloomPyramid` | The soft-knee bright pass and the CPU mip chain; level 0 is half resolution, the downsample is a 2x2 area average, the upsample a normalised tent, the combine a 0.5/0.5 pair - which is what makes the composited energy independent of the level count | `UnitTests '[bloom]'` |
| `Gfx::SmaaSettings`, `smaaResolve` | The one-pass morphological resolve: largest luma contrast in a 3x3 neighbourhood, blended towards that neighbour by at most `maxBlend`, flat neighbourhoods untouched | `UnitTests '[smaa]'` |
| `Gfx::BloomPass` | One bright pass, `levelCount - 1` downsamples, `levelCount - 1` combines and a full-resolution scene+bloom composite, each its own `RenderTarget` pass into an `RGBA16F` intermediate; the per-level block and the composite block are created once, so a frame allocates no buffer | `UnitTests '[postchain]'` (opcode counts, level extents) |
| `Gfx::SmaaPass` | Records one fullscreen resolve; the caller brackets it, exactly like `ColorGradingPass` | `UnitTests '[postchain]'` |
| `Gfx::HdrChain` | The `RGBA16F` scene target, the `RGBA8U` intermediate, and `resolve()` = bloom -> tonemap + CLUT -> AA; `buildPlan()` describes the four passes (`scene`, `bloom`, `tonemap`, `smaa`) to a `LinearFrameGraph` | `UnitTests '[postchain][framegraph]'` |

**What steps 4 and 5 deliberately do not own**: a skinned shadow caster (the palette binding in
`ShadowPass`), cascades (§5.3), a 10-bit swapchain and MSAA (§3.2), and the recording half of the
frame graph (`FRAME_GRAPH.md` §5) - `HdrChain::resolve` records the post passes directly, and the
plan exists so that a graph-driven recorder can replace that method without changing the passes.

## 8. Refused or deferred, with the reason

These are not "planned but far away"; they are decisions, and they follow from the five-target
promise (Vulkan 1.0, GL 4.5, GLES 3.2, D3D11 SM 5.0, D3D12) and from the engine's stated scope
- rasterisation, compute and screen-space work, with no hardware ray tracing and no path
tracing - rather than from taste.

| Not planned | Why | What replaces it |
|---|---|---|
| Hardware ray tracing (DXR/VK_KHR_ray_tracing) | **Rejected outright**, and not for lack of hardware: no hardware ray tracing, no full path tracing, and no software scene ray tracer or BVH secondary-ray system. Ray-*adjacent* techniques are welcome only when they are bounded screen-space or local compute/fragment work (SSR/SSPR reflection and refraction, SSAO, parallax/POM, local volume/thickness marching, radiance cascades and compute probes); they are not a second renderer. | Screen-space reflection/refraction, SSAO, radiance cascades (§5.5) and compute probes. Offline tracing only in tooling, and never as a per-level bake. |
| Mesh shaders | No GLES 3.2 or D3D11 SM 5.0 counterpart, and the geometry they replace is not our bottleneck. | Compute-based culling and `OpDrawIndexedIndirect`. |
| Bindless / descriptor indexing | Kaldi's design is an explicit pipeline layout with a fixed binding model; bindless would change the HAL contract for every backend, not add a Lotte feature. | Explicit bindings, batched by pipeline (already the convention). |
| Variable-rate shading, work graphs, sparse resources | Backend- or extension-specific; a feature that three backends cannot express is a portability trap. | Stable per-target quality tiers. |
| Volumetric/voxel GI, 3D-texture fog | The resource path is not the problem: `OpCreateTexture3D`, `TextureBindingType::Texture3D` and a `maxTexture3DSize` capability exist on GL, GLES, Vulkan and both D3D backends, and the colour-grading LUT already uses them (§5.10). The feature is deferred, the plumbing is not. | Froxel volumetrics on the existing cluster grid (§5.9). |
| Cloth, hair strands, fluids as *simulation* | A physics engine is not part of this project, and a `PhysicsWorld` interface with no implementation would be a stub with a longer name (§1 refuses stubs). What the renderer owes a simulation is a **seam, not an API**: dynamic vertex/index buffers and SSBOs (present), instancing (tier 4), and a frame-graph pass the application owns (present). | The application plugs in its own solver and writes buffers, exactly as the procedural material library is consumed by writing pixels. |
| Stereo/multiview VR rendering | A swapchain and projection-matrix change per backend plus per-eye culling; valuable, but it is a platform project. | The camera abstraction (§3.1) is the prerequisite, and it is already planned. |

Two entries that used to sit in this table were **withdrawn** when the ES target was corrected
to 3.2: per-sample shading and hardware tessellation are available on all five targets, so they
are not refused - tessellation is planned (§5.1) and stochastic transparency is a quality tier
(§5.6). That is the distinction the two lists exist to keep: a *platform* gap is refused, a
*sequencing* choice is deferred, and confusing the two is how a roadmap turns into folklore.

## 9. How a family becomes tested

Nothing in §5 lands without one of the three proofs this tree already recognises. The point of
naming them here is that a roadmap without a test story is a wish list.

1. **A CPU reference with a Catch2 test.** The house pattern: `LteLightClusters` has a CPU
   pass the WGSL shader is compared against, the culler and the occlusion gate are CPU code
   with assertions, and `LteFrameGraph` is a scheduler that runs headless. Every shader in §5
   has a mathematical half - the BRDF, the tonemap curve, the cascade merge, the DFT - and that
   half is testable without a device. This is also why §3.3 exists as a *function*: a function
   has a reference, a pipeline does not.
2. **An op-stream test.** Record the pass into a `Kld::GfxOp` batch and assert the sequence:
   attachment formats, load/store ops, barrier order, draw ranges. `MeshUploadTests` already
   does exactly this for uploads, and it is the only way to test a render pass on a machine
   with no GPU - which is the CI we have.
3. **A Sandbox pixel test.** The one place with a real swapchain. Today it renders a cursor
   every frame and asserts nothing; the honest next step is a golden-image comparison behind an
   opt-in flag (a GPU is required, so it cannot live in `UnitTests`).

Two checks run over the *documentation* of each feature as well: `[docs]` enforces that this
note stays in the tree's shape, and `[provenance]` re-derives which shader producers can emit
what - so a technique that needs a feature no producer can emit fails a test instead of a
review. When a family ships, its line here changes status and gains the name of the file that
tests it; that is the contract of §1, and it is why the status words are worth writing down.

## 10. The seam inventory and open items

**Every non-rejected family in §5 has a named home in the tree.** This section is the index and
the single open-items table: one row per family, the type that *is* its seam, the tests that pin
the contract, what is still missing (the pickup list) and the owner to pick it up in. Revision 10
absorbed the former §11 pickup list into the last two columns, so a feature's state is written
here once: a §5 status line names its row, and a card that closes an item edits its row (seam,
test tag, open cell, owner) instead of adding a second list elsewhere.

A seam is placed only when it has an implementation for the degenerate case and a test, so
"placed" means "a caller can program against it today and a backend can grow behind it"; "named"
means the contract is written down here but the code does not exist yet, with the reason.

| Family (§) | Seam placed | Pinned by | Still open (pickup list) | Owner |
|---|---|---|---|---|
| normal mapping, bump (§5.1) | `Material::shadingNormal`, `decodeNormalSample` (`Material/LteShading.hpp`) | `[shading][normal]` | — (the forward shader applies the normal map with a tangent/derivative frame) | — |
| texture mipmaps and quality (§5.1) | `TextureUploadOptions`, backend `GenerateTextureMipmaps`, `[Graphics] uTextureSize` | `[forwardpass]`, headless asset run | texture compression and a streaming policy beyond the decoded-size cap | `Lotte/GFX/LteMeshUpload.*`, `Sandbox/GltfSceneView.*` |
| parallax, POM, shells, displacement (§5.1) | `Material::parallaxOffset`, `ParallaxSettings`/`parallaxOcclusion`, `TextureSlot::HeightMap`, `MaterialDescription::heightScale` (`Material/LteMaterialSurface.hpp`, `LteMaterialModel.hpp`), the 8-step march in `lambert.frag.hlsl`, `Material/LteShell.hpp` + `Gfx::ShellPass` (`shell.vert`/`shell.frag`, `recordShadow` + `shell_shadow.*`), `BezierPatch`/`TessellationPass` + `bezier.{vert,hull,domain,frag}`, `MeshPatch`/`MeshData::patches()`, `BezierPatchStream`/`buildBezierPatchStream`, `LBP1` (`writeBezierTopology`/`readBezierTopology`) and the Sandbox `gpu-tessellation.json` capture template | `[extensions][parallax]`, `[shell][material]`, `[shell][pass]`, `[shell][shadow]`, `[bezier][tessellation]`, `[bezier][pipeline]`, `[bezier][asset]` | the SPOM extras (silhouette clip, curvature horizon, self-shadow, the marched depth answer) | `Lotte/Material/LteMaterialSurface.hpp`, `Shaders/lambert.frag.hlsl`, `GFX/LteBezier.*`, `GFX/LteTessellationPass.*` |
| shell texturing (§5.1) | `ShellSettings` (including `bentNormalStrength`), `shellLayerHeight`, `shellLayerOffset`, `shellBentNormal`, `shellStrandSeed`, `shellStrandCoverage`, `shellAmbientOcclusion`, `shellLayerCountForDistance`, `shellShade` (`Material/LteShell.hpp`); `Gfx::ShellPass` (`shell.vert`, `shell.frag`, `shell_common.hlsl`, `pbr_shading.hlsl`); per-instance stream via `Kld::VertexStepMode::Instance` | `[shell][material]`, `[shell][pass]`, `[shell][shader]`, `[vertexformat]`, `[format][vulkan]` | the strand mask is procedural, not a shell-volume asset | `Lotte/Material/LteShell.hpp`, `Shaders/shell.frag.hlsl` |
| BSDF beyond metallic-roughness (§5.2) | Core `MaterialDescription` fields, `MaterialFeature` (including `Ior`), `MaterialTextureSamples`, `MaterialSurfaceSample`, `shadeMaterial`, `thinFilmTint`, `volumeTransmittance`, `dispersionIor`, `distributionGgxAnisotropic` (`LteMaterialModel.hpp`, `LteMaterialSurface.hpp`), `Gfx::TransmissionPass` + `Material::marchScreenSpaceRefraction` (`LteTransmission.hpp`) | `[material][extensions]`, `[extensions][shading]`, `[transmission]` | further energy/quality tuning; the screen-space march is bounded and falls back on misses | — |
| the descriptor language (§5.2, §5.10) | `SurfaceScript` core surface fields, `SurfaceScript::textures` (28 named slots: 19 PBR + `Detail` + 7 legacy + `Macro`) and `textureLayers`, core factor directives, legacy Phong fields and the `textureSlot`/`textureLayer` authoring blocks, with their canonical writer | `[material][script]` | per-binding GPU sampler selection is model-complete; the forward shader currently binds the shared material sampler for the extra slots | `Lotte/GFX/LteForwardPass.*` |
| point/spot lights (§5.2) | `PunctualLight`, `rangeAttenuation`, `spotConeFactor`, `incidentLight`, `shadePunctual`, `shadePunctualLights` (`Material/LteLighting.hpp`) | `[lighting]`, `[material][lighting][punctual]` | — (the forward shader's bounded array and cluster-map consumer; `shadePunctualLights` is the CPU twin of its punctual loop and `shadePunctual` neutralises `SurfaceInputs::shadow`, the sun's visibility, as the shader does; `LightSet` stays the tier-0 directional+ambient set) | — |
| area lights, LTC (§5.2) | `AreaLight`, `rectangleSolidAngle`, `areaLightRadiance`, `areaLightSpecular` (`Material/LteLighting.hpp`), `LtcTable`/`LtcMatrix`/`areaLightLtc` (`Material/LteLtc.hpp`) + forward area loop | `[lighting][area]`, `[material][lighting][ltc]` | the offline 64x64 Heitz LTC tables (the default `LtcTable` is the compact analytic one) and the forward shader's specular half, which is still the representative-point approximation | `Lotte/Material/LteLighting.hpp`, `Lotte/Material/LteLtc.hpp` |
| IBL (§5.2, §5.9) | `EnvironmentLight`, `ConstantEnvironment`, `integrateBrdf`, `shadeEnvironment` (`Material/LteLighting.hpp`), `CubemapImage`/`convolveIrradiance`/`prefilterRadiance`/`BrdfLut`/`CubemapEnvironment` (`Material/LteEnvironment.hpp`), `Gfx::SkyboxPass`, forward environment cube binding (`environmentCube`, split-sum) and the precomputed set: `ForwardPass::setEnvironmentIbl` at sampled-texture slots 12 (irradiance cube), 13 (prefiltered cube) and 14 (BRDF LUT), selected by `environmentParameters.x > 1.5` in `lambert.frag.hlsl` (`environmentSample`, LUT fetch), uploaded by the Sandbox from the sky faces (`buildEnvironmentIbl`) | `[ibl]`, `[ibl][prefilter]`, `[forwardpass]` | a GPU prefilter path (the convolution/prefilter is one CPU pass at load) and the full multi-scattering sky model | `Lotte/Material/LteEnvironment.*`, `Shaders/lambert.frag.hlsl`, `Sandbox/GltfSceneView.*` |
| probes, GI (§5.5) | `IrradianceField`, `ConstantIrradiance`, `shadeIrradiance` (`Material/LteLighting.hpp`), `IrradianceProbeGrid` (`Material/LteProbeGrid.hpp`), `updateProbeGrid`/`ProbeUpdatePass` (`GFX/LteProbeUpdate.hpp`, HLSL `probe_update.comp`), the forward probe binding (`ForwardPass::setProbeBuffer` slot 5, `FrameUniforms::probeBoundsMin/Max/probeCounts`, `sampleProbeIrradiance` in `lambert.frag.hlsl`) | `[gi]`, `[gi][probes]`, `[forwardpass][probes]` | radiance-cascade multi-bounce quality and GPU budget; the probe update is the one-pass ambient-plus-point-light fill | `GFX/LteProbeUpdate.*`, `Material/LteProbeGrid.*`, `Shaders/lambert.frag.hlsl` |
| cascaded shadow maps (§5.3) | `CascadeView`, `CascadeSettings`, `cascadeSplits`, `cascadeCorners`, `snapToTexel`, `selectCascade`, `computeCascades` (`GFX/LteShadowCascades.hpp`), `measureShadowStability` (`GFX/LteShadowStability.hpp`) | `[cascades]`, `[shadow][stability]` | atlas layout; numeric capture baseline/selection of further bias/filter tiers (§5.3) | — |
| point/spot shadows, PCSS/VSM (§5.3) | `DirectionalShadowMap`, `SpotShadowMap`, `PointShadowMap` (`GFX/LteShadowMap.hpp`) | `[shadow][point]` | per-light spot/cube arrays beyond the first spot and first point light; the quality tiers and the camera-motion shadow-stability study (§5.3) wait on a measurement | `Lotte/GFX/LteForwardPass.*`, `Shaders/lambert.frag.hlsl` |
| SSAO family (§5.4) | `DepthNormalSource`, `PlaneDepthSource`, `computeOcclusion`, `SsaoVariant` + `computeSsaoVariant`/`computeHbaoOcclusion`/`computeSaoOcclusion`/`computeGtaoOcclusion`, `SsaoSettings` (`GFX/LteScreenSpace.hpp`) + `Gfx::SsaoPass` (`GFX/LteSsao.hpp`, `ssao.comp.hlsl`) + MRT normal/ambient attachments | `[screenspace][ssao]`, `[rendertarget][mrt]` | the GPU shader still runs the base estimate; the HBAO/SAO/GTAO variants are CPU references only | `Lotte/GFX/LteSsao.*`, `Shaders/ssao.comp.hlsl` |
| reflections and refractions (§5.4) | `Material::marchScreenSpaceRefraction`, `marchRefractionHierarchy`/`cellExitDistanceUv` (`TransmissionDetail`), `compositeTransmission` (`LteTransmission.hpp`), `Gfx::TransmissionPass`, `Gfx::PlanarReflection`/`marchScreenSpaceReflection`/`ScreenSpaceReflectionPass` (`LteReflection.hpp`), `Gfx::DepthHierarchyPass` (`LteDepthHierarchy.hpp/.cpp`, `depth_hierarchy.comp.hlsl`; two channels: `nearestImageHandle()` for the reflection skip, `farthestImageHandle()` for the refraction one), the Hi-Z traversals both twins share (`marchHierarchy`, `ssr.comp.hlsl`'s `traceHierarchy`, chain at slot 5; `marchRefractionHierarchy`, `transmission.comp.hlsl`'s `traceHierarchy`, farthest chain at slot 7), `HdrChain::recordDepthHierarchy`/`depthHierarchyNearestImage`/`depthHierarchyFarthestImage` (one chain per frame); a separate transmissive-surface MRT target and forward transmission/volume records | `[transmission]`, `[reflection]`, `[reflection][ssr][hiz]`, `[transmission][screenspace][hiz]`, `[transmission][lotte]` | the reflection pass keeps its entry-colour fallback, with no hardware ray tracing (both screen-space marches traverse the Hi-Z chain) | `GFX/LteReflection.*`, `GFX/LteDepthHierarchy.*`, `GFX/LteTransmission.*`, `GFX/LtePostChain.*`, `Sandbox/GltfSceneView.*` |
| transparency (§5.6) | `TransparencyQueue`, `hashedAlpha`, `interleavedGradientNoise`, `WeightedBlendedBuffer`, `accumulateWeightedBlended`, `resolveWeightedBlended`, `compositeWeightedBlended`, `Gfx::TaaPass` (`LteTaa.hpp`), `Gfx::WboitPass` (`LteWboitPass.hpp`); hashed alpha opt-in wired in the forward shader behind `[Graphics] bHashedAlpha` | `[transparency]`, `[transparency][wboit]`, `[forwardpass]`, `[taa]` | layered/stochastic WBOIT quality and a caller-side transparent queue run; caller temporal quality tiers | — |
| HDR, tonemap, bloom, AA (§5.7) | `Gfx::HdrChain` (`GFX/LtePostChain.hpp`, `HdrChainDescription::outputFormat`), ordered/blue-noise dither with the depth rule (`GradeSettings`, `DitherMode`, `DitherDepth`) and film grain, FXAA/SMAA passes, `Gfx::TaaPass` (`LteTaa.hpp`), `Gfx::VelocityPass` (`velocity.comp.hlsl`, `reprojection_common.hlsl`), optional `FroxelFogPass`, `WboitPass`/`DofPass`/`BokehDofPass`/`AutoExposurePass`/`MotionBlurPass`/`LensFlarePass` | `[postchain]`, `[bloom]`, `[grading]`, `[taa]`, `[fog]`, `[postchain][dof]`, `[postchain][dof][bokeh]`, `[postchain][exposure]`, `[postchain][motionblur]`, `[occlusion][flare][lensflare]` | **10-bit output is opt-in and unvalidated on this 8-bit device** (`Format::RGB10A2U`, `DeviceConfig::tenBitOutput`, `HalCapabilities::presentationFormat`/`supportsTenBitStorageImage` at HAL 1.4, `Vk::chooseSurfaceFormat` on Vulkan, `DitherDepth`, `HdrChainDescription::outputFormat`; GL/GLES/D3D translate the format and report 8-bit), full SMAA (precomputed area/search textures) | `Kaldi` HAL, `Lotte/GFX/LtePostChain.*`, `Lotte/GFX/LteColorGrading.*` |
| auto exposure (§5.7) | `ExposureSettings`, `luminanceBin`, `buildExposureHistogram`, `weightedLogAverageLuminance`, `adaptExposure`, `exposureForLuminance` (`GFX/LteAutoExposure.hpp`), `Gfx::AutoExposurePass` (`exposure_histogram.comp`, `exposure_adapt.comp`), `ExposureState`/`decodeExposureReadback`/`AutoExposurePass::recordReadback`, `HdrChain::exposureImage`/`recordExposureReadback`, optional in `HdrChain`, `ColorGradingPass` exposure slot | `[exposure]`, `[postchain][exposure]` | — (a HUD or eye-adaptation readout reads the 1x1 state back through `OpReadImage2D` and decodes `r`/`g`; the exposure remains a `GradeSettings` multiplier at the composite) | `Lotte/GFX/LteAutoExposure.*` |
| depth of field, motion blur, grain, TAA (§5.7) | `circleOfConfusion`, `DofSettings`, `BokehSettings`, `bokehCocSplit`, `velocityOf`, `haltonJitter`, `filmGrain` (`GFX/LteScreenSpace.hpp`), `dofPixel`/`DofPass`, `bokehKernelOffsets`/`bokehFill`/`bokehGatherPixel`/`bokehDofImage`/`BokehDofPass`, `motionBlurPixel`/`MotionBlurPass` | `[screenspace][dof]`, `[screenspace][taa]`, `[screenspace][grain]`, `[postchain][dof]`, `[postchain][dof][bokeh]`, `[postchain][motionblur]` | production-quality bokeh/velocity reconstruction; the bounded passes and the near/far bokeh gather are landed | — |
| instancing (§5.8) | `InstanceRecord`, `instanceTexels` (`GFX/LteInstancing.hpp`); `Kld::VertexStepMode::Instance` + `VertexDescriptor::instanceStride` (`KldVertexFormat.hpp`), `VertexLayoutBuilder::withInstance` (`LteVertexFormat.hpp`) | `[instancing]`, `[vertexformat]`, `[format][vulkan]` | the per-instance SSBO binding (`InstanceBuffer` path) and the instanced draw; the per-instance vertex stream is used by `ShellPass` and `GrassDraw` | — |
| LOD (§5.8) | `screenSpaceError`, `selectLod` (`GFX/LteInstancing.hpp`), abstract `LodChain`/`LodSelector` (`GFX/LteLod.hpp`) with hysteresis/debounce and shadow-bias hook, `grassLodForDistance`/`grassLodChain` (`GFX/LteGrass.hpp`) | `[instancing][lod]`, `[grass][lod]`, `[grass][mesh]` | the `.lmesh` producer side for multiple meshes per node; automatic simplifier with artist overrides | `GFX/LteMeshFormat.*` |
| 3D picking (§5.8) | `Elv::Util::Ray`, `RayHit`, `intersects`, `intersect` (`Elvavena/Util/Math/ElvRay.hpp`); Sandbox `GltfSceneView::pick` reports the nearest primitive bound hit | `[ray][picking]` | no selection outline; the pick seam is complete | — |
| large worlds (§5.8) | `FloatingOrigin`, `floatingOrigin` (`GFX/LteInstancing.hpp`), `FrameUniforms::worldOrigin` re-added in forward/skinned shaders, `ShadowPass::setWorldOrigin` | `[instancing][largeworld]`, `[world][large]` | uploading local-space geometry and a production scene origin manager; the shader/block seam is landed | — |
| GPU-driven draws (§5.8) | `cullInstances` + `GpuCullPass` (`LteGpuCulling.hpp`): HLSL `gpu_cull.comp.hlsl` (`procClipBoxVisible` in `clip_volume.hlsl`) writes `DrawIndexedIndirectCommand` records, `recordDraw` emits the indirect draw; `CullOptions` (NDC margin, distance limit) extended from the clip-space vote, CPU twin `cullInstances(viewProjection, camera, ..., options)` | `[culling][gpu]`, `[elvavena][frustum]` | the grass field's vote/scan/compact + `InterlockedAdd` indirect args (`grass_cull.comp`, `grass_compact.comp`) is the consumer; general multi-mesh instancing still has no base-instance draw on Vulkan 1.0 | `GFX/LteGpuCulling.*` |
| chunked grass field (§5.8) | `GrassFieldSettings`, `GrassInstance`, `GrassChunk`, `GrassField`, `initialiseGrassField` (callable + height-map `bilinearSample` overload), `grassChunkIndex`, `buildGrassChunks`, `grassChunkCullInstances`, `cullGrassInstances`, `grassLodForDistance`, `grassLodChain`, `grassWindOffset`, `grassBladeMesh`, `grassQuadMesh`, `GrassScatterPass` (`grass_scatter.comp`), `GrassDraw` (`grass.vert`, `grass.frag`, `grass_common.hlsl`, `frame_constants.hlsl`) with the vote/scan compaction (`grass_cull.comp`, `grass_compact.comp`, `compactGrassInstances`, one `DrawIndexedIndirect` per LOD over the compact lists) and the depth-only `recordShadow` (`grass_shadow.vert`/`.frag`), Sandbox `bGrass` + `gpu-grass.json` (`GFX/LteGrass.hpp/.cpp`); `ShellPass::recordShadow` (`shell_shadow.vert`/`.frag`) is the sibling | `[grass][scatter]`, `[grass][cull]`, `[grass][lod]`, `[grass][wind]`, `[grass][mesh]`, `[grass][pass]`, `[grass][compact]`, `[grass][shadow]`, `[shell][shadow]` | the strand mask is procedural (no blade atlas); a terrain-conforming Sandbox grass scene is open | `Sandbox/GltfSceneView.*` |
| sky and environment (§5.9) | the `EnvironmentLight` seam above, `AtmosphereSettings`/`atmosphereScattering`/`AtmosphereLut` (`LteAtmosphere.hpp`), `SkyboxPass` optional atmosphere LUT term | `[ibl]`, `[ibl][prefilter]`, `[atmosphere]` | the cubemap capture/prefilter GPU upload and a full multi-scattering sky model | `Lotte/Material/LteAtmosphere.*`, `Lotte/GFX/LteSkybox.*` |
| water (§5.9) | `OceanSpectrumSettings`, `OceanWindSea`/`oceanCascadeSpectra`, `tmaCorrection`/`jonswapSpectrum`/`directionalSpread`/`shortWavesFade`/`dispersion`/`dispersionDerivative`/`quantisedDispersion`/`initialSpectrumCoefficient`/`evolveSpectrum`/`assembleOceanMaps`/`oceanHeightAt` (`GFX/LteOcean.hpp`), `Elv::Util::fft1D`/`fft2D` (`Elvavena/Util/Math/ElvFft.hpp`), `OceanFftPass` (`ocean_spectrum.comp`, `ocean_evolve.comp`, `ocean_fft.comp`, `ocean_assemble.comp`, `ocean_foam.comp`, `ocean_common.hlsl`) over `StorageTextureArray`s with mip chains (`generateMipmaps`); `WaterPass` (`GFX/LteWaterPass.*`, `water.vert`/`water.frag`/`water.surface.frag`/`water_common.hlsl`; foam slot 16, reflection slot 17, `vertexLodBias`, `recordSurface`) with the `waterRadiance` reflection overload, `diffuseOceanFoam`, `Material::WaterSettings`/`waterFresnel`/`waterNormalFromSlopes`/`waterSubsurface`/`waterRadiance` (`Material/LteWater.hpp`), Sandbox `bWater` + `gpu-water.json`; the reference pair `buildOceanSpectrum`/`inverseDftHeights`/`forwardDft` + `OceanComputePass` (`ocean.comp.hlsl`) is kept | `[ocean]`, `[ocean][fft]`, `[ocean][spectrum]`, `[ocean][assemble]`, `[ocean][pass]`, `[ocean][foam]`, `[ocean][material]`, `[ocean][water]`, `[elvavena][fft]`, `[reflection][ssr]` | the Sandbox water binds the `ScreenSpaceReflectionPass` target at slot 17 and feeds the resolve from `WaterPass::recordSurface` (normal + depth of the displaced grid, so the trace starts at the water and hits the opaque scene; slots 3/4 of `ssr.comp.hlsl`); the built-in Water Viewer scene (`sScene=Water Viewer`, `Sandbox/scripts/gpu-water-viewer.json`) is the model-less ocean view, its sun is the sky cube's own bright blob; the reference `CS_AccumulateFoam` is a stub (the diffusion is our extension, the viewer runs it at rate 0 like the reference); foam thresholds calibrated to this sea (bias 0.55, threshold 0.05) and the cascades folded in as a coverage union (`waterFoamCombine`) instead of a sum; procedural foam breakup noise and ray-traced reflections stay out of scope | `Sandbox/GltfSceneView.*`, `GFX/LteWaterPass.*` |
| particles (§5.9) | `Particle`/`ParticlePool` CPU integration, `softParticleFade`, `ParticlesPass` HLSL compute update + indirect billboard draw | `[particles]` | a production spawn/emitter system and material integration; the compute/indirect seam is landed | — |
| decals, detail, Bézier (§5.10 additions) | `projectDecal`/`decalLocal`/`DecalPass` + `clipDecalToSurface`/`batchDecalFragments` + `DecalMeshPass` (`LteDecals.hpp`, `LteDecalMeshPass.hpp`, HLSL `decal.comp`, `decal_mesh.*`), `detailUv`/`blendDetail` (`LteDetail.hpp`), `TextureSlot::Detail` + `.lss` `detail "<path>" <scale> [<strength>]` + forward slot 30 on `materialSampler` + `MaterialSurfaceUniforms::detail` (`lambert.frag.hlsl`), `BezierPatch`/`evaluateBezierPatch`/`recordBezierDraw` + `BezierTopology`/`patchAt`/`bezierPatchLevel`/`tessellateBezierSurface` (`LteBezier.hpp`), `TessellationPass` + `bezier.{vert,hull,domain,frag}.hlsl`, `writeBezierTopology`/`readBezierTopology` (`LteMeshFormat.*`) | `[decals]`, `[decals][clip]`, `[decals][mesh]`, `[detail][material]`, `[detail][surface]`, `[detail][forwardpass]`, `[detail][tessellation]`, `[bezier][tessellation]`, `[bezier][pipeline]`, `[bezier][asset]` | decal texture-slot binding from materials and multi-decal overlap ordering; a macro-variation layer beyond the detail map; GPU tessellation smoke captures in Sandbox | `GFX/LteDecals.*`, `GFX/LteDecalMeshPass.*`, `Shaders/decal*.hlsl` |
| portals and mirrors (§5.10) | `planarReflection`/`reflectAcrossPlane`, `PortalSurface`/`PortalKind`/`PortalChildView`/`buildPortalViews`, `PortalPair`/`portalTransform`/`buildPortalPairViews`, `PortalViewTargets` (`LteReflection.hpp`), and the material consumer `isMirrorSurface`/`portalSurfaceFromMaterial` (`LtePortalConsumer.hpp`) | `[reflection][planar]`, `[reflection][ssr]`, `[portal][mirror]`, `[portal][teleport]`, `[portal][targets]`, `[portal][material]` | per-view scene culling and recording the child passes into the targets | `Lotte/GFX/LteReflection.*` |
| world data — lightgrid, fog volumes, sky shells (§5.9–5.10) | `LightgridField` via shared `Material::sampleTrilinearGrid` (`LteProbeGrid.hpp`), `FogVolumeScene`/`bakeFogVolume`, `SkyShell`/`sampleSkyShell` (`LteWorldData.hpp`) | `[lightgrid]`, `[fog][volume]`, `[sky][shell]` | binary asset formats, per-zone baked lighting, cloud animation textures and GPU uploads | `GFX/LteWorldData.*` |
| occlusion culling (§5.11) | `HierarchicalDepthBuffer`, `OcclusionGate`, `cullBoxes`, `OccluderTriangle`/`rasterizeOccluderDepth`, `QueryOcclusionGate` (`GFX/LteOcclusion.hpp`); `LensFlare`/`resolveScreenFlares` (`GFX/LteFlares.hpp`); `traceHiZ`/`HiZTracePass` + `hiz_trace.comp` (`GFX/LteHiZTrace.hpp`); `OccluderDepthPass` (`GFX/LteOccluderPass.*`), `bindPortalConsumers` (`GFX/LtePortalConsumer.*`) | `[lotte][occlusion]`, `[occlusion][flare]`, `[occlusion][hiztrace]`, `[occlusion][query][occluder]`, `[portal][consumer][forward]` | the box-occlusion consumer of `HiZTracePass` is still open - SSR traverses the nearest-depth chain (`DepthHierarchyPass`), which answers the other question; the flare look pass is the next row | `GFX/LteOcclusion.*`, `GFX/LteHiZTrace.*` |
| lens flare (image-space) | `LensFlare`, `FlareSettings`, `ScreenFlare`, `screenEdgeFade`, `resolveScreenFlares` (`GFX/LteFlares.hpp`); the look pass `LensFlareLookSettings`, `flareWindow`, `lensFlareLayer`, `lensFlarePixel`, `LensFlarePass` + `lens_flare.comp.hlsl` (`GFX/LteLensFlare.hpp/.cpp`) and its optional `lensflare` chain node between the exposure measurement and bloom (`HdrChainDescription::lensFlareEnabled`) | `[occlusion][flare]`, `[occlusion][flare][lensflare]` | the reference's angular noise-mask streak and per-ghost chromatic aberration are not implemented, and there is no Sandbox light sprite yet | `GFX/LteLensFlare.*`, `Sandbox/GltfSceneView.*` |
| volumetric fog (§5.9) | `FogSettings`, `henyeyGreenstein`, `fogTransmittance`, `integrateFogSegment`, `FroxelVolume`, `FroxelFogPass` (`GFX/LteFroxelFog.hpp/.cpp`, `Shaders/fog.comp.hlsl`), Sandbox `bFog` + `Sandbox/scripts/gpu-fog.json` | `[fog]` | cluster-grid compute froxel fill; the current composite integrates one bounded view ray per pixel | `GFX/LteFroxelFog.*`, `Shaders/fog.comp.hlsl` |
| procedural materials, terrain, icon compute (§5.10) | `ProceduralMaterialTextures`/`ProceduralMaterialCache`, `TerrainMaterialPass` (`Procedural/LteMaterialGpu.*`), `IconGpuRenderer` (roles/Cut, EDT, blurred normals, material fills, painter, shadows/glow, patterns/extrusion, cube faces/dish/emblem/ray-cast/halo) | `[procedural]`, `[procedural][materials]`, `[procedural][materials][terrain]`, `[procedural][icon][gpu]` | a general scene-wide material-assignment policy beyond the Sandbox override; a custom `SurfaceMaterial` callback still needs pre-baking or the CPU path | `GFX/LteProceduralMaterialTextures.*`, `Procedural/LteMaterialGpu.*`, `Procedural/LteIconGpuRenderer.*` |

**The Sandbox** exposes the optional stages as config keys and headless capture templates in
`Sandbox/scripts`: `bProceduralMaterial`/`sProceduralRecipe=terrain`/`uProceduralSize`,
`bIconCompute`/`sIconStyle`/`uIconSize`, `bDof`, `bWboit`, `bGrass` (`gpu-grass.json`), `bWater`
(`gpu-water.json`), `bMotionBlur` (`gpu-motionblur.json`; `HdrChain`'s `VelocityPass` produces the
velocity image from depth and the previous view-projection), `bFog` (`gpu-fog.json`, the bounded
froxel-fog composite), `bProbes` (`gpu-probes.json`) and the tessellation template
(`gpu-tessellation.json`).

**Not on this list, on purpose.** Hardware ray tracing, mesh shaders and tessellation-as-a-feature
are refused or deferred in §8 with the reason, and §6 records the rest of the era table. A rejected
technique gets no seam, because a seam is a promise that someone will implement it.

**The rule this section follows** is §1's: a header states a contract someone implements, and a
test sees it. Every "placed" row above names the test tag that would fail if the contract changed;
every "named" row names what is missing instead of shipping an interface nobody can call.

## 11. Remaining integration gaps (pickup list)

The pickup list is the **"Still open (pickup list)" and "Owner" columns of §10** - the single
inventory. This section is kept as a pointer so references to "§11" stay valid: a card that
closes an open item edits its §10 row (seam, test tag, open cell, owner) rather than adding a
second list here.

Rows are ordered by family, not by effort. The smallest bounded pickups currently listed are the
decal material binding (row "decals, detail, Bézier").

## References

Notes in this tree that this one depends on, and the code it names:

- [`index.md`](index.md) — the graphics node this page belongs to.
- Khronos, *Physically Based Rendering in glTF* - <https://www.khronos.org/gltf/pbr/> - the
  core/extension list and policy behind §5.2 and `MATERIALS.md` §5.1.
- [`MATERIALS.md`](MATERIALS.md) — the one material model, the `.lss` dialect, the mesh
  pipeline and the animation/skin/instancing plan this note builds on.
- [`CLUSTERED_LIGHTS.md`](CLUSTERED_LIGHTS.md) — the light-to-cell assignment a clustered
  forward or deferred renderer consumes (§5.2, §5.9).
- [`CULLING.md`](CULLING.md) — the frustum and occlusion gate, and the depth-pyramid polarity
  rule that shadows and SSAO also have to honour (§5.3, §5.4).
- [`FRAME_GRAPH.md`](FRAME_GRAPH.md) — the scheduler a post chain runs on, and the list of
  features (barriers, aliasing) that wait for the `RenderTarget` seam (§3.2).
- [`SHADERS.md`](SHADERS.md), [`SHADER_PROVENANCE.md`](SHADER_PROVENANCE.md) — how a shader
  module in §5 is authored, compiled offline and proved portable across the five targets.
- `Lotte/GFX/LteClipSpaceConventions.hpp`, `Lotte/GFX/LteLightClusters.hpp`,
  `Lotte/GFX/LteMeshData.hpp`, `Lotte/GFX/LteMeshUpload.hpp`,
  `Lotte/GFX/LteSkinPalette.hpp`, `Lotte/Material/LteMaterialModel.hpp` — the inventory of §2.
- `Lotte/GFX/LtePostChain.hpp` — the tier-2 chain (§5.7, §7.5): bloom, the tonemap composite it
  reuses from `LteColorGrading`, the AA resolve and the four-pass plan.
- `Lotte/GFX/LteShadowMap.hpp` — the directional shadow map (§5.3): the light camera, the bilinear-weighted PCF
  reference, the depth-only pass and the frame-block half the forward shader samples.
- `UnitTests/tests/graphics/PostChainTests.cpp`, `UnitTests/tests/graphics/ShadowMapTests.cpp` — the executable
  specifications of the two above.
- `Kaldi/KaldiOperation.hpp` — the render-pass, barrier, draw and texture vocabulary the HAL
  already has.

Techniques, papers and talks. Several of these were read from privately held copies; only the
canonical sources are listed here, and a talk that exists only as slides is cited by venue and
year instead of a URL.

- J. F. Blinn, *Simulation of Wrinkled Surfaces*, SIGGRAPH 1978 — bump mapping.
- T. Kaneko et al., *Detailed Shape Representation with Parallax Mapping*, ICAT 2001.
- N. Tatarchuk, *Dynamic Parallax Occlusion Mapping with Approximate Soft Shadows*,
  SIGGRAPH 2006; M. McGuire, M. Mara, *Efficient GPU Screen-Space Ray Tracing*, JCGT 2014 - the
  march and refinement that silhouette POM reuses (§5.1).
- S. Jeschke, S. Mantler, M. Wimmer, *Interactive Smooth and Curved Shell Mapping*, Rendering
  Techniques 2007 (Eurographics Symposium on Rendering), pp. 351-360 - correct parallax,
  self-occlusion and silhouettes by ray-casting the volume inside prisms extruded from the
  triangles; the exact form silhouette POM is the single-layer approximation of (§5.1).
- Silhouette POM implementations, consulted for the technique rather than as specifications:
  three.js `silhouette-pom` (WebGPU/TSL - bounds clipping, curved silhouette, horizon trimming,
  self-shadowing, and the silhouette carved through the alpha-test path)
  <https://github.com/SkyeShark/threejs-silhouette-pom>; a Godot SPOM shader (silhouette clipping
  plus curved-surface horizon clipping, with the flat-versus-curved trade written down)
  <https://godotshaders.com/shader/spom-with-horizon-detection-self-shading-silhouette-clipping-parallax-occlusion-mapping-self-shading-horizon-trimming-erosion/>;
  CryEngine 5's parallax-mapping documentation
  <https://www.cryengine.com/docs/static/engines/cryengine-5/categories/23756816/pages/29450143>;
  and the *curved surface parallax occlusion mapping* note
  <https://shaderbits.com/blog/curved-surface-parallax-occlusion-mapping>.
- Y. Chen et al., *Shell Texture Functions*, ACM Transactions on Graphics (SIGGRAPH 2004) —
  fur and foliage shells (§5.1).
- C. Loop, S. Schaefer, *Approximating Catmull-Clark Subdivision Surfaces with Bicubic
  Patches*, ACM Transactions on Graphics 27(3), 2008.
- R. Cook, K. Torrance, *A Reflectance Model for Computer Graphics*, ACM Transactions on
  Graphics 1(1), 1982; B. Walter et al., *Microfacet Models for Refraction through Rough
  Surfaces*, EGSR 2007 (GGX).
- B. Burley, *Physically Based Shading at Disney*, SIGGRAPH 2012 course; B. Karis,
  *Real Shading in Unreal Engine 4*, SIGGRAPH 2013 course — the metallic-roughness convention
  and the split-sum approximation.
- E. Heitz et al., *Real-Time Polygonal-Light Shading with Linearly Transformed Cosines*,
  SIGGRAPH 2016 — area lights (§5.2).
- O. Olsson, M. Billeter, U. Assarsson, *Clustered Deferred and Forward Shading*, HPG 2012.
- L. Bavoil, M. Sainz, R. Dimitrov, *Image-Space Horizon-Based Ambient Occlusion*, SIGGRAPH
  2008 Talks; M. McGuire et al., *Scalable Ambient Obscurance*, HPG 2012 — the SSAO family
  (§5.4).
- T. Stachowiak, *Stochastic Screen-Space Reflections*, SIGGRAPH 2015 (Advances in Real-Time
  Rendering course).
- M. McGuire, L. Bavoil, *Weighted Blended Order-Independent Transparency*, Journal of
  Computer Graphics Techniques 2(2), 2013 — the default OIT answer of §5.6, published at
  <https://jcgt.org>.
- M. McGuire, M. Mara, *Phenomenological Transparency*, IEEE Transactions on Visualization
  and Computer Graphics, 2017 — the successor that models coloured transmission and
  volumetric shadowing.
- C. Wyman, M. McGuire, *Hashed Alpha Testing*, I3D 2017; C. Wyman, *Stochastic Layered Alpha
  Blending*, SIGGRAPH 2016 Talks — the coverage tricks of §5.6.
- A. Sannikov, *Radiance Cascades: A Novel Approach to Calculating Global Illumination*
  (2024), with implementations and follow-ups collected at <https://radiance-cascades.com/> —
  §5.5.
- J. Tessendorf, *Simulating Ocean Water*, SIGGRAPH 2001 course notes — the FFT ocean (§5.9).
- E. Reinhard et al., *Photographic Tone Reproduction for Digital Images*, ACM Transactions on
  Graphics 21(3), 2002.
- J. Hable, *Uncharted 2: HDR Lighting*, GDC 2010 — the filmic curve; T. Lottes, *Advanced
  Techniques and Optimization of VDR Color Pipelines*, GDC 2008 — HDR render, filmic curve,
  dither and display encoding as one chain (§5.7).
- B. Karis, *High-Quality Temporal Supersampling*, SIGGRAPH 2014; J. Jimenez et al., *SMAA:
  Enhanced Subpixel Morphological Antialiasing*, Computer Graphics Forum 2012 — the AA pair of
  §5.7.
- J. Jimenez, *Next Generation Post Processing in Call of Duty: Advanced Warfare*,
  SIGGRAPH 2014 — bloom and the tone-mapping/eye-adaptation pipeline.
- M. McGuire et al., *A Reconstruction Filter for Plausible Motion Blur*, I3D 2012;
  M. Potmesil, I. Chakravarty, *A Lens and Aperture Camera Model for Synthetic Image
  Generation*, SIGGRAPH 1981 — motion blur and depth of field.
- U. Haar, S. Aaltonen, *GPU-Driven Rendering Pipelines*, SIGGRAPH 2015 — §5.8.
- A. J. Preetham, P. Shirley, B. Smits, *A Practical Analytic Model for Daylight*,
  SIGGRAPH 1999; E. Bruneton, F. Neyret, *Precomputed Atmospheric Scattering*, EGSR 2008.
- The two tutorial collections the low-hanging fruit was scoped from:
  <https://learnopengl.com/> (lighting, shadows, PBR and IBL, deferred shading, HDR and bloom,
  OIT, instancing) and <https://ogldev.org/> (skybox, particles, picking, SSAO).
- Garrett Gunnell, *AcerolaFX* and *AcerolaFX-Godot* - reference implementations of the tier-2
  post chain (bloom, auto exposure, bokeh depth of field, GTAO) and the blur family:
  <https://github.com/GarrettGunnell/AcerolaFX>,
  <https://github.com/GarrettGunnell/AcerolaFX-Godot>.
- B. Bruop, *Auto Exposure* - <https://bruop.github.io/exposure/> - and A. Tardif,
  *Histogram Luminance* - <https://alextardif.com/HistogramLuminance.html> - the log-luminance
  histogram and the weighted log-average exposure the auto exposure stage follows.
- Garrett Gunnell, *Water* - the FFT ocean (JONSWAP spectrum, radix-2 IFFT, displacement/slope/
  foam) and the analytic water and atmosphere shaders of §5.9:
  <https://github.com/GarrettGunnell/Water>.
- Garrett Gunnell, *Shell-Texturing* - the shell-layer fur reference for §5.1:
  <https://github.com/GarrettGunnell/Shell-Texturing>.
- Garrett Gunnell, *Grass* - GPU-instanced chunked grass with a compute cull and distance LOD for
  §5.8: <https://github.com/GarrettGunnell/Grass>.
- Garrett Gunnell, *Post-Processing* - the Unity post-processing catalogue (bloom, DoG, Kuwahara,
  tonemapping curves, lens flare): <https://github.com/GarrettGunnell/Post-Processing>.
