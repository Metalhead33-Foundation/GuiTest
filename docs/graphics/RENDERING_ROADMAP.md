# Rendering roadmap {#doc_rendering_roadmap}

*A feature list, a modern API, and the order in which Lotte grows into it*

Status: roadmap note (revision 50 — 2026-12-25). **Documentation only.** It plans the feature
families, the order they can be built in, and how each one is proved; it ships no code and no
stub. Every technique below is written against the API that exists today, names the seam it waits
for (§3), and says which of the five shader targets constrains it.

Revisions 4-11 recorded the built tiers and their proofs: the skinned draw, the shadow maps and
cascades, the frame graph's barrier/alias/cull plan, the tier-2 HDR chain (bloom, tonemap + CLUT,
one-pass AA), the per-family seams of §5 with a CPU reference and a test each, the shadow-stability
metrics, the LOD and KTX2 gates, the status audit that corrected every "planned" line the tree
already rendered, the instanced forward pass (`ForwardPass::createInstanced`,
`lambert_instanced.vert.hlsl`, `GltfNode::instancing`, rendered through `SimpleInstancing`) and
the SSAO estimator variants in `ssao.comp.hlsl` (`SsaoSettings::variant`, Sandbox `uSsaoVariant`).
**Revision 12** landed the weighted-blended OIT emit stage - `WboitPass::setEmitPipelines`,
`recordClear` and `recordEmit`, the `wboit_accumulate.frag`/`wboit_revealage.frag` pair over
`lambert.vert`, and the Sandbox's `bWboit` transparent-queue run - closing the WBOIT accumulate item
of §10.1. **Revision 13** closes the two follow-ups that entry named: the emit targets attach the
opaque scene depth (`RenderTargetDescription::externalDepth`) so transparent fragments behind
opaque geometry are hardware-rejected, and layered/stochastic WBOIT is un-deferred - up to three
stochastic layers (`WboitPass::layerCount`, `wboit_resolve_layered.comp`, the CPU
`LayeredWeightedBlendedBuffer`, `HdrChainDescription::wboitLayers`, Sandbox `uWboitLayers`) with
per-layer depth moments and a back-to-front composite. **Revision 14** closes the
instanced-shadow-casters item of §10.1:
`ShadowPass::createInstanced` and `shadow_instanced.vert.hlsl` (sharing `instance_common.hlsl`
with `lambert_instanced.vert.hlsl`) let an `EXT_mesh_gpu_instancing` node cast every instance in
the directional cascades, the spot map and the point atlas, with the instanced `record` overloads
validating the range against the `InstanceBuffer`. **Revision 15** closes the selection-outline
item: `GFX/LteOutlinePass.hpp` (`OutlinePass::recordMask`, `record`, `outlineMaskEdge`/`outlinePixel`)
renders the picked geometry into an `RGBA8U` mask depth-tested against the shared scene depth and
composites its inner silhouette boundary with `outline.comp`, chained through
`HdrChainDescription::outlineEnabled`; the Sandbox lets a click select an item (`GltfSceneView::select`).
**Revision 16** closes the Hi-Z box-occlusion consumer: `HiZOcclusionConsumer`
(`GFX/LteHiZTrace.hpp`) owns the trace pass, catches its `ReadBuffer` callback into a per-candidate
verdict table and filters candidates through the new `cullBoxes` verdict overload
(`GFX/LteOcclusion.hpp`), so occluded boxes are dropped before the draws are recorded.
**Revision 17** closes the area-light LTC specular item: `LtcTable` (`Material/LteLtc.hpp`/`.cpp`)
decodes the offline 64 x 64 Heitz GGX table (`LteLtcTableData.inc`), `areaLightLtcSpecular` and
`shadeAreaLtc` evaluate the transformed-cosine polygon integral, `ltc_quad.hlsl` is the forward
shader's twin and `ForwardPass` binds the table as the storage buffer at slot 3 of set 3 (the
32-sampler table is full). **Revision 18** closes the per-binding sampler selection item:
`ForwardPass::materialSamplerDescriptions` resolves `Material::samplerFor` into the 16 sampler
binding slots the forward shader declares (0 shadow, 6 environment/IBL/portal, 14 material
channels), `ResourceFactory::createSampler(SamplerDescription)` creates and the pass caches one
sampler per distinct description, and `lambert.frag.hlsl` samples each material channel with its
own sampler (`[forwardpass][sampler]`). **Revision 19** closes the full SMAA item:
`SmaaPass` now records three compute dispatches (luma edge detection, blending weights from the
canonical AreaTex/SearchTex LUTs in `GFX/LteSmaaTableData.inc`, neighbourhood blending), the CPU
reference `smaaResolveImage`/`smaaResolve` runs the same LUT-driven chain, and the shaders
`smaa.edge`/`smaa.weights`/`smaa.resolve` share `smaa_common.hlsl` (`[smaa]`, `[postchain]`).
**Revision 20** closes the IBL GPU-prefilter item: `Gfx::IblPrefilterPass`
(`GFX/LteIblPrefilter.hpp`) records `ibl.irradiance`, `ibl.prefilter` and `ibl.brdf` into
six-layer `StorageTextureArray`s and a `StorageTarget` BRDF LUT, `StorageTextureArray::bindStorageMip`
addresses each roughness mip, `ForwardPass::setEnvironmentIbl` binds arrays at slots 12/13 and
`ibl_common.hlsl` shares the face mapping with `lambert.frag.hlsl` (`[ibl][prefilter]`,
`[forwardpass]`). `Material/LteAtmosphere` now ray-marches single and multiple scattering with
transmittance/sun shadowing (`[atmosphere]`).
**Revision 21** adds storage-capable 3D textures across every Kaldi backend:
`OpCreateTexture3D::usage` (`IMAGE_USAGE_STORAGE`) and `StorageTexture3D` make a 3D volume
compute-writable as `RWTexture3D` and sampleable as `Texture3D` (Vulkan adds a 3D mip storage
view, GL records storage usage, D3D11 creates a `TEXTURE3D` UAV, D3D12 emits a
`D3D12_UAV_DIMENSION_TEXTURE3D` descriptor). `FroxelFogPass` now fills a cluster-grid 3D storage
volume in `fog.fill` and integrates the bounded view ray through it in `fog.comp`, with
`integrateFroxelVolume` as the CPU reference (`[fog]`, `[rendertarget][volume]`).
**Revision 22** closes the decal material-binding item: `bindDecalMaterials`/`DecalMaterialBinding`
resolve each decal material's `TextureSlot::BaseColour` GPU handle and `Material::samplerFor`
sampler; `DecalMeshPass` binds those per batch, caching distinct samplers and ordering
overlapping batches by `RenderState::queue`/`queueOffset`, and `DecalPass` has a material-aware
overload with a second decal sampler (`[decals][material]`, `[decals][mesh]`).
The macro-variation layer (`TextureSlot::Macro`, `lambert.frag` slot 31) was already landed in
the detail work. **Revision 23** closes the portals-and-mirrors item: `PortalChildView` now carries
the split view/projection and clip depth range, `portalClipViewProjection` applies the clip plane as
an oblique near plane, `portalViewFrustum`/`portalBoundsVisible`/`cullPortalScene` cull scene boxes
per child view, and `recordPortalChildViews` clears each `PortalViewTargets` depth target and hands
culled draws a `PortalChildPass` (with `portalChildFrame` deriving child `FrameUniforms` for
`ForwardPass`) (`[portal][clip][cull]`, `[portal][targets][record]`). **Revision 24** closes the
shadow-arrays-and-tiers item: `SpotShadowArray` packs four spot maps into a 2x2 atlas and
`PointShadowArray` packs four point maps into a 6x4 multi-light face atlas, both filling the
per-slot `FrameUniforms` arrays the shader loops over; `CascadeShadowAtlas` packs the three
cascades into one 3x1 depth target (`FrameUniforms::shadowAtlas` remaps the cascade lookup); and
`ShadowQualityTier`/`shadowTierSettings`/`applyShadowTier` provide 512/2x2, 1024/3x3 and 2048/5x5
resolution/bias/PCF presets carried by `FrameUniforms::shadowQuality` (`[shadow][arrays]`,
`[shadow][atlas][cascades]`, `[shadow][tiers]`). **Revision 25** closes the shadow follow-ups:
`shadowFrustumIntersectsBounds`/`spotShadowIntersectsBounds`/`cullPointShadowFaces` cull caster
bounds per light tile/face before the pass record, `ShadowFilterMode` (`Pcf`/`Pcss`/`Vsm`) drives
the shader-side PCSS blocker/variable-penumbra and VSM moment branches in
`shadow_visibility.hlsl`, and `[Graphics] uShadowQuality`/`uShadowFilter` plus
`headless/shadow_quality_{low,medium,high}.json` and `headless/shadow_filter_{pcf,pcss,vsm}.json`
script the capture matrix (`[shadow][culling]`, `[shadow][filters]`).
**Revision 29** lands the multisampled `RenderTarget` seam: `RenderTargetDescription::samples`
creates multisampled colour/depth attachments through `ResourceFactory::createMultisampledImage2D`,
keeps one single-sample resolve image per colour attachment for sampling (`colorImage()`), and
`RenderTarget::resolve` records colour-only `ResolveImage2D` commands; the command stream is pinned
by `[rendertarget][msaa][gfx]`. **Revision 30** resolves depth as well:
`OpResolveImage2D` now covers depth/stencil (GL depth blit, D3D whole-subresource resolve,
Vulkan `VK_KHR_depth_stencil_resolve` when advertised), `RenderTarget::resolve` records the
single-sample depth resolve and `HdrChainDescription::sceneSamples` opts the scene target into
MSAA with `HdrChain::resolve` resolving before every post stage. This revision also lands
screen-space god rays (`GodRaysPass`, `god_rays.comp.hlsl`, `HdrChain::godRays()`), the grass
strand mask and terrain height binding, the clustering LOD simplifier, the 3D azimuth
atmosphere sky-view LUT and the `SurfaceMaterial` bake path. **Revision 31** re-opens §10.1 with
the rendering gaps that the current design studies of the material model, transparency,
shading-language habits, scene graph and screen-effect families recorded, together with the
emissive-radiance/bright-pass unit mismatch (planned only - no code moved), and records the
landed scene core in §10.2. **Revision 32** makes the render-pass load/store intent act:
`RenderPassOptions::storeColor`/`storeDepth` record `DontCare` stores, and the Vulkan backend
selects and caches a render-pass variant per attachment policy (a `Clear` maps to a `DONT_CARE`
load; pipelines stay keyed on the base pass) - the load/store half of the render-pass item that revision 34 closes. **Revision 33** closes the specular multiscatter item:
`Material::specularMultiscatterScale` (`1 + f0 (1/r - 1)`, `r` from `integrateBrdf` or
`EnvironmentLight::specularEnergy`) scales the direct and split-sum lobes, the shader twins live
in `pbr_shading.hlsl`, and the `[ibl]` white furnace returns the environment at `F0 = 1`,
roughness 1; §10.1 is renumbered after the closed row. **Revision 34** closes the render-pass metadata item: `RenderPassDescriptor` carries a
subpass list (`RenderPassSubpass`, colour indices plus a depth flag) and a dependency list
(`RenderPassDependency`), `OpCreatePipeline::subpass` picks the subpass a pipeline is built
for, and `OpNextSubpass` advances inside the pass. Vulkan builds one `VkRenderPass` per
policy signature (attachments, subpasses, dependencies) with `vkCmdNextSubpass` and a
default subpass chain; GL/GLES switch `glDrawBuffers`, D3D11/D3D12 switch
`OMSetRenderTargets`, over the shared `Kld::RenderPassPlan`. Lotte exposes it as
`RenderTarget::beginPass(..., subpasses)` and `RenderPassScope::nextSubpass`;
`[rendertarget][gfx]` pins the descriptor and the op. Input-attachment *sampling* (a
subpass reading an earlier subpass's attachment as a texture) stays out of reach of the
HLSL authoring path; the layered WBOIT emit, the row's original motivation, moves to the
WBOIT bandwidth row, because one pass over all layers needs 3 colour attachments per
layer and exceeds the guaranteed attachment count. **Revision 35** lands logarithmic cluster
depth slices: `ClusterGrid::slices` (`ClusterSliceDistribution::Linear` default and
`Logarithmic` with `nearPlane`/`farPlane`) plus `clusterSliceCoordinate`,
`clusterSliceViewDepth` and `clusterViewDepth` (`GFX/LteLightClusters.hpp`/`.cpp`, where
`clusterRangeFor` now maps Z through the slice coordinate), the WGSL compute twin
(`ClusterComputeSettings::logarithmicSlices`/`slicePlanes`, `clipDepthToSlice`), the forward
shader's `clusterSliceDepth` block and `clusterSliceCoordinate`, and the Sandbox grid. **Revision 36** closes that row: `FogSettings` gained `slices`/`nearPlane`/`farPlane` (recorded on `FroxelVolume`), `buildFroxelVolume` gives logarithmic slice `k` the thickness `n (f/n)^((k+1)/z) - n (f/n)^(k/z)` from `clusterSliceViewDepth`, `integrateFroxelVolume` maps distance through `z ln(d/n) / ln(f/n)` (coordinate 0 below the near plane), and the fog constants block (now 192 bytes) carries `sliceDepth` with both fog shaders following it; `[fog][gfx]` pins the thickness ladder and the march. **Revision 37** closes the light-unit row: `Material/LteLighting.hpp` gained `PhotometricUnit` with the nit convention, `coneSolidAngle`/`lumenToCandela`/`photometricIntensity`/`lightIntensity`, and `PunctualLight::unit` (default `Radiance`, so every existing light keeps its meaning); `GltfLight::photometricUnit` names what KHR_lights_punctual already delivers; `GFX/LteAutoExposure.*` gained `ev100Luminance` (`2^(EV100-3)`), `ev100ForLuminance`, `exposureForEv100`, `ev100HistogramRange` and `ExposureState::ev100`, and its default histogram range is now EV100 -4 .. 18; the probe packer reads `lightIntensity`. The Sandbox rig stays unitless with its hand-tuned exposure: the EV camera and the photometric boundary are a caller's opt-in. **Revision 38** closes the WBOIT bandwidth row: the depth weight is normalised over the camera's view-depth range (`WboitWeightRange`, `kWboitWeightFloorSpan`) and fed view-space depth (`WboitPass::setWeightRange`); a layer is one target - `RGBA16F` weighted colour with the revealage in `a`, `R16F` weight sum, and a third `R16F` depth moment only when layered - ten bytes per pixel for one layer instead of twenty-four; one `OpSetBlendState` (`(One, One)` colour, `(Zero, OneMinusSrcAlpha)` alpha) makes the emit one pass per layer, with `wboit_accumulate.frag` / `wboit_accumulate_layered.frag` replacing the accumulate/revealage pair; a one-pass-over-all-layers subpass layout stays blocked by GLES 3.2's four-attachment guarantee, because subpasses do not raise a framebuffer's attachment limit, and that limit is recorded in §5.6. **Revision 39** closes the hashed-alpha row: `hashedAlphaObjectSpace`/`objectSpaceNoise` (a two-scale lattice hash over `Euph::Util::Noise::cellRandom3D`, the shader twin `procObjectSpaceNoise`) hash the fragment's object-space position - carried to the fragment at location 6 by the five Lambert vertex stages - so the stipple is stable with no temporal history; `BlendState::alphaToCoverage` reaches `OpSetBlendState` and `resolveRenderState` turns it on for a masked material; the forward shader writes the cut-out coverage into the colour alpha alpha-to-coverage reads. **Revision 40** closes the stochastic-transparency probe row: `Material::stochasticCoverageMask`/`stochasticCoverage` is the coverage reference (a sample subset rotated per pixel, count `floor(alpha * samples + noise)`), `Shaders/coverage_probe.frag.hlsl` is the forward surface fragment that runs per sample under `SV_SampleIndex` and writes the mask through `SV_Coverage`, and KaldiGL reflects `spirvUsesSampleVariables` out of the SPIR-V to turn `GL_SAMPLE_SHADING` on while such a program is bound - desktop GL needs that state, GLES 3.2 derives per-sample execution from the builtins, and Vulkan already enabled `sampleRateShading` with the rest of the supported core features. **Revision 42** closes the moment-based OIT row: `Material/LteTransparency.hpp` gained the absorbance-moment reference (`MomentTransmittanceBuffer`, `momentDepth`, `accumulateMomentTransmittance`, `reconstructMomentTransmittance` via the two-atom moment match, `momentFragmentContribution`, `resolveMomentTransmittance`), `WboitPass` gained `WboitTier::Moment` with `setMomentPipelines`, a moment target and the two additive geometry passes (`moment_emit.frag` / `moment_composite.frag`), the `moment.resolve` module and the renormalising composite, and `HdrChainDescription::wboitTier` selects it. **Revision 45** closes the multi-bounce-AO/SH-irradiance row: `Material::multiBounceAO` (the Jimenez cubic, HLSL twin in `pbr_shading.hlsl`) replaces the scalar AO in `lambert.frag`'s ambient combine; `Material/LteSphericalHarmonics.hpp` introduces `ShIrradiance`, `shBasis` and `kShIrradianceProjection`, `IrradianceProbeGrid` stores a band per probe (interpolated through the new `trilinearCell`), `updateProbeGrid`/`probe_update.comp` project the lights onto it, `lambert.frag` evaluates it along the shading normal, and the GPU probe buffer is `ShProbeFloat4s` `float4`s per probe (`ProbeUpdatePass::probeBufferBytes`, `ForwardPassProbeLimit * ShProbeFloat4s` bytes of fallback). **Revision 46** closes the detail-normal/skinned-decal row: `DetailNormalBlend` and `blendDetailNormal` (`LteShading.hpp`, HLSL twin), `TextureSlot::DetailNormal` sharing the detail unit 30 (`SurfaceUnits` flag bit 2 + `detail.w`, `.lss` `detailNormal`), `DecalSkin`/`decalSkinAt` and the barycentric clip, `DecalMeshPass::createSkinned` with the four `decal_mesh_skinned_*` modules and the palette `record` overloads. **Revision 47** closes the exposure-readback/filmic-curve row: `ToneMap::Uchimura` with the `uchimura` CPU twin and `tonemapUchimura` in `grading.comp.hlsl`, and the Sandbox as the readback consumer (`bAutoExposure` -> `HdrChainDescription::autoExposure`, `recordExposureReadback` after the resolve, `decodeExposureReadback` into `GltfSceneView::exposureState()`, the HUD `hud_exposure` line). **Revision 48** closes the scene-producers row: `ScenePager`/`ScenePagePolicy`/`ScenePageResidency` residency and eviction, `SceneTerrainNode::recordMaterial` (recipe + elevation field over `TerrainMaterialPass`), `SceneParticleNode` pass binding, `Gfx::VolumePass` with `volumeSegment`/`integrateVolume` and `volume.comp` plus `SceneVolumeNode::volumeSettings`/`recordVolume`, `SceneManipulatorConstraints`/`SceneManipulatorHistory` with the `SceneTransform::setLocalMatrix` decomposition, `SceneAnimation` priority/weight/additive blending, `ForwardPass::createInstancedMorphed` over `lambert_instanced_morph.vert`, and `MorphTargetSet::previousWeights`/`motionDelta` with `Gfx::MorphPreviousWeights`. **Revision 49** closes the last §10.1 row (emissive radiance versus the bright-pass threshold): the emissive unit contract (`Material::EmissiveReferenceNits` = 100 nits, `MinEmitterNits`, `emissiveRadiance`, `isEmitter`; `lambert.frag` and `wboit_common.hlsl` apply the 100-nit factor) and the exposure-relative bright pass (`bloomPrefilter(hdr, settings, exposure)`, `BloomPyramid::build(..., exposure)`, `BloomPass::record(scene, exposure, exposureImage)` with the 1x1 exposure image at slot 1 and `HdrChain::resolve` handing it `grade.exposure` + the auto-exposure state). **Revision 50** lands the 2D radiance-cascade tier: `GFX/LteRadianceCascades.hpp/.cpp` (the radiance interval algebra, the cascade ladder and its texel budget, a flatland CPU reference that traces cascade 0 once and derives the rest by the shift, the merged and diffuse read-outs, and `RadianceCascadePass`) with `Shaders/radiance_cascade.comp.hlsl` (`[gi][cascades]`). **Revision 44** closes the refraction-mode row: `RefractionMode` (`ScreenSpace` / `Cubemap`) and `RefractionType` (`Solid` / `Thin`) on `MaterialDescription` with `MaterialFeature::RefractionCubemap`/`RefractionThin`, `refractionOffsetLength` and `refractionAbsorptionLength` in `Material/LteMaterialSurface.hpp`, the `.lss` directives `refractionMode`/`refractionType`, the environment-only refraction tier in `lambert.frag`, and the transmission pass reading the shell flag off `volumeData.a` and marching `transmissionData.b` with no 0.05 floor. **Revision 43** closes the specular-occlusion row: `Material::specularOcclusion` (Lagarde's factor) and `Material::horizonFade` (Russell's `saturate(1 + R.N)^2`) live in `Material/LteLighting.hpp` with their HLSL twins in `pbr_shading.hlsl`; `shadeEnvironment` takes an optional `ambientOcclusion` (default 1, so every earlier result is unchanged); `lambert.frag` folds the horizon fade into the indirect specular against the geometric normal and writes the roughness into `normal.a` and the specular share of the indirect term into `ambient.a` (both alphas were free); `ssao.comp` splits the ambient attachment and scales the reflection by `specularOcclusion(N.V, ao, roughness)` - no format change.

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
| `Lib/Lotte/Material/LteMaterialModel.hpp` | One `MaterialDescription` with glTF's metallic-roughness inputs (`baseColourFactor`, `metallicFactor`, `roughnessFactor`, `emissiveFactor`, `emissiveStrength`, `normalScale`, `occlusionStrength`), the alpha mode and cutoff, double-sidedness, `unlit`, a render queue, and a fully resolved `RenderState` (blend, depth, stencil, cull, polygon offset). A PBR shader's inputs are **already parsed**; nothing has to be re-derived from an asset. |
| `Material/LteSurfaceScript.hpp` | A text dialect producing the same description, including a render queue and a bias, so a forward or deferred pipeline reads one queue model, not two. |
| `GFX/LteMeshData.hpp`, `GFX/LteMeshUpload.hpp` | Vertices, indices, submeshes and `Kld::VertexDescriptor`s; upload records buffer creations and yields `MeshDrawRange`s. |
| `GFX/LteSkinPalette.hpp` | A joint palette as a matrix or a dual quaternion, each in an SSBO or the `RGBA32F` texel form: four vertex permutations per skinned stage read it (`lambert_skinned[_dq][_tex].vert`, `shadow_skinned[_dq][_tex].vert`, and the morph pair), gathered by `skin_common.hlsl`. |
| `GFX/LteLightClusters.hpp` | Light-to-cell assignment: a CPU reference pass **and** a compute shader compiled offline, with capacity and drop accounting. A clustered forward or deferred renderer consumes the same grid. |
| `GFX/LteOcclusion.hpp` | A conservative depth pyramid over a previous depth image with the polarity rule for reverse-Z, plus the gate seam a renderer culls through. `GFX/LteOccluderPass.*` (`OccluderDepthPass`) fills it from a low-poly occluder stream; SSAO, SSR and a depth-aware upsampler want exactly this input. |
| `GFX/LteFrameGraph.hpp` | Passes, reads/writes, producer binding, hazard reporting, cycle refusal. A post-processing chain is a graph; this is the scheduler that proves it. |
| `GFX/LtePostChain.hpp` | The tier-2 chain, as passes: an `RGBA16F` scene target plus an `RGBA8U` display intermediate, the bloom mip chain (energy-conserving by construction, with a CPU reference), the tonemap + CLUT composite it reuses from `LteColorGrading`, and full three-pass SMAA 1x over the embedded AreaTex/SearchTex LUTs. `HdrChain::buildPlan` hands the four passes to `LinearFrameGraph`, so the post chain is a plan rather than a sequence of calls. |
| `GFX/LteShadowMap.hpp` | The directional shadow map: the light camera, the world-to-shadow projection, the bilinear-weighted PCF reference and the depth-only pass - plus `applyTo(FrameUniforms&)`/`applyTo(FrameUniforms&, cascade)`, which are the halves the forward fragment shader reads. The sandbox renders three cascade maps and one perspective spot map. |
| `GFX/LteShadowCascades.hpp` | Cascades as a seam (§5.3): the practical split scheme, the per-slice frustum corners, the light box with fixed-grid texel snapping, radius quantisation and split-band selection/blending, plus `LteShadowStability.hpp` for camera-motion metrics. |
| `GFX/LteScreenSpace.hpp` | The screen-space seams (§5.4, §5.7): the `DepthNormalSource` contract, the SSAO depth-difference reference, the thin-lens circle of confusion, screen-space motion vectors, the Halton TAA jitter and the grain hash. |
| `GFX/LteInstancing.hpp` | The geometry seams (§5.8): the per-instance record in its `RGBA32F` texel form, screen-space error and LOD selection, and the floating origin a large world renders relative to. |
| `Material/LteMaterialSurface.hpp` | The core material surface reference (§5.2): `shadeMaterial`, `MaterialSurfaceSample`, `MaterialTextureSamples`, clearcoat/sheen/transmission/volume/iridescence/specular/anisotropy lobes, thin-film tint and Beer-Lambert transmittance; `Material/LteTransmission.hpp` holds the bounded screen-space refraction reference. |
| `Material/LteLighting.hpp` | The lighting seams (§5.2, §5.5, §5.9): punctual lights with a range window and a spot cone, a rectangle light's solid angle and representative-point radiance, the split-sum BRDF fit, and the `EnvironmentLight`/`IrradianceField` contracts with their constant implementations. |
| `Material/LteLtc.hpp` / `.cpp` | The area-light LTC table and polygon integral: `LtcTable` (offline 64 x 64 Heitz GGX data), `LtcMatrix`, `ltcTableTexels`, `LtcDetail::evaluateQuad`, `areaLightLtcSpecular`, `shadeAreaLtc`, twin of `ltc_quad.hlsl`. |
| `Material/LteTransparency.hpp` | The transparency seams (§5.6): the back-to-front queue, hashed alpha with coverage equal to alpha (screen-space and object-space), and the weight-blended OIT accumulate/resolve pair. |
| `GFX/LteClipSpaceConventions.hpp` | Projection builders for y-up `[0,1]` depth, adapted per backend, the front-face declaration and the top-left pixel rectangle. A camera is a small class on top, not new portability work. |
| `Lib/Kaldi/KaldiOperation.hpp` | `OpBeginRenderPass`/`OpEndRenderPass` with colour and depth-stencil attachments, load/store ops, `FramebufferAttachmentRole`, blend/compare/stencil ops, cull and polygon modes, and `OpBufferBarrier`/`OpImageBarrier` with stage/access masks. The pass and barrier vocabulary a renderer needs **exists at the HAL**. |
| `Kld::TextureFormat` (= `Euph::Media::Image::Format`) | `RGBA16F`/`RGBA32F` (HDR targets), `DEPTH_COMPONENT24/32F`, `DEPTH24_STENCIL8`, `STENCIL_INDEX8`. HDR and stencil techniques are expressible today, not blocked on a format. |
| `Lib/KaldiGLCommon/GlContext.hpp`, `GlSpirvShader.hpp` | The ES target is a **3.2** context: `defaultContextConfig()` and the config defaults both say 3/2, `EglContext` passes the `MAJOR`/`MINOR` pair (only the pre-`KHR_create_context` fallback can say just "3.x"), and `defaultGlslOptions()` hands the ES dialect `#version 320 es`. So ESSL 3.20 is the floor for the ES backend, not 3.10: image atomics, the sample variables and the tessellation stages are core there rather than `#extension`-gated, which is what several families in §5 rely on. |
| `ShaderGen` + `docs/graphics/SHADER_PROVENANCE.md` | An offline compiler step and a measured matrix of what each producer emits for Vulkan 1.0, GL 4.5, GLES 3.2, D3D11 SM 5.0 and D3D12. Every "is this shader feature available?" question has a recorded answer. |
| `Lib/Euphemy/Util/EuphNoise.hpp` | Structured noise patterns and fBm on the CPU - the reference an FFT ocean or a cloud texture is compared against. |
| `Lib/Elvavena/Util/Math/ElvBounds.hpp`, `ElvFrustum.hpp` | AABB/sphere volumes, the Gribb-Hartmann frustum and an ADL `classify` extension point the culler uses without knowing the world representation. |
| `Lib/Elvavena/Util/Math/ElvRay.hpp` | `Ray`, `RayHit`, `intersects`/`intersect` against the bounds primitives - the seam 3D picking (§5.8) and the Sandbox picker sit on. |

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
| `emissiveFactor` × `emissiveStrength` | emission in reference whites of 100 nits (`Material::EmissiveReferenceNits`, `emissiveRadiance`, `isEmitter`; `MinEmitterNits` is the emitter floor) | added after lighting, before fog and tonemap; the shaders multiply the authored product by 100 nits, so an authored white `1.0` is a 100-nit emitter. The bright-pass threshold is in exposed units (`BloomSettings::threshold`, `bloomPrefilter(..., exposure)`), so the effective scene-radiance threshold is `threshold / exposure` and stopping down stops a glow (§5.7, `[material][emissive]`, `[bloom][exposure]`) |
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
- **Detail-normal blending** - *RNM or UDN, on the detail layer's one sampled unit.*
  `DetailNormalBlend` (`Udn` = `normalize(base.xy + detail.xy, base.z * detail.z)`,
  `Reoriented` = reoriented normal mapping, Barré-Brisebois & Hill 2012) and
  `blendDetailNormal(base, detail, blend, strength)` live in `Material/LteShading.hpp` beside
  `shadingNormal`, whose `SurfaceInputs::normalSample` the blended result feeds; the HLSL twin is
  in `pbr_shading.hlsl` and `lambert.frag` blends the detail sample into the base one before the
  TBN. Strength flattens the detail towards `(0, 0, 1)`, so `0` returns the base normal and both
  blends are exact identities for a flat detail (`[shading][normal]`). The map is
  `TextureSlot::DetailNormal` (`detailNormal` in `.lss`, `DetailSettings::normalStrength` /
  `normalBlend`); the blend mode is bit 2 of `MaterialSurfaceUniforms::surface.z` and the strength
  is `detail.w`. **It shares the detail layer's sampled unit 30** - the 32-unit fragment table is
  full (`TEXTURE_SLOTS.md` §1) - so a material's detail layer is a colour multiplier *or* a normal
  map: when `detail.w > 0` the pass binds the detail normal there (a flat-normal fallback when
  unbound) and the multiplier branch is inert.
- **Skinned decals** - *Clipped to a skinned mesh, and following its pose.* `DecalSurfaceTriangle`
  carries the source corners' `DecalSkin` (`JOINTS_0`/`WEIGHTS_0` as the mesh pipeline stores
  them); `clipDecalToSurface` clips a polygon vertex that carries its barycentric in the source
  triangle, and `decalSkinAt` blends the corners' skinning at that point into the four strongest
  influences (`DecalTriangle::skin`). `DecalMeshPass::createSkinned` adds the skinned pipeline
  pair - `decal_mesh_skinned[_tex|_dq|_dq_tex].vert` + `decal_mesh.frag`, the same four palette
  permutations and the same `skin_common.hlsl` `skinMatrix` the forward pass uses - and its
  `record` overloads take an `UploadedSkinPalette`/`UploadedSkinPaletteTexture`; a vertex with no
  influence (a decal on a static surface) is left in place. The clipped vertex is 28 bytes:
  position, uv, ubyte4 joints and unorm8x4 weights (`[decals][clip]`, `[decals][mesh][skin]`).
- **Texture sampling and texture quality** - *Rendered.* Scene textures upload through the
  decode-target path with a backend-generated full mip chain (`TextureUploadOptions` requests up
  to 16 levels; `GpuAssetStreamer` clamps to the decoded dimensions; Kaldi GL and Vulkan both
  generate the chain). The forward pass now selects samplers **per binding**: the model's
  `Material::samplerFor` order (binding sampler -> material override -> `defaultSampler`) is
  resolved by `ForwardPass::materialSamplerDescriptions` into the 16 sampler binding slots the
  shader declares (D3D11/12's per-stage cap): slot 0 shadow, slot 6 environment/IBL/portal, and
  14 material channels. Core maps own channels 1..5; extension companion textures share a
  feature-family channel (first bound slot chooses it): clearcoat (7), sheen (8),
  transmission/thickness (9), iridescence (10), anisotropy/multiscatter (11),
  specular/specularColour (12); detail (13), macro (14) and height (15) are separate.
  `ResourceFactory::createSampler(SamplerDescription)` creates the cached samplers and
  `[forwardpass][sampler]` pins the mapping and bindings. `[Graphics] uTextureSize` caps the
  decoded extent (512/1024/2048) before upload and raises the scene CPU/GPU budgets for the 2K
  tier. This removes the shimmer/aliasing of the former single-level bilinear path without adding
  any post-process grain or dither.
- **Bump mapping** - *Ready, free*. A height field differentiated in the fragment shader is the
  same TBN with a different source; there is no reason to ship it separately, and the uniform
  "bump" is a normal map that a tool generated.
- **Parallax mapping and silhouette POM (SPOM)** - *SPOM extras landed.* The description carries
  both inputs (`TextureSlot::HeightMap` and `heightScale`) plus the SPOM switches/curvature;
  `Material::parallaxOffset` is the single-step reference and `ParallaxSettings` /
  `parallaxOcclusion` (`Material/LteMaterialSurface.hpp`) the bounded-march reference with
  silhouette clipping, curved-horizon clipping, light-side self-shadowing and a marched
  tangent-space depth answer. `MaterialSurfaceUniforms::parallax`/`curvature` carry the switches,
  step bound, self-shadow strength and per-axis curvature, and `lambert.frag.hlsl` runs the
  same bounded march over the height map (slot 5), discards clipped fragments, attenuates direct
  visibility by the self-shadow factor, and writes the marched hit depth through `SV_Depth`.
  **Revision 27** closes the SPOM extras item from §10.1.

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
   the forward shader's punctual loop (`[material][lighting][punctual]`). Lights carry a unit: `PhotometricUnit` (`Radiance`, `Lux`, `Candela`, `Lumen`, `Nit`) with `coneSolidAngle`, `lumenToCandela`, `photometricIntensity` and `lightIntensity` convert **once**, where the value enters the renderer - one renderer radiance unit is one nit, so lux, candela and nit are 1:1 and only lumen divides by the emitter's solid angle (`4*pi` for a point, the outer cone for a spot). `PunctualLight::unit` (default `Radiance`, unchanged) and `GltfLight::photometricUnit` (`Lux` directional, `Candela` punctual) name what a number is in; `incidentLight`, `shadePunctual` and `packProbeLight` read `lightIntensity` (`[lighting][punctual]`, `[lighting][gltf]`).
5. **Area lights (LTC)** - tier 4; *LTC specular rendered with the offline 64 x 64 Heitz GGX table.* `AreaLight`, `rectangleSolidAngle` (the exact solid angle of a
   rectangle), `areaLightRadiance` (diffuse) and `areaLightSpecular` (the representative-point
   comparison) remain in `LteLighting.hpp`; `Material/LteLtc.hpp`/`.cpp` adds the real LTC seam:
   `LtcMatrix` (`matrix` is the normalised inverse transform, `magnitude` is the `(F0, grazing)`
   pair), `LtcTable` (64 x 64, x = perceptual roughness, y = `sqrt(1 - N·V)`), `ltcTableTexels`,
   `areaLightLtcSpecular`, `areaLightLtc` and `shadeAreaLtc`. The table is offline data decoded
   from `LteLtcTableData.inc` (the Heitz et al. 2016 fit, binary16 precision); `ltc_quad.hlsl`
   evaluates the transformed polygon, clips it to the transformed upper hemisphere and integrates
   the clamped-cosine edge polynomial (`[material][lighting][ltc][area]`). The forward shader
   consumes up to eight rectangular lights from `PunctualLightBlock` through that path, and
   `ForwardPass` binds the table as the `StructuredBuffer<float4>` at storage slot 3 of set 3
   (`[lighting][area][ltc][shader]`), because the fragment stage already uses all 32 sampler
   slots. The table is an isotropic GGX fit; anisotropic materials still use that isotropic lobe
   for area lights while their directional and punctual lobes stay anisotropic. The diffuse half
   remains the representative-point solid-angle factor, area lights have no shadow/SSAO
   attenuation, emitters are two-sided (the unsigned polygon integral), and the table is a
   64 x 64 binary16 approximation with a fitted Fresnel term. The table is *data*, generated
   offline like the shader modules, so it can be replaced without changing the block or callers.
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
   and `CubemapEnvironment` in `shadeEnvironment`. `Gfx::IblPrefilterPass` is the GPU twin:
   `ibl.irradiance`/`ibl.prefilter`/`ibl.brdf` write six-layer `RGBA16F` `StorageTextureArray`s
   and a 2D `StorageTarget` BRDF LUT; the forward shader samples the arrays as `Texture2DArray`
   with the shared `ibl_common.hlsl` face mapping, and the Sandbox records the pass from the
   skybox cube at load (`[ibl][prefilter]`, `[forwardpass]`). `lambert.frag` retains the sky-cube
   high-mip approximation for callers that only supply slot 10.

   **Multiple-scattering compensation** (landed): the single-scatter GGX lobe loses energy at high
   roughness (`r = integrateBrdf(...).x + .y` is about 0.45 at `F0 = 1`, roughness 1), so the
   specular term is scaled by `1 + f0 (1/r - 1)` - `Material::specularMultiscatterScale`
   (`LteShading.hpp`) with `r` from `specularDirectionalAlbedo` or `EnvironmentLight::specularEnergy`
   (the LUT-backed `CubemapEnvironment` override returns the table's `scale + bias`), and the shader
   twins in `pbr_shading.hlsl` (`integrateBrdf`, `specularMultiscatterScale`) apply the same factor
   in `shadeDirectionalPbr`, the forward IBL, directional and punctual lobes. Pinned by
   `[shading][ggx]` (`r * scale == 1` at `F0 = 1` for every roughness) and by the `[ibl]` white
   furnace at `F0 = 1`, roughness 1.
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
  `ShadowPass` records a static caster (`shadow.vert.hlsl`), a hard-skinned caster
  (`shadow_skinned.vert.hlsl`, palette at slot 0 of set 3) and an instanced caster
  (`ShadowPass::createInstanced`, `shadow_instanced.vert.hlsl`, one `InstanceRecord` per
  `SV_InstanceID` at slot 1 of set 3 through the shared `instance_common.hlsl`). What is **not**
  here: cascades (§ below); the skinned and instanced shadow modules are pinned by
  `[shadow][skinned]` and `[shadow][instanced]`.
- **Cascaded shadow maps** - *Rendered.* Three splits driven by the camera's frustum, selected by
  view distance, with per-cascade texel-snapped light cameras and one shared depth atlas.
  The three CPU pieces are `GFX/LteShadowCascades`: `cascadeSplits` (the practical scheme,
  blending uniform and logarithmic with one lambda), `cascadeCorners` (the slice's eight
  world-space corners) and `computeCascades` (one box, one light camera and one texel-snapped
  centre per split); `CascadeShadowAtlas` creates the 3x1 target, `cascadeShadowAtlasTile` and
  `ShadowPass::record(..., PixelRect, ...)` fill its tiles, and `FrameUniforms::shadowAtlas`
  remaps the shader lookup. `[cascades]` pins the split endpoints, the coverage and the snapping;
  `[shadow][atlas][cascades]` pins the atlas grid and tiles.
- **Point and spot shadows** - *Four-slot arrays rendered.* A spot light uses one perspective
  `SpotShadowMap` and the same depth-only `ShadowPass`; `SpotShadowArray` configures up to four
  spot maps sharing a 2x2 atlas (`SpotShadowAtlasColumns`/`Rows`, `spotShadowAtlasTile`) and
  fills `FrameUniforms::spotShadowArrayParameters`/`spotShadowViewProjections`.
  `PointShadowMap` builds six 90-degree face cameras and `PointShadowArray` configures up to four
  point lights in one 6x4 multi-light atlas (`PointShadowArrayColumns`/`Rows`,
  `pointShadowArrayAtlasTile`), with `FrameUniforms::pointShadowArrayParameters`/
  `pointShadowViewProjections`. The shader loops the four slots, picks the point face by the
  largest component of `world - lightPosition`, and samples spot slot 9 / point slot 11. Packing
  all faces and slots into those two atlas bindings keeps the forward fragment shader inside the
  32-sampler ceiling a GL fragment stage enforces (`ForwardPassSampledTextureSlotCount` is 32;
  separate per-light bindings would push it past 32). `ShadowQualityTier`, `shadowTierSettings`
  and `applyShadowTier` provide 512/2x2, 1024/3x3 and 2048/5x5 resolution/bias/PCF presets,
  written to `FrameUniforms::shadowQuality`; `shadow_visibility.hlsl` runs the selected grid for
  cascades and keeps the weighted 2x2 path for `Low`. `ShadowFilterMode` (`Pcf`/`Pcss`/`Vsm`)
  selects either the grid, the PCSS blocker-search/variable-penumbra spiral, or the 3x3 VSM
  moment estimate, with `FrameUniforms::shadowFilterParameters` carrying the same settings as
  `PcssSettings`/`VsmSettings`. `shadowFrustumIntersectsBounds`,
  `spotShadowIntersectsBounds` and `cullPointShadowFaces` skip shadow tiles/faces whose light
  volume contains no caster. Sandbox `[Graphics] uShadowQuality`/`uShadowFilter` and the
  `headless/shadow_quality_*`/`shadow_filter_*` scripts provide the capture matrix for the
  presets and filters. The PCF grid branches rotate their tap lattice with a screen-space
  interleaved-gradient dither (`pcfRotatedOffset`) to break texel stair-steps; Sandbox defaults
  to `Medium` (1024/3x3) so Sponza's three cascades are not undersampled, and uses a finer
  `radiusQuantum` (0.05) so the light box scale does not jump while the camera moves.
- **Stencil shadow volumes** - *Deferred, kept for the era table (§6)*. `DEPTH24_STENCIL8`
  exists and `glStencilOpSeparate`-style face ops are in the HAL, so shadow volumes are
  implementable; they lose to shadow maps on fill rate once a scene has more than a couple of
  casters, and they need watertight geometry. If they ever ship, it will be because a scene
  wants a hard, alias-free silhouette, not because they are cheap.
- **Percentage-closer soft shadows, variance shadow maps** - *CPU references placed; shader tiers
  deferred.* Both are extra taps and extra targets over the same geometry; they are a
  resolution/bias discussion, not a new pass, and they wait until tier 1's shadow map exists to
  be measured against. `visibilityPcss`/`visibilityVsm` are the CPU references, and the
  `ShadowQualityTier` presets cover the resolution/bias/PCF-grid tiers: `Low`/`Medium`/`High`
  select 2x2/3x3/5x5 grids and matching bias defaults.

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

- **SSAO family** - *Rendered with MRT normals, with the HBAO/SAO/GTAO variants in the shader
  as well (`SsaoSettings::variant`).*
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
  (`GFX/LteScreenSpace.hpp`) are the CPU references, and `ssao.comp.hlsl` runs the selected one:
  `SsaoPass` uploads `variantInfo` (variant index, `SsaoDetail::horizonEstimate`'s direction/ring
  counts: HBAO 8x2, SAO 6x3, GTAO 6x4) and the shader branches to the spiral or to the horizon
  estimate over the same world-space neighbour test (`[screenspace][ssao][lotte]` pins the block).
  The Sandbox selects it with `uSsaoVariant` (0-3).
- **Specular occlusion and the horizon fade** - *Indirect reflections are occluded like the
  ambient term, not more.* `Material::specularOcclusion` (Lagarde's
  `saturate(pow(N.V + ao, exp2(-16 r - 1)) - 1 + ao)`, "Moving Frostbite to PBR" §5.6.2) and
  `Material::horizonFade` (Russell's `saturate(1 + dot(R, N))^2` against the *geometric* normal,
  "Horizon Occlusion for Normal Mapped Reflections" 2015) are the reference, with HLSL twins in
  `pbr_shading.hlsl`; `shadeEnvironment` takes an optional `ambientOcclusion` (default `1`, which
  leaves every earlier white-furnace result unchanged). `lambert.frag` folds the horizon fade into
  the indirect specular against the *geometric* normal - a normal map that bends the shading
  normal more than 45 degrees puts the reflection below the horizon the geometry presents - and
  records the roughness in `normal.a` and the specular share of the indirect term in `ambient.a`
  (neither alpha was used). `ssao.comp` then splits the ambient attachment: the diffuse part
  takes the AO and the reflection takes `specularOcclusion(N.V, ao, roughness)`, with `N.V` from
  the reconstructed view ray and the G-buffer normal. No format change; at `ao == 1` the
  composite is identical to before (`[shading][occlusion]`).
- **Multi-bounce AO** - *The occlusion map's scalar AO is a coloured factor now.*
  `Material::multiBounceAO(occlusion, albedo)` (`Material/LteLighting.hpp`, HLSL twin in
  `pbr_shading.hlsl`) is Jimenez et al. 2016's cubic `((a ao + b) ao + c) ao` with
  `a = 2.0404 albedo - 0.3324`, `b = -4.7951 albedo + 0.6417`, `c = 2.7552 albedo + 0.6903`,
  normalised by its `ao == 1` value so a material without an occlusion map multiplies the ambient
  term by exactly 1. `lambert.frag` combines the occlusion sample with it instead of with the raw
  AO: a white cavity at `ao = 0.2` keeps 0.54 (the light its own walls bounce back), a black one
  0.16, and a red wall's crevice picks up the red bounce per channel. The screen-space composite
  (`ssao.comp`) keeps the scalar AO on the diffuse part - it has no albedo channel to colour the
  lift with (`[shading][occlusion]`).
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

**The refraction tiers.** The tier is a per-material choice (`RefractionMode`,
`RefractionType` in `Material/LteMaterialModel.hpp`, roadmap's refraction-mode row closed in
revision 44). `RefractionMode::ScreenSpace` (default) takes the transmitted radiance from the
bounded march above; `RefractionMode::Cubemap` samples the environment cube along the refracted
direction at the roughness mip, inside `lambert.frag`, and zeroes the transmission record so the
pass hands the pixel back - the cheap tier for an object viewer, which refracts no scene
geometry and needs no pass. `RefractionType` says what `thickness` means: `Solid` (default) is a
volume boundary whose `thickness` the march steps and Beer-Lambert absorbs over; `Thin` is a
shell - no offset (the transmitted radiance is the background at the entry pixel) and `thickness`
is a micro thickness the absorption alone uses. `thickness == 0` is glTF's thin-walled surface in
both: no offset, no absorption. `Material::refractionOffsetLength`/`refractionAbsorptionLength`
(`LteMaterialSurface.hpp`) are the CPU rules; the record carries the offset length in
`transmissionData.b` and negates `volumeData.a` for a shell, so the pass can tell `Thin` from
`Solid` while still absorbing over the micro thickness (`[transmission][materials]`).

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

- **Radiance cascades** - *2D tier landed (tier 6); 3D/probes still planned.* The consumer
  contract is placed (§10) as `IrradianceField`, so a cascade implementation has a caller
  to satisfy before it has a pass. `GFX/LteRadianceCascades.hpp/.cpp` is the **2D flatland**
  tier the plan asked for first: `RadianceInterval` (`radiance` + `transmittance`) with
  `mergeRadianceIntervals`/`extendRadianceInterval`, `RadianceCascadeSettings` and
  `radianceCascadeLadder` (`dp_i = dp_0 * 2^i`, `Q_i = Q_0 * growth^i`, doubling spans
  tiling `[0, +inf)`, probes quartering per level) with `radianceCascadeBudget` reporting the
  paper's `< 2 M_0` bound, `FlatlandRadianceField` + `traceRadianceInterval` (emission in
  front of each cell's opacity, early out at zero transmittance), `buildRadianceCascadeChain`
  (level 0 traced once, every higher level derived by the paper's shift and bilinear
  resample), `sampleRadianceCascade`/`mergeRadianceCascades`/`diffuseRadiance` for the
  read-out, and `RadianceCascadePass` over `radiance_cascade.comp` (one dispatch per
  cascade; mode 0 trace, mode 1 shift-merge). `[gi][cascades]` pins the algebra, the ladder,
  the memory bound (growth 2 inside, Radiant 2D's 4x flagged outside), a closed-form
  uniform-field chain, the opaque-wall cut and the recorded dispatches. Still open: the 3D
  probe cascade form, a screen-space producer (a depth/emissive buffer instead of the
  flatland field), the specular cone read-out and the frame-cost baseline.
  The idea is a hierarchy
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
  `IrradianceField` contract. A probe holds its irradiance as L2 spherical harmonics
  (`Material::ShIrradiance`, `Material/LteSphericalHarmonics.hpp`: nine coefficients, the
  real-SH normalisation folded in so `coefficients[0]` is the mean), so `irradiance(position,
  normal)` answers a *direction* - the bent shading normal of a normal-mapped surface reads
  the matching band. `setProbe(index, irradiance)` is the direction-independent L0 case and
  returns that number exactly. `trilinearCell` is the one trilinear form (`sampleTrilinearGrid`
  and the grid both use it), samples clamp to the bounds, and an empty/invalid grid returns
  its configured fallback; `[gi][probes]` pins interpolation, clamping, fallback and the
  directional answer. `ProbeUpdatePass` (`GFX/LteProbeUpdate.hpp`,
  `probe_update.comp`) fills the grid on the GPU into a `float4`-per-probe storage buffer, and
  the forward shader reads that buffer at storage-buffer slot 5 (`ForwardPass::setProbeBuffer`):
  `sampleProbeIrradiance` in `lambert.frag.hlsl` mirrors `Material::sampleTrilinearGrid` and
  replaces the diffuse ambient term when `FrameUniforms::probeBoundsMin.w`/`probeCounts.x` are
  set, with the constant `ambient` (or the sky cube) as the fallback. Sandbox `bProbes` +
  `gpu-probes.json` exercise it. **Revision 26** extends the update to multi-light and
  multi-bounce quality: `ProbeUpdateSettings::lights` reuses `Material::PunctualLight` and
  `Material::incidentLight`, `bounces`/`bounceAlbedo` run a bounded six-neighbour Jacobi diffuse
  ping-pong (`probe_update.comp.hlsl`, two buffers, direct plus `bounces` dispatches), and
  `ProbeBudget` caps probes and bounces so the GPU pass stays inside the forward pass's
  1024-probe storage budget; Sandbox exposes `[Graphics] uProbeBounces`.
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
- **Hashed alpha testing** - *Hashed forward path, an object-space stipple that needs no history,
  and alpha-to-coverage.* `hashedAlpha` and `interleavedGradientNoise` are the screen-space
  reference, with coverage equal to alpha; the forward shader opts into it behind `[Graphics]
  bHashedAlpha`, and `TaaPass` (`GFX/LteTaa.hpp/.cpp`, `Shaders/taa.comp.hlsl`) provides the
  pre-bloom history/jitter resolve with a 3x3 neighbourhood clamp. Because that hash is keyed on
  the pixel and the frame it is stable only under TAA, so `hashedAlphaObjectSpace` /
  `objectSpaceNoise` (`Material/LteTransparency.hpp`, the shader twin `procObjectSpaceNoise` in
  `procedural_noise.hlsl`) give the alternative: a two-scale lattice hash
  (`Euph::Util::Noise::cellRandom3D`, the fine cell at `cellSize` and a coarse one
  `kHashedAlphaCoarseRatio` times larger, summed modulo one) over the fragment's **object-space**
  position. Nothing in it reads the screen or the frame, so a static object's stipple is stable
  with no history and a moving one carries it along; `alphaTestParameters.z` picks it (`w` is the
  cell size) and the Sandbox picks it whenever TAA is off. The MSAA alternative is wired too:
  `BlendState::alphaToCoverage` reaches `OpSetBlendState::alphaToCoverage` through
  `RenderStateCache`, `resolveRenderState` turns it on for a masked material, and the forward
  shader writes the cut-out coverage into the colour target's alpha the hardware reads. Grass and
  shell keep the screen-space hash (their vertex stages carry no object-space position). Stochastic coverage is the other answer to the same problem and now has a probe: `stochasticCoverageMask` claims a subset of the target's samples (count `floor(alpha * samples + noise)`, subset rotated per pixel) so a multisampled resolve averages the surface in proportion to its alpha, and `coverage_probe.frag` is the forward surface fragment that writes that mask through `SV_Coverage` under `SV_SampleIndex`. The
  weighted-blended OIT pass and its layered variant are rendered below (`[transparency]`,
  `[transparency][taa]`, `[transparency][msaa]`, `[transparency][taa][shader]`).
- **Weighted blended OIT** - *Rendered: emit stage and resolve in the tree; the default answer.*
  `WeightedBlendedBuffer` with its `accumulateWeightedBlended`/`resolveWeightedBlended` pair is
  the reference the pass transcribes, asserted order-independent; `weightedBlendedWeight` is the
  named depth-shaped weight both the CPU reference and the shaders own, normalised over the
  camera's view-depth range (`WboitWeightRange`: `t = (depth - near) / (far - near)`, the curve
  `scale / (eps + (kWboitWeightFloorSpan * t)^3)` so the floor lands on the far plane) and fed
  **view-space depth** - `dot(cameraPosition - worldPosition, forward)`, uploaded by
  `WboitPass::setWeightRange` - instead of the Euclidean camera distance. The un-normalised
  curve reached its floor about ten world units out, so in any larger scene every fragment past
  ten units weighed the same and the blend went depth-blind. One target per layer, ten bytes per
  pixel for a single one: attachment 0 `RGBA16F` accumulates premultiplied `colour * alpha *
  weight` in `rgb` and the revealage product in `a`, attachment 1 `R16F` accumulates the weight
  sum; the resolve divides and composites. `WboitPass` owns the targets, the clear `(0, 0, 0, 1)`
  (no colour, revealage `1`), the **one-pass** emit stage (`setEmitPipeline`, `recordEmit`: one
  `OpSetBlendState` with `(One, One)` on the colour channels and `(Zero, OneMinusSrcAlpha)` on
  the alpha channel is enough - the fragment's coverage rides in `a`, so the revealage multiplies
  while the colour and weight channels add in the same draw) and the `wboit.resolve` compute
  resolve. The emit shader `wboit_accumulate.frag` (and `wboit_accumulate_layered.frag` past one
  layer) reuses `lambert.vert` and `pbr_shading.hlsl`; `HdrChain::wboit()` hands the pass to the
  caller whose queue run submits transparent draws (the Sandbox's `bWboit` routes its transparent
  list through it). The emit targets attach the opaque scene depth through
  `RenderTargetDescription::externalDepth`, load it without clearing and depth-test `LessOrEqual`
  with writes off (the `HdrChain` path hands over `sceneTarget().depthImage()`), so transparent
  fragments behind opaque geometry are hardware-rejected; a pass created without a shared depth
  keeps the test off. Order-independent, no atomics, no per-pixel lists - which is why it is the
  only OIT technique that fits all five targets as-is. Its weakness is depth perception: a purely
  weighted blend cannot show a nearer object occluding a farther one unless the weight function
  encodes distance, which is what the layered variant addresses below
  (`[transparency][wboit]`, `[transparency][wboit][shader]`).
- **Layered weighted blended OIT and stochastic layered blending** - *Rendered (1..3 layers).*
  `WboitPass` takes a layer count (`HdrChainDescription::wboitLayers`, Sandbox `uWboitLayers`):
  each layer has its own target - attachment 0 `RGBA16F` (weighted colour, revealage in `a`),
  attachment 1 `R16F` (the weight sum) and attachment 2 `R16F` (the weighted depth moment) - so
  `k` layers cost `12 k` bytes per pixel against `48 k` for three `RGBA16F` targets, and one emit
  pass per layer rather than two. One pass over all layers would need `3 k` colour attachments
  (nine for three layers) against GLES 3.2's guaranteed four, and a subpass does not raise a
  framebuffer's attachment limit, so the per-layer split stays. The emit fragments choose one
  layer stochastically with `Material::wboitLayerIndex` (`procInterleavedGradientNoise` seeded by
  `WboitPass::setLayerSeed`, the frame index) and discard in the other passes - stochastic
  coverage is what removes the banding a hard layer count produces, and the temporal resolve
  hides the pattern exactly like hashed alpha. The layered resolve (`wboit_resolve_layered.comp`,
  CPU twin `Material::compositeLayeredWeightedBlended`) sorts the non-empty layers by mean depth
  (`depthMoment / weight`) and composites them back to front with the single-bucket mix; one layer
  reduces to the plain WBOIT path (`[transparency][wboit]`, `[transparency][wboit][shader]`,
  `[postchain][wboit]`).

- **Moment-based OIT** - *Rendered as the accurate tier above weighted blending.* Moment-based OIT
  (Münstermann et al. 2018) treats the stack as an absorbing medium: a fragment of opacity `a` at
  depth `z` absorbs `tau = -ln(1 - a)` (clamped at `kMomentMaxCoverage`), so the ray's optical depth
  is a finite measure on the depth axis whose first four power moments `b_k = sum(tau_i * z_i^k)`
  are additive - no order, no atomics, no layers. `WboitPass` runs the tier's two additive geometry
  passes (`WboitTier::Moment`, `setMomentPipelines`): pass one (`moment_emit.frag`) writes the
  moments at the log-warped view depth (`momentDepth`, near `-1`, far `+1`), pass two
  (`moment_composite.frag`) adds `colour * alpha * T_before` weighted by the transmittance
  reconstructed from the moment target through a two-atom moment match (the roots of the monic
  orthogonal polynomial of the moment sequence, the moment-shadow-mapping solve for four moments,
  with the fragment's own absorbance divided back out); `moment.resolve` composites that over the
  scene behind `exp(-b0)` and renormalises by the weight sum - the weighted tier's energy
  renormalisation. Two `RGBA16F` targets per pixel (128 bits) and a CPU twin
  (`MomentTransmittanceBuffer`, `accumulateMomentTransmittance`,
  `reconstructMomentTransmittance`, `momentFragmentContribution`, `resolveMomentTransmittance`)
  that is exact for two fragments and monotone and energy-exact in the total above that;
  `HdrChainDescription::wboitTier` selects the tier (`[transparency][moment]`,
  `[transparency][moment][shader]`).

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
| Stochastic transparency | yes | yes, with a multisample target and a resolve | yes | ES 3.2 has the sample variables in core (`gl_SampleID`, `gl_SamplePosition`, `gl_SampleMask`, per-sample execution), so it no longer needs `OES_sample_variables`; the multisample `RenderTarget` seam landed in revisions 29-30 and the coverage probe is in: `Material::stochasticCoverageMask`/`stochasticCoverage` is the coverage reference, `Shaders/coverage_probe.frag.hlsl` writes `SV_Coverage` from a per-sample forward surface fragment, and KaldiGL turns `GL_SAMPLE_SHADING` on for a program whose reflection reports the sample variables. |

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
- **Tonemapping** - *Done (tier 2, one curve choice).* Reinhard, ACES, Hable's Uncharted 2
  curve, Lottes' shoulder and Uchimura's Gran Turismo curve (`ToneMap::Uchimura`: a power
  toe, a linear section starting at middle grey `0.22` and an exponential shoulder whose
  asymptote is `1`, blended by the curve's own smooth weights; the `uchimura` helper in
  `LteColorGrading.cpp` and `tonemapUchimura` in `grading.comp.hlsl` are the twins)
  live in `Gfx::GradeSettings` (`GFX/LteColorGrading`, §5.10), which is a *separate pass*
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
  or eye-adaptation readout. The Sandbox is that consumer: `bAutoExposure` enables the stage
  and reads the state back every frame into `GltfSceneView::exposureState()`, and the HUD
  shows the EV100 and the exposure multiplier (`hud_exposure`). `luminanceBin`,
  `buildExposureHistogram`, `weightedLogAverageLuminance`, `adaptExposure` and
  `exposureForLuminance` are pinned by `[exposure]`, the chain wiring by `[postchain][exposure]`;
  disabled leaves every grade number unchanged. The method is AcerolaFX's
  (<https://github.com/GarrettGunnell/AcerolaFX>, <https://bruop.github.io/exposure/>,
  <https://alextardif.com/HistogramLuminance.html>), with our single
  `targetLuminance`/`exposureScale` pair replacing the camera-model calibration. The same curve is metered in EV100: `ev100Luminance(ev) = 2^(ev - 3)` (ISO 100, `K = 12.5`), `ev100ForLuminance` inverts it, `exposureForEv100` is the multiplier a camera set to an EV applies (`exposureForEv100(ev100ForLuminance(L)) == exposureForLuminance(L)`, so a manual EV camera is `GradeSettings::exposure = exposureForEv100(ev, settings)` with auto exposure off, and `+1` stop is `ev - 1` or `exposureScale * 2`), `ev100HistogramRange` names the histogram range in EV and `ExposureState::ev100` reports the metered value; `[exposure][ev]` pins all of it.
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
  `Lib/Euphemy/Media/Image/EuphImageType.hpp`) is the enumerator, `DeviceConfig::tenBitOutput`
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
  (`UnitTests '[bloom]'`). The bright-pass threshold is in the camera's **exposed** units:
  `bloomPrefilter(hdr, settings, exposure)` (and `bloom.prefilter`'s slot-1 exposure image)
  multiplies the scene by the frame's exposure - `GradeSettings::exposure` times the 1x1
  auto-exposure state when the chain measures one - before the test and applies only the
  dimensionless contribution ratio to the un-exposed radiance, so `threshold = 1.0` is "display
  white after exposure", the effective scene-radiance threshold is `threshold / exposure` and
  stopping down does stop a glow (`[bloom][postchain][exposure]`). With the emissive unit
  contract of §5.2 (`Material::EmissiveReferenceNits` = 100 nits an authored white) an authored
  `1.0` white clears the default threshold at exposure 1 and glows, while the same surface in a
  100-nit scene (adapted exposure `0.18 / 100`) lands on middle grey and does not. The
  "physically based" refinement of §5.7 (a mip chain weighted by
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
  and stays off by default (`HdrChainDescription::lensFlareEnabled`). **Revision 28** adds the
  angular noise-mask streak (`flareStreakNoise` / `procLatticeGradient2D` in polar coordinates),
  per-ghost radial chromatic aberration and a Sandbox light sprite (`bLensFlare`,
  `scripts/gpu-lensflare.json`); `[occlusion][flare][lensflare]` pins the window, zero cases,
  linearity, ghost axis, halo ring, streak band, noise mask and ghost channel split.
- **Film grain** - *Rendered in the composite.* The hash is `Gfx::filmGrain` over
  `Material::interleavedGradientNoise`, and `GradeSettings::grain` / `grainFrame` feed it through
  `ColorGradingPass` after the sRGB curve and before the ordered dither. It is luminance-scaled
  (`1 - luma`) so shadows get more grain than highlights, and it is the cheapest way to hide
  8-bit banding and hashed-alpha noise. `GradeSettings::shade` is the per-pixel CPU reference and
  `[grading][grain]` pins the amplitude, animation and zero-strength bypass.
- **Anti-aliasing** - *Full SMAA 1x, FXAA opt-in, and TAA.* The chain can record
  `AntialiasMode::None`, `AntialiasMode::Smaa` (`Gfx::SmaaPass`: `smaa.edge` luma edge detection ->
  `smaa.weights` AreaTex/SearchTex lookup -> `smaa.resolve` neighborhood blending; CPU reference
  `Gfx::smaaResolveImage`/`smaaResolve`) or `AntialiasMode::Fxaa` (`Gfx::FxaaPass`,
  `Shaders/fxaa.comp.hlsl`, CPU reference `Gfx::fxaaResolve`). SMAA's canonical AreaTex
  (160 x 560 RG8U) and SearchTex (64 x 16 R8U) are embedded in `GFX/LteSmaaTableData.inc`
  (MIT, Jimenez et al.); the resolve is luma-edge SMAA 1x (no color/depth predication and no
  temporal 2x/4x subsample index - TAA owns temporal), with `SmaaSettings` exposing the reference
  edge threshold, contrast adaptation, orthogonal/diagonal search limits and corner rounding.
  FXAA is the requested cheap luma-edge filter: it compares the centre with its four cardinal
  neighbours, classifies the edge axis from the second difference and blends toward the stronger
  neighbour by `clamp01(difference / range) * maxBlend`; flat or sub-threshold neighbourhoods are
  preserved bit for bit. It is selectable from the Sandbox Graphics page as
  `[Graphics] sAntiAliasing` (`off`/`fxaa`/`smaa`/`taa`; `taa` enables the pre-bloom temporal
  resolve with Halton camera jitter and history reset). TAA has landed as `Gfx::TaaPass` in
  `HdrChain`: ping-pong `RGBA16F` history targets, reprojection through the previous unjittered
  view-projection, 3x3 neighbourhood clamping and `resolveTemporal`/`haltonJitter` references
  (`[screenspace][taa]`, `[postchain][taa]`). The multisampled `RenderTarget` seam is in
  (`RenderTargetDescription::samples`, `RenderTarget::multisampledColorImage`,
  `RenderTarget::multisampledDepthImage`, `RenderTarget::resolve`; `[rendertarget][msaa][gfx]`):
  Kaldi's multisampled image creation and `ResolveImage2D` now cover colour and depth/stencil
  (GL depth blit, D3D whole-subresource resolve, Vulkan `VK_KHR_depth_stencil_resolve` when
  advertised), and `HdrChain` resolves both before any post stage consumes the scene through
  `HdrChainDescription::sceneSamples` (`[postchain][msaa]`). SSAA remains deferred and 10-bit
  output is an opt-in (§5.7) that remains unvalidated on an 8-bit device.
- **God rays** - *Screen-space light shafts landed.* `GodRaySettings`, `sampleGodRay`/
  `godRayPixel` (`GFX/LteGodRays.hpp`) are the CPU twin of `Shaders/god_rays.comp.hlsl`:
  a radial bright pass toward the projected light with threshold, decay, density, weight and
  optional light-radius fade. `GodRaysPass` records the additive `RGBA16F` composite;
  `HdrChainDescription::godRays` / `HdrChain::godRays()` insert the optional `godrays` node
  before lens flare and bloom (`[godrays]`, `[godrays][postchain]`).

### 5.8 Geometry, scale and picking

- **Instancing** - *Rendered (tier 4), both per-instance paths.* The record is `InstanceRecord`/
  `instanceTexels` (`GFX/LteInstancing.hpp`). The **vertex stream** path: `Kld::VertexStepMode::Instance`
  on an `AttributeDescriptor` reads the per-instance stream at vertex binding 1
  (`Kld::VertexDescriptor::instanceStride`), implemented on Vulkan, GL/GLES, D3D11 and D3D12;
  `Gfx::ShellPass` and `GrassDraw` consume it. The **SSBO** path: `ForwardPass::createInstanced`
  builds the instanced sibling over `lambert_instanced.vert.hlsl`, which reads one record per
  `SV_InstanceID` at storage slot 1 of set 3 (four model columns plus the tint, the model's cofactor
  for the normal and tangent, the tint multiplied into the vertex colour), `setInstanceBuffer`
  supplies the `InstanceBuffer` and the draw is `recordDrawInstanced` with
  `MeshDrawRange::instanceCount`. glTF's `EXT_mesh_gpu_instancing` arrives as
  `GltfNode::instanced` plus `GltfNode::instancing` (the `TRANSLATION`/`ROTATION`/`SCALE` accessor
  indices, `Asset/LteGltfIO.hpp`); the Sandbox honours it under `bInstanced` and draws
  `SimpleInstancing` (125 instances) through the instanced pass, with the world-space vertex buffer
  conjugated by the node transform so bounds, culling and animation stay unchanged. The shadow
  stage has the same SSBO path: `ShadowPass::createInstanced` over `shadow_instanced.vert.hlsl`
  (decoding through `instance_common.hlsl` at the same slot 1 of set 3) draws every instance into
  the cascades, the spot map and the point atlas (`[shadow][instanced]`). A morphing instance
  batch is the same instanced pass plus the morph bindings: `ForwardPass::createInstancedMorphed`
  over `lambert_instanced_morph.vert` (instance record, then `applyMorph` on the local vertex),
  with `SceneInstancedMesh::setMorphTargets` carrying the targets through the draw list
  (`[scene][render][morph][instanced]`). Open: a GPU-driven
  renderer still wants a base instance on Vulkan 1.0 (§10.2 GPU-driven draws).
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
  **A single draw call for the whole level is not a goal** (owner ruling, 2026-12-24): merging a
  level into one mesh would cost frustum and occlusion culling, front-to-back early-Z ordering,
  per-material state and chunk streaming, and the per-draw CPU cost it used to buy is gone with
  indirect draws and compute culling. What *is* wanted is the shape the grass field already
  uses - a static vertex buffer with a per-frame compacted index list - and the general
  multi-mesh compaction above is the item that would generalise it. The scene structures that
  would feed such a pass (a BSP tree, a sector list, a cell grid) are level geometry and stay
  with the application ([`CULLING.md`](CULLING.md) §6).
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
- **Scene graph** - *Scene core and the optional producers landed (`Scene/`).*
  [`FRAME_GRAPH.md`](FRAME_GRAPH.md) still states the distinction: a frame graph is not a scene
  graph, and the culler takes a span of volumes with an ADL `classify` rather than assuming a
  hierarchy. The scene layer is therefore an *application* layer beside the renderer:
  `SceneGraph` is a single-parent tree of `SceneNodeId`-stamped nodes (`SceneGroup`,
  `SceneTransform`/`SceneMatrixTransform` with double-precision TRS and `FloatingOrigin`,
  `SceneSwitch`, `SceneLod`, `SceneLayer`, `SceneStaticMesh`/`SceneInstancedMesh`,
  `SceneMorphNode`, `SceneCamera`, `SceneLight`), with 64-bit traversal masks, explicit
  update/bounds/cull visitors, a sorted `SceneDrawList`, ray/bounds `ScenePickVisitor`, and a
  `SceneAnimation` track/clip manager over the existing notify/skin/morph seams. Rendering stays
  in `SceneRenderAdapter`/`SceneRenderCache`, which drive `ForwardPass`/`ShadowPass` through the
  `ObjectUniforms` model block (`[scene]`, `[forwardpass][object]`, `[shadow][object]`).
  The optional producers are in: `ScenePager` with `ScenePagePolicy`/`ScenePagerStats` and the
  per-slot `ScenePageResidency`/`lastTouchedFrame` give paging a residency table (a distance
  range, a resident-page budget, farthest-first or least-recently-touched eviction, stamps per
  frame); `SceneTerrainNode` carries a `Procedural::TerrainGpuParams` recipe and a row-major
  elevation field and `recordMaterial` records the `TerrainMaterialPass` dispatch over them;
  `SceneParticleNode::createPass`/`recordCompute`/`recordDraw` bind its capacity and settings
  to `Gfx::ParticlesPass`; `SceneVolumeNode::volumeSettings`/`recordVolume` turn the local box
  into the world-space `Gfx::VolumeSettings` and record `Gfx::VolumePass` - the box-bounded
  homogeneous volume of `GFX/LteVolume.hpp` (`volumeSegment`/`integrateVolume` CPU twin,
  `volume.comp` GPU twin, `fogTransmittance` and `Elv::Util::intersects` reused);
  `SceneTransformManipulator` applies `SceneManipulatorConstraints` (per-axis locks, snap steps,
  scale clamps) and commits `SceneTransformEdit`s to `SceneManipulatorHistory` (undo/redo, a
  new edit forks the redo branch), and `SceneTransform::setLocalMatrix` now decomposes the
  matrix so undo and cancel restore the TRS fields; `SceneAnimation` carries
  `priority`/`weight`/`additive` and `SceneAnimationManager` applies clips in ascending priority
  (stable sort, so equal priorities keep the add order); instanced morph is
  `ForwardPass::createInstancedMorphed` over `lambert_instanced_morph.vert` with
  `SceneInstancedMesh::setMorphTargets`; and the morph motion vector has its previous-weight
  half in `MorphTargetSet::rememberWeights`/`previousDisplacement`/`motionDelta` plus
  `Gfx::MorphPreviousWeights` (a packed previous-weight storage buffer). Pinned by
  `[scene]`, `[scene][seams]`, `[scene][render][morph][instanced]`, `[scene][seams][paging]`,
  `[scene][seams][terrain]`, `[scene][seams][volume]`, `[scene][animation]`,
  `[morph][mesh][motion]`. Still open: asynchronous page uploads (`Asset::GpuAssetStreamer`
  behind `ScenePageProvider`), terrain height-field generation and LOD, a GPU morph
  motion-vector pass that consumes `MorphPreviousWeights`, and editor ray projection.
- **3D picking** - *Seam placed, Sandbox hookup and selection outline landed.* `Elv::Util::Ray` and `intersect` (against `Aabb`
  and `Sphere`) live in `Lib/Elvavena/Util/Math/ElvRay.hpp`, `Camera::rayThroughPixel` already builds the
  world-space ray from a screen point, and `[ray][picking]` pins the slab test and the
  inside-the-volume cases. `GltfSceneView::pick` maps a pixel ray to the nearest primitive bound
  and reports its node/material plus the draw/item indices; `GltfSceneView::select` stores a hit
  as the selection (a miss clears it). `GFX/LteOutlinePass.hpp` renders the outline:
  `OutlinePass::recordMask` clears an `RGBA8U` mask and draws the selected mesh through
  `lambert.vert` or `lambert_instanced.vert` plus the constant `outline.frag`, depth-testing
  `LessOrEqual` against the shared scene depth with writes off so only visible fragments are
  marked; `OutlinePass::record` runs `outline.comp` over the scene colour and tints the mask's
  inner silhouette boundary (`outlineMaskEdge`/`outlinePixel` CPU reference).
  `HdrChainDescription::outlineEnabled`/`HdrChain::outline()` chain the composite after the
  exposure measurement and before bloom, so selecting never moves the exposure adaptation; the
  Sandbox enables it and a click selects the picked item (`[ray][picking][outline]`,
  `[outline][pass]`, `[outline][shader]`, `[postchain][outline]`).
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
  The GPU prefilter (`GFX/LteIblPrefilter`: `ibl.irradiance`, `ibl.prefilter`, `ibl.brdf`) writes
  the six-layer irradiance/prefiltered `Texture2DArray`s and the split-sum BRDF LUT from the sky
  cube at load; the forward pass binds those arrays at slots 12/13 with the shared
  `ibl_common.hlsl` face mapping (`[ibl][prefilter]`).
- **Atmosphere** - *Ray-marched multi-scattering LUT rendered.* `AtmosphereSettings`,
  `atmosphereScattering` and `AtmosphereLut` (`Material/LteAtmosphere.hpp`) integrate spherical
  atmosphere geometry, Rayleigh/Mie transmittance, sun shadowing and configured
  multiple-scattering orders (plus ground albedo); `SkyboxPass` takes the optional atmosphere LUT
  texture at slot 1 (`atmosphereParameters`: enabled, sun direction) so the sky and the
  directional light share one scattering function (`[atmosphere]`). The LUT remains the existing
  view/sun-zenith parameterization; a full 3D azimuth/altitude sky-view LUT would need a new
  skybox binding and is the remaining parameterization limit.
- **FFT ocean** - *Rendered (tier 6).* `GFX/LteOcean.hpp/.cpp` holds the reference pair
  (`buildOceanSpectrum`, `inverseDftHeights`, `forwardDft`, `OceanComputePass`) and, alongside it,
  the production FFT ocean of Acerola's `FFTWater.compute` (MIT): the JONSWAP + TMA spectrum with
  a Donelan-Banner / `cos²` spread (`OceanSpectrumSettings`, `jonswapSpectrum`, `tmaCorrection`,
  `directionalSpread`, `shortWavesFade`), the box-Muller initial spectrum `h0(k)` from
  `EuphNoise::cellRandom2D` (`initialSpectrumCoefficient`), the conjugate-pair evolution with a
  dispersion quantised to `2π / repeatTime` (`evolveSpectrum`, periodic at `repeatTime`), the
  radix-2 inverse FFT (`Elv::Util::fft2D` from `Lib/Elvavena/Util/Math/ElvFft.hpp`) and the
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
- **Volumetric fog and light shafts** - *Cluster-grid 3D froxel fill and bounded composite
  landed.* `Gfx::FroxelFogPass` (`GFX/LteFroxelFog.hpp/.cpp`, `Shaders/fog.fill` and
  `Shaders/fog.comp`) fills a `StorageTexture3D` RGBA16F volume on the cluster-grid dimensions
  (`16 x 8 x 24`) with per-cell segment transmittance and phase-free in-scatter, then integrates
  the bounded view ray through that 3D texture with the Henyey-Greenstein directional phase.
  `integrateFogSegment`, `fogTransmittance`, `henyeyGreenstein`, `buildFroxelVolume`,
  `integrateFroxelVolume` and the trilinearly sampled `FroxelVolume` are the CPU reference
  (`[fog]`, `[rendertarget][volume]`). The fog stage is optional and ordered before TAA in
  `HdrChain`; Sandbox exposes it as `bFog` (`gpu-fog.json`). A world-box `FogVolumeScene` GPU
  fill can reuse the same 3D volume format later; the homogeneous `FogSettings` fill is done.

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
| The consumer: verdict readback to the cull list | **Done** - `HiZOcclusionConsumer` (`GFX/LteHiZTrace.hpp`) owns `HiZTracePass`, catches its `ReadBuffer` callback into a per-candidate verdict table (the `traceHiZ` CPU reference feeds the same table) and filters candidates through the per-candidate `cullBoxes` overload (`GFX/LteOcclusion.hpp`); verdicts lag one frame and unresolved candidates stay visible (`[occlusion][hiztrace]`) |

The software path needs no readback and is testable headless; a GPU occluder pass can replace it
through the same image contract (row 0 at NDC `y = +1`) once a renderer owns the depth pass. The
consumer above is the pull side the draw list waits for: it records the Hi-Z trace for the
frame's candidates, applies the readback into its verdict table and drops the occluded indices
before drawing, so a renderer only has to supply the pyramid and keep candidate indices stable
across the one-frame readback latency.

## 6. The era checklist

The framing the project actually cares about: a late-1990s engine's feature list, executed with
a modern API and modern shaders. Each row is a technique that shipped then, the technique that
replaced it, and where it lives in this note.

| Then (1996-2003) | Now | Where |
|---|---|---|
| Software transform and lighting, fixed-function pipeline | Vertex shaders driven by a vertex descriptor and a material | **Done** (`LteMeshData`, `Kld::VertexDescriptor`, `MaterialDescription`) |
| Vertex-coloured lightmaps baked per level | **Not replaced by a bake**: open worlds cannot pay a per-level pre-bake, so the ambient term moves to radiance cascades or probes | §5.5 (CPU `IrradianceProbeGrid` + `ProbeUpdatePass` multi-light/multi-bounce compute update and forward-shader probe binding landed; radiance-cascade screen-space hierarchy remains future work) |
| BSP tree with a precomputed PVS | Frustum culling plus a hierarchical occlusion gate | **Done** ([`CULLING.md`](CULLING.md)) |
| Portals and mirrors | Occlusion queries and Hi-Z against a low-poly occluder depth (§5.11); planar reflections for a floor | **Partial**: software occluder rasterizer, planar-reflection math, bounded SSR reference/pass, recursive portal/mirror child views with oblique clipping, per-view culling and target pass recording landed; GPU Hi-Z trace, host child-view traversal and a GPU capture pair remain open (§5.11, §5.4) |
| Stencil shadow volumes (Doom 3) | Shadow maps, cascades, point maps | §5.3 (volumes deferred) |
| Sphere/cylinder environment maps with texgen | Cubemap IBL, split-sum specular | §5.2, §5.9 (**landed**: GPU prefilter passes write six-layer `Texture2DArray`s + BRDF LUT; the forward shader samples the arrays with shared cubemap face mapping) |
| 8-bit framebuffer with ordered dithering | HDR `RGBA16F`, filmic tonemap, blue-noise dither, 10-bit output | §5.7 (ordered + blue-noise dither landed; 10-bit output opt-in landed, unvalidated on this 8-bit device) |
| Fixed-function fog | Froxel volumetrics and light shafts | **Partial**: bounded fullscreen volumetric fog, cluster-grid 3D froxel fill and CPU froxel reference landed; world-box `FogVolumeScene` GPU fill and light shafts remain (§5.9) |
| Multitexture (D3D7 era) | A material graph with a surface script dialect | **Done** ([`MATERIALS.md`](MATERIALS.md)) |
| Sprite billboards and CPU particle updates | GPU particles with a compute update | §5.9 (**landed**: CPU reference + HLSL compute upload + `DrawIndexedIndirect` billboard seam, `[particles]`) |
| Alpha-tested foliage and fences | Hashed alpha testing with a temporal resolve | **Partial**: hashed forward opt-in + TAA history/jitter landed; sorted transparent pass/open caller tiers remain (§5.6) |
| Per-model LOD chains (two or three levels per mesh) | Screen-space-error LOD chains | §5.8 (abstract `LodChain`/`LodSelector` with hysteresis/debounce landed; `.lmesh` producer open) |
| Per-vertex keyframe animation and boneless hacks | A joint palette in an SSBO | **Done** (`Gfx::SkinPalette`, `lambert_skinned.vert`, skinned forward draw, `shadow_skinned.vert` skinned shadow caster) |
| Glide and software-raster clip-space quirks | One clip-space convention, adapted per backend | **Done** ([`LteClipSpaceConventions`](../../Lib/Lotte/GFX/LteClipSpaceConventions.hpp)) |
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
   not grow from one level to eight, the peak drops and the footprint widens). The AA pass is
   full three-pass SMAA 1x over the embedded AreaTex/SearchTex tables (§5.7).

After those five, the tree has a *renderer* - a camera, a target, a surface function, a shadow,
and an HDR post chain - and every family in §5 becomes an addition to a working pipeline
rather than a new one. That is the whole point of the ordering.

### 7.1 What step 1 left in place

| Piece | Contract | Pinned by |
|---|---|---|
| `Camera` | `lookAt`/`setPerspective`/`setOrthographic`, clamped so a resize storm cannot produce NaNs; `viewMatrix()`/`projectionMatrix()`/`viewProjection()`; `position()`/`forward()`; `frustum()` for the culler; `rayThroughPixel` for picking; `depthRange()` for the two clip depth forms | `UnitTests '[camera]'` |
| `RenderTarget` + `RenderPassScope` | Images, framebuffer and the pass bracket, with clear choices and load/store ops (`RenderPassOptions::clearColor`/`clearDepth` and the store policy `storeColor`/`storeDepth`); descriptors are pinned by the factory's `retain()`, so the scope may be dropped on the spot | `UnitTests '[rendertarget]'` |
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

1. **One shader source, HLSL, in `Lib/Lotte/Shaders/`.** The first draft put a WGSL twin under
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
| `Gfx::SmaaSettings`, `smaaResolveImage`/`smaaResolve` | Full SMAA 1x CPU twin: luma edges -> AreaTex/SearchTex weight calculation (diagonal + orthogonal search, corner rounding) -> neighbourhood blend over the canonical embedded tables; flat regions untouched, staircase edges softened | `UnitTests '[smaa]'` |
| `Gfx::BloomPass` | One bright pass, `levelCount - 1` downsamples, `levelCount - 1` combines and a full-resolution scene+bloom composite, each its own `RenderTarget` pass into an `RGBA16F` intermediate; the per-level block and the composite block are created once, so a frame allocates no buffer | `UnitTests '[postchain]'` (opcode counts, level extents) |
| `Gfx::SmaaPass` | Records the three-pass SMAA 1x resolve (edge, weights, blend) with the embedded AreaTex/SearchTex textures and two `RGBA8U` intermediates; the caller brackets the final blend into its destination just like the other post passes | `UnitTests '[postchain]'` |
| `Gfx::IblPrefilterPass` | Records the GPU irradiance/prefilter/BRDF dispatches into six-layer `RGBA16F` `StorageTextureArray`s and a 2D `StorageTarget`; `ForwardPass` binds the arrays at slots 12/13 through `setEnvironmentIbl` | `UnitTests '[ibl][prefilter]'`, `UnitTests '[forwardpass]'` |
| `Gfx::FroxelFogPass` / `StorageTexture3D` | Fills a cluster-grid `RGBA16F` 3D storage volume in `fog.fill`, then samples it in the bounded-view-ray `fog.comp` composite | `UnitTests '[fog]'`, `UnitTests '[rendertarget][volume]'` |
| `bindDecalMaterials` / `DecalMeshPass` | Resolves each decal material's `BaseColour` GPU handle and sampler, binds them per batch, and orders overlapping batches by `RenderState::queue`/`queueOffset` | `UnitTests '[decals][material]'`, `UnitTests '[decals][mesh]'` |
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
| Bindless / descriptor indexing (bindless textures included) | **Rejected as a feature** (owner ruling, 2026-12-24) and for the HAL reason: Kaldi's design is an explicit pipeline layout with a fixed binding model, so bindless would change the contract for every backend rather than add a Lotte feature. | Explicit bindings, batched by pipeline (already the convention); per-instance culling and a compacted index list (§5.8) instead of per-instance material lookups. |
| Variable-rate shading, work graphs, sparse resources | Backend- or extension-specific; a feature that three backends cannot express is a portability trap. | Stable per-target quality tiers. |
| Volumetric/voxel GI | Screen-space and bounded local compute work is in scope; a full voxel-GI volume is not. The 3D texture plumbing (`OpCreateTexture3D`, `OpCreateTexture3D::usage`, `StorageTexture3D`) exists on GL, GLES, Vulkan and both D3D backends and the froxel fog pass now uses it (§5.9, §5.10). | Froxel volumetrics on the existing cluster grid (§5.9); screen-space GI/probes (§5.4, §5.5). |
| Cloth, hair strands, fluids as *simulation* | A physics engine is not part of this project, and a `PhysicsWorld` interface with no implementation would be a stub with a longer name (§1 refuses stubs). What the renderer owes a simulation is a **seam, not an API**: dynamic vertex/index buffers and SSBOs (present), instancing (tier 4), and a frame-graph pass the application owns (present). | The application plugs in its own solver and writes buffers, exactly as the procedural material library is consumed by writing pixels. |
| Stereo/multiview VR rendering | A swapchain and projection-matrix change per backend plus per-eye culling; valuable, but it is a platform project. | The camera abstraction (§3.1) is the prerequisite, and it is already planned. |
| Per-pixel-list A-buffers and compute sprite OIT | Shader-side 32-bit atomics exist (`InterlockedAdd` is already used by the grass compaction and the exposure histogram), but no 64-bit atomics exist on GLES 3.2, so a list head and its count must share one `uint`, and the per-pixel node pool has a worst case no forward pass can bound. | Weighted blended OIT, its layered/stochastic variant and the moment tier of §5.6. |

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

## 10. The pickup list

**This is the one place that lists what is still open.** A row in §10.1 is a rendering gap in a
family of §5: what has to be built, and where its seam, test tag and capture already live. A family
whose seam is placed and closed is one line in §10.2 instead (owning header, test tag), because its
types and their contracts belong to the header's `@section …_reuse` table and the §5 bullet - a
second copy here is how this section grew to twelve screens. A "§10" reference from §5 resolves to
exactly one entry below.

### 10.1 Open rendering items

| # | Item (§) | Home: seam and test tag | What is missing |
|---|---|---|---|
| - | *No open rows.* Every row of §10.1 has been closed; closed seams are listed in §10.2. | - | - |


**Not rendering work.** Listed so it is not lost, and explicitly not a pickup item: the `.lmesh`
multi-mesh producer and the automatic LOD simplifier (§5.8); texture compression and a streaming
policy beyond the decoded-size cap (§5.1); `LteWorldData`'s binary formats, per-zone baked
lighting and cloud-animation uploads (§5.9-5.10); the large-world local-space upload and a scene
origin manager (§5.8); a production particle emitter system and its material integration (§5.9);
a scene-wide material-assignment policy and pre-baked `SurfaceMaterial` callbacks (§5.10); a blade
atlas and a terrain-conforming grass scene (§5.8); validation of the 10-bit output path on a
10-bit device (§5.7 - the code is in: `Format::RGB10A2U`, `DeviceConfig::tenBitOutput`,
`HalCapabilities::presentationFormat`/`supportsTenBitStorageImage`, `Vk::chooseSurfaceFormat`,
`HdrChainDescription::outputFormat`; this machine's device is 8-bit); the per-material shading
flags nobody consumes yet (dithered emissive shadows on the VSM path, an unlit shadow receiver, a
clear-coat base-IOR toggle, one/two-sided two-pass transparency); and a path-traced golden
renderer for lighting validation, which is a tool and never a runtime backend.

### 10.2 Seams in place

One line per closed family: the owning header and the tag that would fail if the contract changed.

- **normal mapping, bump (§5.1)** - `Material/LteShading.hpp` (`shadingNormal`, `decodeNormalSample`) - `[shading][normal]`.
- **scene graph (§5.8)** - `Scene/LteScene{Types,Node,Traversal,Picking,Animation,Render,Physics,Resource}.hpp` (`SceneGraph`, `SceneTransform`, `SceneLod`, `ScenePickVisitor`, `SceneRenderAdapter`, `SceneAnimationManager`) - `[scene]`, `[forwardpass][object]`, `[shadow][object]`.
- **irradiance probes / GI (§5.5)** - `Material/LteProbeGrid.hpp` (`IrradianceProbeGrid`, `sampleTrilinearGrid`), `GFX/LteProbeUpdate.hpp`/`.cpp` (`ProbeUpdateSettings`, `ProbeBudget`, `updateProbeGrid`, `ProbeUpdatePass`), `Shaders/probe_update.comp.hlsl`, `ForwardPass::setProbeBuffer` / `lambert.frag.hlsl` (`sampleProbeIrradiance`) - `[gi][probes]`, `[forwardpass][probes]`.
- **SPOM extras (§5.1)** - `Material/LteMaterialSurface.hpp` (`ParallaxSettings`, `ParallaxResult`, `parallaxOcclusion`), `Material/LteMaterialModel.hpp` (`parallax*` material options), `GFX/LteForwardPass.*` (`MaterialSurfaceUniforms::parallax`/`curvature`), `Shaders/lambert.frag.hlsl` (bounded march, discard clipping, self-shadow, `SV_Depth`) - `[extensions][parallax]`, `[forwardpass]`.
- **lens flare look (§5.11)** - `GFX/LteLensFlare.hpp`/`.cpp` (`LensFlareLookSettings`, `flareStreakNoise`, `lensFlareLayer`, `lensFlarePixel`, `LensFlarePass`), `Shaders/lens_flare.comp.hlsl`, `Sandbox` `bLensFlare`/`scripts/gpu-lensflare.json` - `[occlusion][flare][lensflare]`.
- **SSAO family (§5.4)** - `GFX/LteScreenSpace.hpp` (`DepthNormalSource`, `computeOcclusion`, `SsaoVariant`, `computeSsaoVariant`), `GFX/LteSsao.*` + `ssao.comp.hlsl` (`SsaoSettings::variant`, the spiral and the horizon branches) - `[screenspace][ssao]`, `[screenspace][ssao][lotte]`, `[rendertarget][mrt]`.
- **shell texturing (§5.1)** - `Material/LteShell.hpp`, `GFX/LteShellPass.hpp` (`shell.*`, `shell_shadow.*`) - `[shell][material]`, `[shell][pass]`, `[shell][shader]`, `[shell][shadow]`.
- **tessellation and Bézier patches (§5.1)** - `GFX/LteBezier.hpp`, `GFX/LteTessellationPass.hpp`, `GFX/LteMeshFormat.*` (`LBP1`) - `[bezier][tessellation]`, `[bezier][pipeline]`, `[bezier][asset]`, `[detail][tessellation]`.
- **directional, point and spot lights (§5.2)** - `Material/LteLighting.hpp` (`PunctualLight`, `incidentLight`, `shadePunctualLights`), `GFX/LteClusterPass.hpp` - `[lighting]`, `[material][lighting][punctual]`.
- **area lights (LTC) (§5.2)** - `Material/LteLtc.hpp`/`.cpp` (`LtcTable`, `LtcMatrix`, `ltcTableTexels`, `areaLightLtcSpecular`, `areaLightLtc`, `shadeAreaLtc`), `Material/LteLtcTableData.inc`, `Shaders/ltc_quad.hlsl`, `ForwardPass` storage slot 3 - `[material][lighting][ltc][area]`, `[lighting][area][ltc][shader]`, `[forwardpass][lotte]`.
- **per-binding material samplers (§5.2)** - `Material/LteMaterialModel.hpp` (`SamplerDescription`, `samplerFor`), `Material/LteSurfaceScript.*` (`sampler` directives), `GFX/LteForwardPass.hpp` (`MaterialSamplerDescriptions`, `materialSamplerDescriptions`, `forwardSamplerSlotFor`, `ForwardPassSamplerSlotLimit`), `GFX/LteResourceFactory.*` (`createSampler(SamplerDescription)`), `Shaders/lambert.frag.hlsl` - `[forwardpass][sampler]`, `[material][script]`.
- **BSDF beyond metallic-roughness (§5.2)** - `Material/LteMaterialModel.hpp`, `Material/LteMaterialSurface.hpp`, `GFX/LteTransmission.*` + `Material/LteTransmission.hpp` - `[material][extensions]`, `[extensions][shading]`, `[transmission]`, `[transmission][lotte]`.
- **specular multiscatter energy compensation (§5.2)** - `Material/LteShading.hpp` (`integrateBrdf`, `specularDirectionalAlbedo`, `specularMultiscatterScale`, `kMinSpecularEnergy`, `shadePbr`), `Material/LteLighting.hpp` (`EnvironmentLight::specularEnergy`, `shadeEnvironment`), `Material/LteEnvironment.*` (`CubemapEnvironment::specularEnergy`), `Shaders/pbr_shading.hlsl` (`integrateBrdf`, `specularMultiscatterScale`, `shadeDirectionalPbr`), `Shaders/lambert.frag.hlsl` (IBL, directional, punctual) - `[shading][ggx]`, `[ibl]`, `[ibl][prefilter]`.
- **logarithmic depth slices (§5.2)** - `GFX/LteLightClusters.hpp`/`.cpp` (`ClusterSliceDistribution`, `ClusterGrid::slices`/`nearPlane`/`farPlane`, `clusterViewDepth`, `clusterSliceCoordinate`, `clusterSliceViewDepth`), `GFX/LteClusterPass.hpp` (`ClusterComputeSettings::logarithmicSlices`/`slicePlanes`), `Shaders/light_cluster.comp.wgsl`, `Shaders/lambert.frag.hlsl` (`clusterSliceDepth`, `clusterSliceCoordinate`), `GFX/LteForwardPass.hpp` (`PunctualLightBlock::clusterSliceDepth`), `GFX/LteFroxelFog.hpp`/`.cpp` (`FogSettings::slices`/`nearPlane`/`farPlane`, `FroxelVolume::slices`, `buildFroxelVolume`, `integrateFroxelVolume`), `Shaders/fog_fill.comp.hlsl`, `Shaders/fog.comp.hlsl`, Sandbox `buildClusterMap` - `[lotte][clusters][lighting]`, `[fog][gfx]`.
- **physical light units and an EV camera (§5.2, §5.7)** - `Material/LteLighting.hpp` (`PhotometricUnit`, `coneSolidAngle`, `lumenToCandela`, `photometricIntensity`, `lightIntensity`, `PunctualLight::unit`), `Asset/LteGltfIO.hpp` (`GltfLight::photometricUnit`), `GFX/LteAutoExposure.hpp`/`.cpp` (`ev100Luminance`, `ev100ForLuminance`, `exposureForEv100`, `ev100HistogramRange`, `ExposureState::ev100`, the EV100 -4 .. 18 default range), `GFX/LteProbeUpdate.cpp` (`packProbeLight`) - `[lighting][punctual]`, `[lighting][gltf]`, `[exposure][ev]`.
- **WBOIT precision and bandwidth (§5.6)** - `Material/LteTransparency.hpp` (`WboitWeightRange`, `kWboitWeightFloorSpan`, `weightedBlendedWeight` over the view-depth range, the accumulate/scatter functions taking it), `Shaders/wboit_common.hlsl` (`wboitWeight`, `wboitViewDepth`, `wboitShade`), `Shaders/wboit_accumulate.frag.hlsl` (two outputs), `Shaders/wboit_accumulate_layered.frag.hlsl` (three, replacing `wboit_revealage.frag`), `Shaders/wboit_resolve.comp.hlsl` and `wboit_resolve_layered.comp.hlsl` (weight / moment attachments), `GFX/LteWboitPass.hpp`/`.cpp` (one target per layer with `R16F` weight and moment, `setEmitPipeline`, `setWeightRange`, one emit pass per layer), `GFX/LtePostChain.hpp` (`wboitAccumulationTarget(layer)`), Sandbox `GltfSceneView` - `[transparency]`, `[transparency][wboit]`, `[transparency][wboit][shader]`, `[postchain][wboit]`.
- **hashed alpha without a temporal resolve (§5.6)** - `Material/LteTransparency.hpp` (`hashedAlphaObjectSpace`, `objectSpaceNoise`, `kHashedAlphaCoarseRatio`/`kHashedAlphaCoarseSeed`), `Euphemy/Util/EuphNoise.hpp`/`.cpp` (`cellRandom3D`), `Shaders/procedural_noise.hlsl` (`procCellRandom3D`, `procObjectSpaceNoise`), `Shaders/lambert.frag.hlsl` and the five Lambert vertex stages (`objectPosition` at location 6, the `alphaTestParameters.z/w` hash select, the coverage in `outputAlpha`), `Material/LteMaterialModel.hpp`/`.cpp` (`BlendState::alphaToCoverage`, `resolveRenderState(..., alphaToCoverage)`), `GFX/LtePipelineCache.cpp` (the flag into `OpSetBlendState`), `GFX/LteForwardPass.hpp` (`alphaTestParameters` doc), Sandbox `GltfSceneView` - `[transparency]`, `[transparency][taa]`, `[transparency][msaa]`, `[transparency][taa][shader]`, `[noise][pattern]`, `[graphics][pipeline][cache]`.
- **stochastic transparency coverage probe (§5.6)** - `Material/LteTransparency.hpp` (`stochasticCoverageMask`, `stochasticCoverage`, `kStochasticMaxSamples`), `Shaders/procedural_noise.hlsl` (`procStochasticCoverageBit`), `Shaders/coverage_probe.frag.hlsl` (`SV_Coverage` + `SV_SampleIndex`), `KaldiGLCommon/GlSpirvShader.hpp`/`.cpp` (`spirvUsesSampleVariables`), `GlExecutorPipelines.cpp` (`GL_SAMPLE_SHADING` toggled per bound program), `GlCommandExecutor.hpp` (`GlPipelineObject::usesSampleVariables`) - `[transparency][msaa]`, `[shader][embedded][gl][msaa]`.
- **moment-based OIT tier (§5.6)** - `Material/LteTransparency.hpp` (`MomentTransmittanceBuffer`, `kMomentCount`, `kMomentMaxCoverage`, `kMomentDepthEpsilon`, `momentDepth`, `momentAbsorbance`, `accumulateMomentTransmittance`, `reconstructMomentAbsorbance`/`reconstructMomentTransmittance`, `momentTotalTransmittance`, `momentFragmentContribution`, `resolveMomentTransmittance`), `Shaders/moment_emit.frag.hlsl`, `Shaders/moment_composite.frag.hlsl`, `Shaders/moment_resolve.comp.hlsl`, `GFX/LteWboitPass.hpp`/`.cpp` (`WboitTier::Moment`, `setMomentPipelines`, `momentTarget`, the two-pass emit and the renormalising resolve), `GFX/LtePostChain.hpp`/`.cpp` (`HdrChainDescription::wboitTier`), `[transparency][moment]`, `[postchain][wboit]`.
- **specular occlusion and horizon fade (§5.4)** - `Material/LteLighting.hpp` (`specularOcclusion`, `horizonFade`, `shadeEnvironment(..., ambientOcclusion)`), `Shaders/pbr_shading.hlsl` (the two HLSL twins), `Shaders/lambert.frag.hlsl` (horizon fade on the indirect specular, `normal.a` = roughness, `ambient.a` = specular share, `luminance.hlsl` include), `Shaders/ssao.comp.hlsl` (diffuse and specular split, specular occlusion), `[shading][occlusion]`.
- **refraction mode and thickness semantics (§5.6)** - `Material/LteMaterialModel.hpp` (`RefractionMode`, `RefractionType`, `MaterialFeature::RefractionCubemap`/`RefractionThin`, name/parse), `Material/LteMaterialSurface.hpp` (`refractionOffsetLength`, `refractionAbsorptionLength`, the sample fields), `Material/LteTransmission.hpp` (the tier contract), `Material/LteSurfaceScript.hpp/.cpp` (`refractionMode`/`refractionType` directives and the writer), `GFX/LteForwardPass.cpp` (`surface.z` tier flags), `GFX/LteTransmission.hpp`, `Shaders/pbr_shading.hlsl` (`refractionDirection` twin), `Shaders/lambert.frag.hlsl` (the cubemap tier and the record encoding), `Shaders/transmission.comp.hlsl` (the shell flag, no 0.05 floor), `[transmission][materials]`.
- **multi-bounce AO and SH irradiance (§5.4, §5.5)** - `Material/LteLighting.hpp` (`multiBounceAO`), `Shaders/pbr_shading.hlsl` (its twin, `shIrradianceBasis`, `kShIrradianceProjection`, `kShProbeFloat4s`), `Material/LteSphericalHarmonics.hpp` (`ShIrradiance`), `Material/LteProbeGrid.hpp/.cpp` (`trilinearCell`, SH storage, `setProbeSh`/`probeSh`), `GFX/LteProbeUpdate.hpp/.cpp` + `Shaders/probe_update.comp.hlsl` (SH projection and bounce, `probeBufferBytes`), `Shaders/lambert.frag.hlsl` (multi-bounce AO, bent-normal SH probe sample), `GFX/LteForwardPass.hpp/.cpp` (the `ShProbeFloat4s` fallback size), `Sandbox/GltfSceneView.cpp` (`probeBufferBytes`), tests `[gi][probes]`, `[shading][occlusion]`, `[forwardpass][probes]`.
- **detail-normal blending and skinned decals (§5.1, §5.10)** - `Material/LteShading.hpp` (`DetailNormalBlend`, `blendDetailNormal`, names/parse), `Material/LteDetail.hpp` (`DetailSettings::normalStrength`/`normalBlend`, `detailNormalEnabled`), `Material/LteMaterialModel.hpp/.cpp` (`TextureSlot::DetailNormal`, `MaterialFeature::DetailNormal`), `Material/LteSurfaceScript.hpp/.cpp` (`detailNormal` directive + writer), `GFX/LteForwardPass.hpp/.cpp` (the unit-30 bind, `surface.z` bit 2, `detail.w`), `Shaders/pbr_shading.hlsl` (`blendDetailNormal` twin), `Shaders/lambert.frag.hlsl` (the blend), `GFX/LteDecals.hpp/.cpp` (`DecalSkin`, `decalSkinAt`, the barycentric clip), `GFX/LteDecalMeshPass.hpp/.cpp` (28-byte vertex, `createSkinned`, palette records), `Shaders/decal_mesh_skinned{,_tex,_dq,_dq_tex}.vert.hlsl` + `decal_mesh_skinned_body.hlsl`, tests `[shading][normal]`, `[decals][clip]`, `[decals][mesh][skin]`, `[material][script]`, `[detail][material]`.
- **exposure readback and a filmic curve (§5.7)** - `GFX/LteColorGrading.hpp/.cpp` (`ToneMap::Uchimura`, `uchimura`), `Shaders/grading.comp.hlsl` (`tonemapUchimura`), `Sandbox/GltfSceneView.hpp/.cpp` (`bAutoExposure`, `onExposureReadback`, `exposureState()`, the `hdrDescription.autoExposure` enable + resize copy), `Sandbox/GameSystem.cpp` (the config flag and the `hud_exposure` readout), `Sandbox/localization/english/menu_l_english.yml` (`hud_exposure`), tests `[grading][gfx]`.
- **scene producers (§5.8)** - `Scene/LteScenePaging.hpp/.cpp` (`ScenePageResidency`, `ScenePagePolicy`, `ScenePagerStats`, `ScenePager`, `SceneProxy::touch`/`lastTouchedFrame`), `Scene/LteSceneTerrain.hpp/.cpp` (`setMaterialParams`/`setElevationField`/`recordMaterial`), `Scene/LteSceneParticles.hpp/.cpp` (`createPass`/`recordCompute`/`recordDraw`), `GFX/LteVolume.hpp/.cpp` + `Shaders/volume.comp.hlsl` + `Manifest` (`volume.comp`) + `Scene/LteSceneVolume.hpp/.cpp` (`volumeSettings`/`recordVolume`), `Scene/LteSceneManipulator.hpp/.cpp` (`SceneManipulatorConstraints`, `SceneTransformEdit`, `SceneManipulatorHistory`, `constrain`), `Scene/LteSceneAnimation.hpp/.cpp` (`priority`, `weight`, `additive`), `Scene/LteSceneNode.cpp` (`SceneTransform::setLocalMatrix` decomposition), `GFX/LteForwardPass.hpp/.cpp` (`createInstancedMorphed`) + `Shaders/lambert_instanced_morph.vert.hlsl`, `Scene/LteSceneTraversal.cpp` + `SceneInstancedMesh::morphTargets`, `GFX/LteMorphTarget.*` (`previousWeights`, `rememberWeights`, `previousDisplacement`, `motionDelta`) and `GFX/LteMorphUpload.*` (`MorphPreviousWeights`); tests `[scene][seams]`, `[scene][animation]`, `[scene][render][morph][instanced]`, `[morph][mesh][motion]`.
- **emissive radiance and the bright-pass threshold (§5.2, §5.7)** - `Material/LteMaterialModel.hpp` (`EmissiveReferenceNits`, `MinEmitterNits`, `emissiveRadiance`, `isEmitter`), `Shaders/lambert.frag.hlsl` + `wboit_common.hlsl` (the 100-nit factor), `GFX/LtePostChain.hpp/.cpp` (`BloomSettings::threshold` exposed units, `bloomPrefilter(..., exposure)`, `BloomPyramid::build(..., exposure)`, `BloomUniforms::exposure`/`autoExposure`, `BloomPass::record(scene, exposure, exposureImage)` + `fallbackExposure_`, the prefilter on the dual layout), `Shaders/bloom_prefilter.comp.hlsl` (slot-1 exposure image); tests `[bloom][postchain][exposure]`, `[material][emissive][lighting]`.
- **radiance cascades, 2D flatland tier (§5.5)** - `GFX/LteRadianceCascades.hpp/.cpp` (`RadianceInterval`, `mergeRadianceIntervals`, `extendRadianceInterval`, `RadianceCascadeSettings`, `RadianceCascadeLevel`, `radianceCascadeLadder`, `radianceCascadeBudget`, `FlatlandRadianceField`, `traceRadianceInterval`, `RadianceCascadeChain`, `buildRadianceCascadeChain`, `sampleRadianceCascade`, `mergeRadianceCascades`, `diffuseRadiance`, `RadianceCascadePass`), `Shaders/radiance_cascade.comp.hlsl`; tests `[gi][cascades]` (5 cases).
- **render-pass subpasses and dependencies (§5.7)** - `Lib/Kaldi/KaldiOperation.hpp` (`RenderPassSubpass`, `RenderPassDependency`, `RenderPassDescriptor::subpasses`/`dependencies`, `kRenderPassExternalSubpass`, `OpNextSubpass`, `OpCreatePipeline::subpass`), `Lib/Kaldi/KldRenderPassPlan.hpp` (`Kld::RenderPassPlan`), KaldiVK (`buildRenderPass`, `acquireRenderPass`, `nextSubpass`), KaldiGLCommon/KaldiD3D11/KaldiD3D12 (`nextSubpass`), `GFX/LteRenderTarget.*` (`RenderSubpassDescription`, `RenderPassScope::nextSubpass`) - `[rendertarget][gfx]`, `[kaldi][dispatch]`.
- **cascaded, spot and point shadow maps (§5.3)** - `GFX/LteShadowMap.hpp` (`SpotShadowArray`, `PointShadowArray`, `ShadowQualityTier`, `ShadowFilterMode`, `cullPointShadowFaces`, `ShadowPass::createInstanced`, `shadow_instanced.vert.hlsl`, shared `instance_common.hlsl`), `GFX/LteShadowCascades.hpp` (`CascadeShadowAtlas`), `GFX/LteShadowStability.hpp`, `Shaders/shadow_visibility.hlsl` - `[shadow]`, `[shadow][stability]`, `[cascades]`, `[shadow][arrays]`, `[shadow][atlas][cascades]`, `[shadow][tiers]`, `[shadow][filters]`, `[shadow][culling]`, `[shadow][instanced]`, `[shadow][instanced][shader]`.
- **reflections and refractions (§5.4)** - `GFX/LteReflection.*` + `ssr.comp.hlsl`, `GFX/LteDepthHierarchy.*` + `depth_hierarchy.comp.hlsl`, `GFX/LteTransmission.*` + `transmission.comp.hlsl`, the one `HdrChain` chain - `[reflection]`, `[reflection][ssr][hiz]`, `[transmission][screenspace][hiz]`.
- **sorted blending, hashed alpha and weighted blended OIT (§5.6)** - `Material/LteTransparency.hpp` (`weightedBlendedWeight`, `wboitLayerIndex`, `LayeredWeightedBlendedBuffer`, `compositeLayeredWeightedBlended`), the hashed-alpha path in `HdrChain`, `GFX/LteWboitPass.*` (`setEmitPipeline`, `recordClear`, `recordEmit`, `layerCount`, `setLayerSeed`, `setWeightRange`, shared scene depth via `RenderTargetDescription::externalDepth`) + `wboit_accumulate.frag.hlsl`/`wboit_accumulate_layered.frag.hlsl`/`wboit_resolve_layered.comp.hlsl` - `[transparency]`, `[taa]`, `[transparency][wboit]`, `[transparency][wboit][shader]`, `[postchain][wboit]`.
- **HDR, tonemap, bloom, AA, DOF, motion blur, grain, TAA, auto exposure (§5.7)** - `GFX/LtePostChain.*`, `GFX/LteColorGrading.*`, `GFX/LteScreenSpace.hpp`, `GFX/LteTaa.hpp`, `GFX/LteAutoExposure.*`, `GFX/LteBokehDof.*`, `GFX/LteMotionBlurPass.*` - `[postchain]`, `[bloom]`, `[grading]`, `[taa]`, `[screenspace][dof]`, `[screenspace][taa]`, `[screenspace][grain]`, `[postchain][dof]`, `[postchain][dof][bokeh]`, `[postchain][exposure]`, `[postchain][motionblur]`, `[exposure]`.
- **full SMAA 1x (§5.7)** - `GFX/LtePostChain.hpp`/`.cpp` (`SmaaPass`, `SmaaSettings`, `smaaResolveImage`, `smaaResolve`, `smaaAreaTexels`, `smaaSearchTexels`), `GFX/LteSmaaTableData.inc`, `Shaders/smaa_common.hlsl`, `Shaders/smaa_edge.comp.hlsl`, `Shaders/smaa_weights.comp.hlsl`, `Shaders/smaa.comp.hlsl` - `[smaa]`, `[postchain]`, `[shader][embedded]`.
- **IBL GPU prefilter and multi-scattering atmosphere (§5.2, §5.9)** - `GFX/LteIblPrefilter.hpp`/`.cpp` (`IblPrefilterPass`, `IblPrefilterSettings`), `Shaders/ibl_common.hlsl`, `Shaders/ibl_irradiance.comp.hlsl`, `Shaders/ibl_prefilter.comp.hlsl`, `Shaders/ibl_brdf.comp.hlsl`, `GFX/LteForwardPass.*` (`setEnvironmentIbl` array bindings), `Material/LteAtmosphere.*` - `[ibl][prefilter]`, `[forwardpass]`, `[atmosphere]`, `[shader][embedded]`.
- **instancing, large worlds (§5.8)** - `GFX/LteInstancing.hpp` (`InstanceRecord`, `InstanceBuffer`, `FloatingOrigin`), `GFX/LteForwardPass.*` + `lambert_instanced.vert.hlsl`, `GFX/LteShadowMap.*` (`ShadowPass::createInstanced`) + `shadow_instanced.vert.hlsl` + shared `instance_common.hlsl`, `Asset/LteGltfIO.hpp` (`GltfNode::instancing`) - `[instancing]`, `[vertexformat]`, `[format][vulkan]`, `[forwardpass][instancing]`, `[shadow][instanced]`, `[gltf][instancing]`, `[instancing][largeworld]`, `[world][large]`.
- **GPU-driven draws, chunked grass (§5.8)** - `GFX/LteGpuCulling.*`, `GFX/LteGrass.*` - `[culling][gpu]`, `[elvavena][frustum]`, `[grass][scatter]`, `[grass][cull]`, `[grass][lod]`, `[grass][wind]`, `[grass][mesh]`, `[grass][pass]`, `[grass][compact]`, `[grass][shadow]`.
- **3D picking and selection outline (§5.8)** - `Lib/Elvavena/Util/Math/ElvRay.hpp`, `GFX/LteOutlinePass.hpp` (`OutlinePass`, `outlineMaskEdge`/`outlinePixel`, `outline.frag`/`outline.comp`), `HdrChainDescription::outlineEnabled`/`HdrChain::outline()`, Sandbox `GltfSceneView::pick`/`select` - `[ray][picking]`, `[ray][picking][outline]`, `[outline][pass]`, `[outline][shader]`, `[postchain][outline]`.
- **sky and environment (§5.9)** - `Material/LteAtmosphere.hpp`, `GFX/LteSkybox.hpp` - `[atmosphere]`, `[ibl]`.
- **water (§5.9)** - `GFX/LteOcean.*`, `GFX/LteWaterPass.*`, `Material/LteWater.hpp` - `[ocean]`, `[ocean][fft]`, `[ocean][spectrum]`, `[ocean][assemble]`, `[ocean][pass]`, `[ocean][foam]`, `[ocean][material]`, `[ocean][water]`, `[elvavena][fft]`, `[reflection][ssr]`.
- **decals, detail (§5.10)** - `GFX/LteDecals.hpp`, `GFX/LteDecalMeshPass.hpp`, `GFX/LteDetail.hpp`, `lambert.frag.hlsl` - `[decals][clip]`, `[detail][material]`, `[detail][surface]`, `[detail][forwardpass]`.
- **portals, mirrors (§5.10)** - `GFX/LteReflection.hpp`/`.cpp` (`PortalChildView`, `buildPortalViews`, `buildPortalPairViews`, `portalClipViewProjection`, `portalViewFrustum`, `portalBoundsVisible`, `PortalViewTargets`), `GFX/LtePortalConsumer.hpp`/`.cpp` (`isMirrorSurface`, `portalSurfaceFromMaterial`, `bindPortalConsumers`, `cullPortalScene`, `recordPortalChildViews`, `PortalChildPass`), `GFX/LteForwardPass.*` (`portalChildFrame`) - `[portal][mirror]`, `[portal][teleport][targets]`, `[portal][clip][cull]`, `[portal][targets][record]`, `[portal][material]`, `[portal][consumer][forward]`.
- **occlusion culling, occluder pass (§5.11)** - `GFX/LteOcclusion.hpp` (`HierarchicalDepthBuffer`, `OcclusionGate`, `cullBoxes` gate and verdict overloads, `QueryOcclusionGate`), `GFX/LteOccluderPass.hpp`, `GFX/LteHiZTrace.hpp` (`traceHiZ`, `HiZTracePass`, `HiZOcclusionConsumer`) - `[lotte][occlusion]`, `[occlusion][query][occluder]`, `[occlusion][hiztrace]`, `[occlusion][flare]`, `[portal][consumer][forward]`.
- **procedural materials, terrain, icon compute (§5.10)** - `GFX/LteProceduralMaterialTextures.*`, `Procedural/LteMaterialGpu.*`, `Procedural/LteIconGpuRenderer.*` - `[procedural]`, `[procedural][materials]`, `[procedural][materials][terrain]`, `[procedural][icon][gpu]`.

**The Sandbox** exposes the optional stages as config keys and headless capture templates in
`Sandbox/scripts`: `bProceduralMaterial`/`sProceduralRecipe=terrain`/`uProceduralSize`,
`bIconCompute`/`sIconStyle`/`uIconSize`, `bDof`, `bWboit`, `bGrass` (`gpu-grass.json`), `bWater`
(`gpu-water.json`), `bMotionBlur` (`gpu-motionblur.json`), `bFog` (`gpu-fog.json`), `bProbes`
(`gpu-probes.json`), `bInstanced` (`gpu-instancing.json`, `sScene=SimpleInstancing`) and the
tessellation template (`gpu-tessellation.json`).

**Not on this list, on purpose.** Hardware ray tracing, mesh shaders and tessellation-as-a-feature
are refused or deferred in §8 with the reason, and §6 records the rest of the era table. A rejected
technique gets no seam, because a seam is a promise that someone will implement it.

**The rule this section follows** is §1's: a header states a contract someone implements, and a
test sees it.

## 11. Remaining integration gaps (pickup list)

§10.1 **is** the pickup list. This section is kept as a pointer so references to "§11" stay
trivially valid: a card that closes an item deletes its row from §10.1 (and updates the §10.2 line,
the §5 bullet and the header's `@section …_reuse` table), rather than adding a second list here.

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
- `Lib/Lotte/GFX/LteClipSpaceConventions.hpp`, `Lib/Lotte/GFX/LteLightClusters.hpp`,
  `Lib/Lotte/GFX/LteMeshData.hpp`, `Lib/Lotte/GFX/LteMeshUpload.hpp`,
  `Lib/Lotte/GFX/LteSkinPalette.hpp`, `Lib/Lotte/Material/LteMaterialModel.hpp` — the inventory of §2.
- `Lib/Lotte/GFX/LtePostChain.hpp` — the tier-2 chain (§5.7, §7.5): bloom, the tonemap composite it
  reuses from `LteColorGrading`, the AA resolve and the four-pass plan.
- `Lib/Lotte/GFX/LteShadowMap.hpp` — the directional shadow map (§5.3): the light camera, the bilinear-weighted PCF
  reference, the depth-only pass and the frame-block half the forward shader samples.
- `UnitTests/tests/graphics/PostChainTests.cpp`, `UnitTests/tests/graphics/ShadowMapTests.cpp` — the executable
  specifications of the two above.
- `Lib/Kaldi/KaldiOperation.hpp` — the render-pass, barrier, draw and texture vocabulary the HAL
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
