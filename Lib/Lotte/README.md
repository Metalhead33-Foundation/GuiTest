\page mod_lotte Lotte

# Lotte

![Mascot](Lotte.jpg)

Lotte is the higher-level graphics and GUI library of MhLib. It sits on top of Kaldi
(the graphics HAL) and Euphemy (assets, images, text-adjacent I/O), and owns renderer-facing
integration so Euphemy stays independent of Kaldi.

**Status: implemented (with deferred platform/optional items).** Lotte owns the Kaldi bridge
types, CPU-to-GPU asset streaming, FontPacker-compatible font/vector formats (`WODF` v1-5,
`WODI`), canonical binary records (`.lmesh`, `.lmodel`, `.lskel`, `.lskin`, `.lmorph`,
`.lanim`, `.lvis`, `.lvmap`, `.lss`, `.lprobe`, `.lfog`, `.lsky`), the rich-text pipeline
(MML/CSS, HarfBuzz shaping, SheenBidi, libunibreak, scissor clipping, LRU glyph-atlas
eviction), procedural/icon CPU+GPU passes, and a full 3D, scene, and GUI stack:

- **3D rendering and frame graph:** PBR Cook-Torrance forward pass and Tier-5 clustered
  deferred pass, `FrameGraphExecutor`, CSM/spot/point/PCSS/VSM shadows, HDR post chain
  (bloom, grading/CLUT, SMAA/FXAA/TAA, SSAO/HBAO/SAO/GTAO, SSR, transmission, WBOIT, froxel
  fog, DOF/bokeh, motion blur, god rays, lens flare, auto exposure, outline, MSAA resolve),
  GPU skinning/morph/instancing, FFT ocean, chunked grass, particles, Bézier tessellation,
  2D/3D radiance cascades, and 3D debug draw.
- **Scene graph:** double-precision transforms with `FloatingOrigin`, culling, picking,
  animation, skinning, pose blending/IK, async paging/streaming, terrain, particles, volumes,
  and editor manipulators.
- **GUI:** concrete control suite, dock/anchor/flow/table/grid/form layouts,
  item/proxy/selection/property models, themes/CSS/contrast/DPI scaling, focus router with
  gamepad navigation, accessibility contracts, and declarative `.lgui` layouts.

## Build and consumption

| Item | Value |
|---|---|
| CMake target | `Lotte` (`MhLib::Lotte`, `SHARED`, C++20, no Qt) |
| Export macro | `MH_LOTTE_EXPORT` while building, `MH_LOTTE_API` for consumers |
| Consumer link | `target_link_libraries(<app> PRIVATE MhLib::Lotte)` |
| Dependencies | Elvavena, Euphemy, Kaldi headers (header-only via `Kaldi.pri`; do not link `-lKaldi`), GLM, utfcpp, HarfBuzz, libunibreak, vendored SheenBidi (`extern/sheenbidi.pri`), and optional libcss (`extern/netsurf`). Importers live in `Plugins/`; shader modules are embedded at build time by `ShaderGen` |

Compiled sources live across `Asset/`, `Conf/`, `GFX/`, `Gui/{Access,Controls,Core,Models}/`,
`Material/`, `Procedural/`, `Scene/`, `Text/`, and `VectorGraphic/`, plus build-generated
`LotteShaders.cpp`. `Lotte.pro` is the authoritative file list; regenerate Makefiles from a
shadow directory under `build/` via `/usr/bin/qmake6`.

## Shaders

Lotte ships no shader compiler. At build time, `ShaderGen` reads `Shaders/shaders.manifest`
(154 manifest entries across 180 `.hlsl` files and 1 `.wgsl` file; HLSL is primary), compiles
each entry to Vulkan SPIR-V 1.0 (`dxc` for HLSL, `naga` for WGSL), validates and optimizes
with SPIRV-Tools / `spirv-opt -O`, and emits `LotteShaders.cpp` in the build tree. At run
time, `Gfx::embeddedShader(name)` returns the embedded word span; Vulkan consumes it
directly and GL/GLES/D3D11/D3D12 cross-compile via SPIRV-Cross. See \ref doc_shaders and
\ref doc_offline_shaders for authoring rules, validation, statistics, and policy.

## Implemented

Three importer/recipe families moved to `Plugins/` and are no longer linked by `Lotte.pro`:
\ref mod_gltf, \ref mod_assimp, and \ref mod_procedural. All 243 headers under `Lib/Lotte/`
are indexed below by directory.

### Core, `Conf/`, `Asset/`, and `VectorGraphic/` (14 headers)

| Header | Contents |
|---|---|
| `LotteLib.hpp` | Export macro header defining `MH_LOTTE_API` for library builds and consumers. |
| `LteKld.hpp` | Lotte PMR-allocator type aliases over Kaldi `CommandDispatcher` and `oop_detail` RAII proxies. |
| `Conf/LteBackendConfig.hpp` | Bridge between `Kld::ConfigProvider` and `Euph::Conf::Configuration` `.ini` files with clamped apply. |
| `Asset/LteAnimationMetadata.hpp` | Format-neutral animation notify tracks, trigger advancement, and mesh LOD/tag metadata helpers. |
| `Asset/LteClipFormat.hpp` | `.lanim` (`LANM` v1.0) clip binary codec for named transform tracks and animation notifies. |
| `Asset/LteGpuAssetStreamer.hpp` | CPU-to-GPU upload and eviction scheduler bridging Euphemy `ResourceRegistry` to Kaldi batches. |
| `Asset/LteModelFormat.hpp` | `.lmodel` (`LMDL` v1.0) transform-free descriptor pairing `.lmesh` LODs, `.lss` slots, and rig refs. |
| `Asset/LteMorphFormat.hpp` | `.lmorph` (`LMRF` v1.0) binary codec storing dense named morph-target deltas and weight ranges. |
| `Asset/LteRecordFormat.hpp` | Shared binary framing header, status codes, and validation limits for canonical asset records. |
| `Asset/LteSkeletonFormat.hpp` | `.lskel` (`LSKL` v1.0) binary codec for master skeleton names, hierarchy, rest pose, and anchors. |
| `Asset/LteSkinFormat.hpp` | `.lskin` (`LSKN` v1.0) binary codec storing joint index spaces, inverse bind matrices, and identity. |
| `Asset/LteVisemeFormat.hpp` | `.lvis` (frozen v1.0) binary codec for speech viseme tracks and runtime morph expansion rules. |
| `Asset/LteVisemeMap.hpp` | `.lvmap` text map translating viseme names into per-rig morph target weights for speech playback. |
| `VectorGraphic/LteStoredVectorImage.hpp` | FontPacker-compatible `WODI` stored vector-image container with mip payloads and stream I/O wrappers. |

### `GFX/` (76 headers)

| Header | Contents |
|---|---|
| `GFX/LteAutoExposure.hpp` | Histogram auto exposure CPU reference and two-stage log-luminance/adaptation compute passes. |
| `GFX/LteBezier.hpp` | Bicubic Bézier patch topology, adaptive view-distance tessellation, and displacement helpers. |
| `GFX/LteBlur.hpp` | Separable box and Gaussian blur CPU reference plus ping-pong `blur.comp` compute pass. |
| `GFX/LteBokehDof.hpp` | Near/far split-CoC bokeh depth-of-field CPU reference and gather compute pass. |
| `GFX/LteCamera.hpp` | Camera view/projection pair via `ClipSpaceConventions`, frustum builder, jitter, and picking rays. |
| `GFX/LteClipSpaceConventions.hpp` | Backend-specific clip-space y-axis, depth range, winding, and viewport rectangle resolver. |
| `GFX/LteClusterPass.hpp` | GPU 16x8x24 clustered light-assignment compute pass owning counts, indices, and light buffers. |
| `GFX/LteColorGrading.hpp` | Exposure, tonemapping, 3D CLUT, ordered/blue-noise dither, grain, and grading composite pass. |
| `GFX/LteDebugDraw.hpp` | Immediate 3D debug wireframe/label buffer and depth-tested/overlay `OpDrawLines` render pass. |
| `GFX/LteDecalMeshPass.hpp` | GPU mesh-decal pass drawing clipped material-batched decal triangles with queue/depth control. |
| `GFX/LteDecals.hpp` | Projected decal CPU local-space clipping, material binding, and bounded fullscreen decal pass. |
| `GFX/LteDeferredDetail.hpp` | Shared detail and macro resolve contract for deferred and G-buffer material shading paths. |
| `GFX/LteDeferredPass.hpp` | Tier-5 clustered deferred 4-MRT G-buffer, compute lighting pass, and WBOIT composition. |
| `GFX/LteDepthHierarchy.hpp` | GPU two-channel nearest/farthest Hi-Z depth pyramid and reduction pass for culling and tracing. |
| `GFX/LteDofPass.hpp` | Bounded depth-of-field CPU reference and fullscreen compute pass built on `circleOfConfusion`. |
| `GFX/LteDualKawase.hpp` | Dual-Kawase down/up blur CPU reference and multi-level `dual_kawase.comp` compute pass. |
| `GFX/LteEmbeddedShader.hpp` | Lookup table API for offline-compiled embedded SPIR-V shader modules generated by `ShaderGen`. |
| `GFX/LteFlares.hpp` | Screen-space lens-flare projection, edge fade, attenuation, and Hi-Z occlusion resolution. |
| `GFX/LteForwardPass.hpp` | PBR/Lambert forward renderer (5-MRT, shadows, IBL, LTC, probes, instancing, skinning), `PreparedBatch`, and tight `recordGraphBatch`. |
| `GFX/LteFrameGraph.hpp` | Abstract frame-graph seam and `LinearFrameGraph` scheduler with barriers, aliasing, and culling. |
| `GFX/LteFrameGraphExecutor.hpp` | Executes compiled `LinearFrameGraph` plans into `Kld::GfxOp` streams with pooled transients. |
| `GFX/LteFroxelFog.hpp` | Volumetric fog CPU reference, cluster-aligned 3D froxel volume, and fullscreen composite pass. |
| `GFX/LteGodRays.hpp` | Screen-space radial light shafts (crepuscular rays) bright pass and additive compute composite. |
| `GFX/LteGpuCulling.hpp` | GPU-driven frustum/distance culling CPU reference, compute pass, and indirect draw recorder. |
| `GFX/LteGraphMaterial.hpp` | Runtime bridge compiling `SpirvAsm` graphs into `Pipeline`, tight bindings, cache, and `DeferredPass` instances. |
| `GFX/LteGrass.hpp` | Chunked GPU-culled grass field with scatter compute, compaction, wind, LOD, and shadow draw. |
| `GFX/LteHiZTrace.hpp` | Conservative mip-level Hi-Z box occlusion test CPU reference and `hiz_trace.comp` pass. |
| `GFX/LteIblPrefilter.hpp` | GPU IBL preprocessor generating irradiance array, GGX prefiltered mip array, and BRDF LUT. |
| `GFX/LteImageConvert.hpp` | `Rgba8Image` alias over Euphemy `Image2D`, throwing converter wrapper, and `blitOver` helper. |
| `GFX/LteImageDecode.hpp` | Shared decoder dispatching encoded `WODF`/`WODI` image payloads to `Rgba8Image` by format tag. |
| `GFX/LteInstancing.hpp` | Per-instance `RGBA32F` record packing, `InstanceBuffer`, LOD error math, and `FloatingOrigin`. |
| `GFX/LteKaldiContext.hpp` | Runtime `dlopen` loader for a Kaldi backend owning device, `CommandBuffer`, and frame brackets. |
| `GFX/LteLensFlare.hpp` | Image-space lens-flare pass rendering ghosts, halo, and streak over resolved `ScreenFlare` lists. |
| `GFX/LteLightClusters.hpp` | CPU reference scatter loop for the 16x8x24 clustered light-assignment grid and limits. |
| `GFX/LteLod.hpp` | Abstract `LodChain`, `LodMeshChain`, hysteresis `LodSelector`, and vertex-clustering simplifier. |
| `GFX/LteMesh.hpp` | Lightweight mesh wrapper pairing Kaldi vertex/index buffers with attribute draw metadata. |
| `GFX/LteMeshData.hpp` | CPU-side channel-described mesh, interleaved vertices, indices, patch topology, and submeshes. |
| `GFX/LteMeshFormat.hpp` | `.lmesh` deterministic binary codec reading/writing `MeshData` through any `Elv::Io::Device`. |
| `GFX/LteMeshUpload.hpp` | Uploads `MeshData` into Kaldi GPU buffers and records submesh draw ranges and material batches. |
| `GFX/LteMorphTarget.hpp` | CPU morph-target seam holding per-vertex position/normal/tangent deltas and weighted sums. |
| `GFX/LteMorphUpload.hpp` | GPU storage-buffer uploader for morph-target deltas, current weights, and previous weights. |
| `GFX/LteMotionBlurPass.hpp` | Bounded per-pixel motion blur compute pass and velocity pass with dynamic/skinned overlays. |
| `GFX/LteOccluderPass.hpp` | Depth-only GPU occluder triangle pass and readback helper feeding CPU occlusion queries. |
| `GFX/LteOcclusion.hpp` | Conservative `HierarchicalDepthBuffer` CPU pyramid and `QueryOcclusionGate` query table. |
| `GFX/LteOcean.hpp` | FFT ocean JONSWAP/TMA spectrum, radix-2 FFT compute passes, foam diffusion, and CPU references. |
| `GFX/LteOutlinePass.hpp` | Depth-tested selection mask (rigid/instanced/skinned) and edge-detect outline compute composite. |
| `GFX/LteParticles.hpp` | GPU particle pool CPU reference, compute update dispatch, and indirect billboard draw seam. |
| `GFX/LtePingPong.hpp` | Double-buffered `PingPong` helper and factory utilities for multi-pass image effects. |
| `GFX/LtePipeline.hpp` | Owning `ShaderBinary` SPIR-V wrapper and `Pipeline` descriptor container with no compiler. |
| `GFX/LtePipelineCache.hpp` | Content-keyed `GraphicsPipelineCache`, `RenderStateCache`, and state-baked `MaterialPipelineCache`. |
| `GFX/LtePortalConsumer.hpp` | Resolves mirror/portal materials to `PerDepth`/`PerView` child-view targets and drives culling. |
| `GFX/LtePostChain.hpp` | `RGBA16F` HDR chain with configurable `sceneDepthFormat` orchestrating AO, transmission, WBOIT, fog, TAA, DOF, bloom, grade, AA. |
| `GFX/LteProbeUpdate.hpp` | Multi-bounce irradiance probe fill CPU reference and compute dispatch updating `IrradianceProbeGrid`. |
| `GFX/LteRadianceCascades.hpp` | 2D/3D radiance cascade algebra, ladder, CPU references, temporal blend, producer, and passes. |
| `GFX/LteReflection.hpp` | Planar reflection, proper rigid `portalTransform`, optional depth-stencil `PortalViewTargets`, and Hi-Z SSR pass. |
| `GFX/LteRenderStateCache.hpp` | Thin compatibility include forwarding to `RenderStateCache` in `GFX/LtePipelineCache.hpp`. |
| `GFX/LteRenderSurface.hpp` | Abstract producer seam exposing a rendered image handle and revision to GUI presenters. |
| `GFX/LteRenderTarget.hpp` | Colour/MRT/depth-stencil/MSAA `RenderTarget`, `RenderPassScope`, independent stencil pass options, and storage targets. |
| `GFX/LteResourceFactory.hpp` | Kaldi handle factory managing payload lifetime retention and backend `ClipSpaceConventions`. |
| `GFX/LteScreenSpace.hpp` | Header-only references for depth/normal sources, SSAO/HBAO/SAO/GTAO, CoC, velocity, and Halton. |
| `GFX/LteScreenSpaceDisplacement.hpp` | Screen Space Displacement (SSD) compute pass displacing G-buffer colour, depth, normal, and ambient. |
| `GFX/LteShadowCascades.hpp` | Texel-snapped cascaded shadow-map split calculation, blend selection, and 3x1 atlas packing. |
| `GFX/LteShadowMap.hpp` | Directional/spot/point shadow map CPU reference, PCF/PCSS/VSM filters, culling, and `ShadowPass`. |
| `GFX/LteShadowStability.hpp` | Deterministic CPU metrics measuring shadow edge flicker, coverage, and temporal stability. |
| `GFX/LteShellPass.hpp` | Instanced shell-layer fur/grass draw recorder (`shell.vert`/`shell.frag`) and shadow extrusion. |
| `GFX/LteSkinPalette.hpp` | Joint matrix and dual-quaternion skinning palettes with SSBO or `RGBA32F` texture upload paths. |
| `GFX/LteSkybox.hpp` | Fullscreen cubemap skybox compute pass with optional atmosphere and 3D sky-view LUT terms. |
| `GFX/LteSsao.hpp` | Normal-oriented GPU SSAO compute pass supporting golden-spiral, HBAO, SAO, and GTAO variants. |
| `GFX/LteTaa.hpp` | Temporal anti-aliasing compute pass reprojecting ping-pong `RGBA16F` history with clamping. |
| `GFX/LteTessellationPass.hpp` | Four-stage GPU Bézier tessellation pass (`bezier.*`) issuing `OpDrawPatches` with LOD levels. |
| `GFX/LteTransmission.hpp` | Bounded Hi-Z screen-space transmission/refraction compute pass with dispersion and Beer-Lambert. |
| `GFX/LteVertexFormat.hpp` | Channel-based vertex layout descriptors shared by importers, mesh formats, and pipelines. |
| `GFX/LteVolume.hpp` | Box-bounded homogeneous volumetric extinction/emission CPU reference and composite pass. |
| `GFX/LteWaterPass.hpp` | Water surface draw recorder binding FFT ocean cascade arrays, sky cube, and reflection target. |
| `GFX/LteWboitPass.hpp` | Weighted-blended and 1-3 layer stochastic OIT emit targets and resolve compute pass. |
| `GFX/LteWorldData.hpp` | Plain CPU models for baked `LightgridField`, `FogVolumeScene`, and scrolling `SkyShell`. |
| `GFX/LteWorldDataFormat.hpp` | Versioned binary codecs and GPU upload helpers for `.lprobe`, `.lfog`, and `.lsky` world data. |
| `GFX/LteWriteableTexture2D.hpp` | CPU-backed RGBA8 texture tracking dirty rectangles and recording row-level Kaldi updates. |

### `Material/` (16 headers)

| Header | Contents |
|---|---|
| `Material/LteAtmosphere.hpp` | Precomputed multi-scattering atmosphere LUT and 3D sky-view LUT CPU reference behind the skybox. |
| `Material/LteDetail.hpp` | Tiling detail-texture and macro-variation blending CPU reference plus procedural detail helpers. |
| `Material/LteEnvironment.hpp` | CPU cubemap irradiance convolution, GGX prefiltering, and split-sum BRDF lookup generation. |
| `Material/LteLegacyOracle.hpp` | CPU test oracle for legacy fixed-function fog, vertex lighting, detail, and lightmap math. |
| `Material/LteLighting.hpp` | Punctual/area light evaluation, IBL sampling interfaces, and irradiance-probe query seams. |
| `Material/LteLtc.hpp` | Linearly-transformed-cosine (LTC) 64x64 area-light table and rectangular specular integral. |
| `Material/LteMaterialModel.hpp` | Unified `MaterialDescription`, PBR parameters, `RenderState` (with `StencilState`), `TextureSlot`, and feature flags. |
| `Material/LteMaterialSurface.hpp` | Surface-layer shading references for clearcoat, sheen, transmission, volume, and anisotropy. |
| `Material/LteProbeGrid.hpp` | Trilinearly sampled L2 spherical-harmonic irradiance probe grid implementing `IrradianceField`. |
| `Material/LteShading.hpp` | Header-only Lambert and Cook-Torrance GGX surface functions, normal mapping, and sRGB helpers. |
| `Material/LteShell.hpp` | Shell-texturing model defining layer height/offset, strand coverage, AO, and LOD parameters. |
| `Material/LteSphericalHarmonics.hpp` | L2 spherical-harmonic irradiance basis (`ShIrradiance`), projection, and directional evaluation. |
| `Material/LteSurfaceScript.hpp` | Quake-style `.lss` surface script parser and canonical writer with legacy switch conversion. |
| `Material/LteTransmission.hpp` | CPU reference for refraction rays, Hi-Z screen-space marching, dispersion, and volume attenuation. |
| `Material/LteTransparency.hpp` | Sorting, object-space hashed-alpha noise, and weighted-blended OIT CPU transparency references. |
| `Material/LteWater.hpp` | CPU reference twins of `water.frag.hlsl` Fresnel, refraction, caustics, and foam formulas. |

### `Scene/` (17 headers)

| Header | Contents |
|---|---|
| `Scene/LteSceneAnimation.hpp` | Transform/visibility track, clip, priority/weight/additive blending, and animation manager seam. |
| `Scene/LteSceneManipulator.hpp` | Interactive transform manipulator gizmo with axis constraints and undo/redo history stack. |
| `Scene/LteSceneNode.hpp` | Backend-neutral scene nodes (group, transform, LOD, switch, mesh, morph, camera, light, physics). |
| `Scene/LteScenePaging.hpp` | Distance- and budget-keyed `ScenePager` managing `SceneProxy` residency and eviction policy. |
| `Scene/LteSceneParticles.hpp` | Scene particle node connecting transforms and bounds to `Gfx::ParticlePool` and `ParticlesPass`. |
| `Scene/LteScenePhysics.hpp` | Minimal embedder physics callback seam; Lotte owns no physics simulation implementation. |
| `Scene/LteScenePicking.hpp` | CPU ray-picking traversal over scene nodes returning hits using `Elv::Util::Ray`. |
| `Scene/LteScenePose.hpp` | Runtime rig pose blending, branch masks, crossfades, root-motion extraction, and analytic IK. |
| `Scene/LteSceneRender.hpp` | Render adapter and `ObjectUniforms` cache translating CPU `SceneDrawList` items to Kaldi draws. |
| `Scene/LteSceneResource.hpp` | Shared CPU-side mesh and material resource records referenced by scene graph mesh nodes. |
| `Scene/LteSceneSkin.hpp` | `SceneSkinNode` composing current and previous `SkinPalette` buffers from joint world transforms. |
| `Scene/LteSceneStreaming.hpp` | Async `StreamingScenePageProvider` wiring `ScenePager` to Euphemy scheduler and GPU streamer. |
| `Scene/LteSceneTerrain.hpp` | Terrain tile hierarchy node driving elevation fields and `TerrainMaterialPass` composition. |
| `Scene/LteSceneTraversal.hpp` | Update, bounds, frustum-cull, and render phase visitors producing a flat `SceneDrawList`. |
| `Scene/LteSceneTypes.hpp` | Shared scene-graph IDs, handles, flags, and small value types used across `Scene/`. |
| `Scene/LteSceneVisibility.hpp` | Anti-portals and a generic 3D sector-portal visibility graph with bounded child-view recursion. |
| `Scene/LteSceneVolume.hpp` | Scene volume node binding axis-aligned homogeneous volumes to `Gfx::VolumePass` recording. |

### `Text/` (17 headers)

| Header | Contents |
|---|---|
| `Text/LteBidi.hpp` | UAX#9 bidirectional level analysis and visual reordering backed by vendored SheenBidi. |
| `Text/LteCssStyle.hpp` | Optional NetSurf `libcss` stylesheet cascade resolving MML element stacks into `TextAttributes`. |
| `Text/LteFontAtlas.hpp` | Lazy multi-page shelf-packed SDF glyph atlas with gutter, dirty uploads, and LRU page eviction. |
| `Text/LteFontFace.hpp` | FontPacker-compatible `WODF` v1-5 font format with HarfBuzz face rebuilding and variation clamping. |
| `Text/LteFontRepository.hpp` | Case-insensitive family/weight face lookup, lazy atlas ownership, and `.wodf` device loaders. |
| `Text/LteFontWeight.hpp` | CSS 100-900 numeric `FontWeight` ladder, clamping, `bolder`/`lighter`, and legacy bold aliasing. |
| `Text/LteHtmlEntities.hpp` | Named (2,124 entries), decimal, and hexadecimal HTML character reference decoder for MML text. |
| `Text/LteMarkupColour.hpp` | Parses web colour names, hex codes, and normalized/byte component lists into RGBA colours. |
| `Text/LteMarkupStack.hpp` | Per-attribute nesting depth counters driving `RichTextProcessor` from nested markup tags. |
| `Text/LteMml.hpp` | BBCode/HTML subset MML parser state machine, `class`/`id` grammar, and CSS observer hook. |
| `Text/LteRichText.hpp` | Buffers UTF-8 character input and merges adjacent styled spans into `TextRun` lists. |
| `Text/LteShaping.hpp` | HarfBuzz shaping over `WODF` v4+ OpenType tables with cross-run context, variations, and BCP-47. |
| `Text/LteTextAttributes.hpp` | Style attributes (colour, family, size, weight, flags, language, direction) and `TextRun` type. |
| `Text/LteTextLayout.hpp` | Glyph placement, cross-run shaping/kerning, bidi order, greedy wrapping, and decoration segments. |
| `Text/LteTextRenderer.hpp` | SDF/MSDF/MSDFA renderer batching per `(atlas page, scissor)` with nested clip stack and weight. |
| `Text/LteUtf.hpp` | UTF-8 to/from UTF-32 conversion over utfcpp replacing invalid sequences with U+FFFD. |
| `Text/LteWordBreak.hpp` | UAX#29 word and UAX#14 line break queries via libunibreak/SheenBidi plus dictionary seam. |

### `Procedural/` (14 headers)

| Header | Contents |
|---|---|
| `Procedural/LteAtlasAllocator.hpp` | Runtime dynamic atlas allocation policies plus UV, mip-gutter, and power-of-two sizing rules. |
| `Procedural/LteGuiAtlas.hpp` | Seeded widget-skin atlas builder emitting enum-keyed manifests from shape and material recipes. |
| `Procedural/LteGuiAtlasParts.hpp` | Enum vocabulary naming generated GUI atlas parts without pulling in the SDF/canvas stack. |
| `Procedural/LteGuiMaterials.hpp` | Procedural stone, steel, gold, gem, and parchment material painters used by themed GUI atlases. |
| `Procedural/LteIconGlyphs.hpp` | Stock symbolic vector glyph library that icon layers can cut, stamp, or combine procedurally. |
| `Procedural/LteIconGpu.hpp` | Bounded compute port of SDF rasterization and icon face painting paired with CPU references. |
| `Procedural/LteIconGpuRenderer.hpp` | Full compute icon compositor supporting stacks, shadows, glow, material fills, and stone cube. |
| `Procedural/LteIconRenderer.hpp` | Renders stacked SDF/MSDFA icon layers, themed palettes, materials, and name-keyed icon atlases. |
| `Procedural/LteIconSdf.hpp` | Padded SDF/MSDFA icon payload container, analytic rasterizer, and `WODI` import/export bridges. |
| `Procedural/LteMaterialGpu.hpp` | Fixed 144-byte packed procedural-material uniform block and compute evaluation/upload passes. |
| `Procedural/LteRectPacking.hpp` | Offline 2D rectangle bin packer implementing multiple classic packing heuristics under one API. |
| `Procedural/LteSdf.hpp` | 2D signed-distance-field primitives, boolean ops, offsetting, and roughening shape algebra. |
| `Procedural/LteShelfPack.hpp` | Shared shelf rectangle packer used by both procedural widget and icon atlas builders. |
| `Procedural/LteSurfaceCanvas.hpp` | Layered albedo+height software canvas with a single deferred lighting pass for GUI art synthesis. |

### `Gui/Core/` (43 headers)

| Header | Contents |
|---|---|
| `Gui/Core/LteAnchorPanel.hpp` | Container pinning children to chosen parent edges and stretching along anchored axes. |
| `Gui/Core/LteApplicationContext.hpp` | Host-owned GUI loop state managing idle callbacks, `TimerQueue`, exit requests, and exit hooks. |
| `Gui/Core/LteControlPaint.hpp` | Shared low-level widget painting helpers such as dotted quad-emitted focus-ring rectangles. |
| `Gui/Core/LteCursor.hpp` | Nine-anchor, alpha-crawlable 2D/3D cursor with metadata parsers and model draw helpers. |
| `Gui/Core/LteDataObject.hpp` | Multi-format clipboard/drag payload container and `ClipboardBackend`/`MemoryClipboardBackend`. |
| `Gui/Core/LteDockPanel.hpp` | Edge-docking layout container placing ordered children against remaining rectangle sides. |
| `Gui/Core/LteDpiScale.hpp` | Display and accessibility text scale at 96 dpi with deterministic pixel rounding helpers. |
| `Gui/Core/LteDragDrop.hpp` | Drag-and-drop session manager resolving allowed effects, hover targets, and drag images. |
| `Gui/Core/LteFlowLayout.hpp` | Wrapping horizontal strip container laying children left-to-right into successive rows. |
| `Gui/Core/LteFocusRouter.hpp` | Keyboard focus owner handling Tab traversal and gamepad/D-pad spatial focus navigation. |
| `Gui/Core/LteFormHost.hpp` | Scene-level modal form stack, nested modal loop coordination, and message filter host. |
| `Gui/Core/LteGuiLayoutFormat.hpp` | Declarative `.lgui` control-layout model, big-endian binary and text codecs, and instantiator. |
| `Gui/Core/LteGuiRenderCache.hpp` | CPU-side geometry batch buffers recording coloured/textured indexed Kaldi draw commands. |
| `Gui/Core/LteGuiRenderable.hpp` | Abstract render-tree node providing z-index accumulation, child traversal, and render-list hooks. |
| `Gui/Core/LteGuiRenderer.hpp` | Backend-neutral GUI draw-command vocabulary, clip-stack contract, and renderer interface. |
| `Gui/Core/LteGuiRootNode.hpp` | Owning root node holding top-level `Renderable` children for a GUI scene graph. |
| `Gui/Core/LteGuiVertex.hpp` | Header-only coloured and textured GUI vertex structs and their Kaldi vertex descriptors. |
| `Gui/Core/LteGuiViewport.hpp` | Resolution-independent virtual canvas mapping logical coordinates onto physical window size. |
| `Gui/Core/LteKaldiGuiRenderer.hpp` | Concrete `GuiRenderer` emitting embedded-shader Kaldi batches with nested scissor clipping. |
| `Gui/Core/LteKeyEvent.hpp` | Backend-neutral keyboard codes, modifiers, and event payload decoupled from window libraries. |
| `Gui/Core/LteLabelEdit.hpp` | Shared UTF-8 edit-buffer and caret state for in-place label editing in list and tree views. |
| `Gui/Core/LteLayout.hpp` | Shared `DockStyle`, `Anchor`, and margin edge vocabulary referenced by widgets and containers. |
| `Gui/Core/LteLayoutPanel.hpp` | General layout container reading per-child dock and anchor properties from an ordered list. |
| `Gui/Core/LteLayoutPass.hpp` | Recursive `layoutTree()` traversal invoking container layout passes across a render tree. |
| `Gui/Core/LteLayoutTransaction.hpp` | Scoped layout-suspension guard coalescing multiple property edits into one relayout pass. |
| `Gui/Core/LteMessageFilter.hpp` | Pre-dispatch global message filter chain letting hosts intercept input before form routing. |
| `Gui/Core/LtePropertyModel.hpp` | Non-reflective typed property descriptors, category ordering, validation, and change signals. |
| `Gui/Core/LtePropertyTransaction.hpp` | Undo/redo transaction stack recording and grouping validated `PropertyModel` writes. |
| `Gui/Core/LteRangeValue.hpp` | Clamp, step, and snap value model shared by sliders, dials, scroll bars, and progress bars. |
| `Gui/Core/LteSkinDraw.hpp` | Nine-slice themed skin drawing helper preserving corner and border dimensions at any size. |
| `Gui/Core/LteTableLayout.hpp` | Grid layout container supporting explicit cells, row/column spans, and growing track sizes. |
| `Gui/Core/LteTextMeasureCache.hpp` | Bounded cache sitting in front of a host-supplied text-measurement callback. |
| `Gui/Core/LteTexturedWidget.hpp` | Display-only widget selecting atlas UV rectangles from its interaction-state bitmask. |
| `Gui/Core/LteTheme.hpp` | Abstract `Theme`, `ThemeSkin`, and `ThemeMetrics` contract styling windows and controls. |
| `Gui/Core/LteThemeColorScheme.hpp` | Classic/System/Dark colour modes, high-contrast flags, and resolved appearance tokens. |
| `Gui/Core/LteThemeContrast.hpp` | WCAG contrast ratio math and foreground colour solver repairing unreadable theme pairings. |
| `Gui/Core/LteThemeCss.hpp` | Resolves a theme's CSS declaration block into text styles, metrics, and atlas recipe hints. |
| `Gui/Core/LteThemeDefinition.hpp` | Serializable data form of a theme holding atlases, per-element skins, styles, and metrics. |
| `Gui/Core/LteThemeRecipe.hpp` | Procedural GUI generation recipe describing shapes and materials for each themed element. |
| `Gui/Core/LteTimer.hpp` | Deterministic clock-driven `TimerQueue` firing one-shot and repeating callbacks without threads. |
| `Gui/Core/LteUiDispatcher.hpp` | Thread-safe UI-thread work queue with `invokeAsync` futures and `std::stop_source` cancel. |
| `Gui/Core/LteValidation.hpp` | Field validation results, regex/script rule registry, and focus-leave validation policy. |
| `Gui/Core/LteWidget.hpp` | Abstract widget base owning state flags, geometry, visibility, signals, and layout hooks. |

### `Gui/Controls/` (39 headers)

| Header | Contents |
|---|---|
| `Gui/Controls/LteAbstractSlider.hpp` | Base range control owning `RangeValue`, clamping, and value-changed signal for slider/dial. |
| `Gui/Controls/LteAssetPicker.hpp` | Filterable `ListBox` browser displaying asset id, display name, type, and preview path. |
| `Gui/Controls/LteAutoComplete.hpp` | Text-field completion with history/filesystem candidate sources, drop-down, and inline append. |
| `Gui/Controls/LteButton.hpp` | `AbstractButton` interaction state machine and standard themed push `Button` control. |
| `Gui/Controls/LteCheckBox.hpp` | `CheckBox`, `RadioButton`, and exclusive `RadioGroup` controls built from button primitives. |
| `Gui/Controls/LteCheckState.hpp` | Three-state check enumeration shared by check boxes, checked list boxes, and tree rows. |
| `Gui/Controls/LteCheckedListBox.hpp` | `ListBox` subclass rendering a three-state check mark alongside each selectable text row. |
| `Gui/Controls/LteComboBox.hpp` | Header button with popup drop-down list and optional editable free-text entry mode. |
| `Gui/Controls/LteDial.hpp` | Rotary range control mapping pointer angle around its centre onto a `RangeValue`. |
| `Gui/Controls/LteDialog.hpp` | Modal-style box combining a `GroupBox` frame, message text, and standard result button row. |
| `Gui/Controls/LteErrorProvider.hpp` | Per-widget validation error store driving blinking error indicators, tooltips, and access. |
| `Gui/Controls/LteFormValidator.hpp` | Coordinates field validation rules, focus-leave blocking policy, and `ErrorProvider` output. |
| `Gui/Controls/LteGrid.hpp` | Virtual cell-addressable table control over `AbstractItemModel` with decorations and access. |
| `Gui/Controls/LteGroupBox.hpp` | Titled container frame owning child nodes with optional equal-column grid/form placement. |
| `Gui/Controls/LteLabel.hpp` | Display leaf rendering a solid colour, texture region, or styled text line. |
| `Gui/Controls/LteLabelAnimation.hpp` | Branching state-and-transition frame animation graph driving one textured `Label`. |
| `Gui/Controls/LteListBox.hpp` | Scrollable keyboard-driven text list with single current row and viewport management. |
| `Gui/Controls/LteListView.hpp` | Multi-column list with header strip, per-column widths, incremental search, and label edit. |
| `Gui/Controls/LteLoadingScreen.hpp` | Full-window loading overlay composing a card, title, status line, progress bar, and percent. |
| `Gui/Controls/LteMenu.hpp` | Menu bar and recursive popup menus supporting separators, icons, shortcuts, and merging. |
| `Gui/Controls/LteMenuCommandRouter.hpp` | Indirection mapping stable menu command strings to application handlers across merges. |
| `Gui/Controls/LteMenuMergeCoordinator.hpp` | Scene-owned policy re-merging contributor menus into a base menu on structure changes. |
| `Gui/Controls/LtePopupHost.hpp` | Top-level overlay host rendering drop-downs and menus outside their owner's clip bounds. |
| `Gui/Controls/LteProgressBar.hpp` | Display-only completion bar painting a track, fill rectangle, and clamped fraction. |
| `Gui/Controls/LtePropertyGrid.hpp` | `ListBox`-based inspector over `PropertyModel` with categories, transactions, and editing. |
| `Gui/Controls/LteScrollArea.hpp` | Clipped viewport container over a larger content canvas paired with horizontal/vertical bars. |
| `Gui/Controls/LteScrollBar.hpp` | Groove-and-thumb scroll bar supporting thumb drag, track paging, and accessibility roles. |
| `Gui/Controls/LteSlider.hpp` | Continuous linear range widget combining themed track, draggable thumb, and value signal. |
| `Gui/Controls/LteSpinBox.hpp` | Composite numeric editor pairing a text field and step buttons over type-erased bounds. |
| `Gui/Controls/LteSplitter.hpp` | Two-pane container separated by a draggable divider resizing sibling panes interactively. |
| `Gui/Controls/LteTabber.hpp` | Tab strip built from a `RadioGroup` switching visibility across one page container per tab. |
| `Gui/Controls/LteTextArea.hpp` | Multi-line wrapped, scrollable editable text area composing `TextInput` with undo/redo. |
| `Gui/Controls/LteTextInput.hpp` | Editable UTF-8 text field with caret, selection, IME composition, undo/redo, and clipboard. |
| `Gui/Controls/LteTextureView.hpp` | Display-only leaf presenting a `RenderSurface` or `GuiTextureBinding` inside a widget rect. |
| `Gui/Controls/LteToolTip.hpp` | Timed non-interactive hint overlay tracking the hovered widget outside popup capture. |
| `Gui/Controls/LteTreeModelAdapter.hpp` | Adapts a hierarchical `AbstractItemModel` into `TreeNode` roots consumed by `TreeView`. |
| `Gui/Controls/LteTreeView.hpp` | Hierarchical list reusing `ListBox` mechanics with expand/collapse and in-place label edit. |
| `Gui/Controls/LteWidgetAnimation.hpp` | State graph animating multiple labels and arbitrary callbacks together for HUD sequences. |
| `Gui/Controls/LteWindowFrame.hpp` | Movable, resizable in-canvas floating panel with title bar, close button, and clipped body. |

### `Gui/Models/` (6 headers)

| Header | Contents |
|---|---|
| `Gui/Models/LteBinding.hpp` | Change-notifying string list, currency manager, and scalar two-way data-binding helpers. |
| `Gui/Models/LteHierarchicalSelection.hpp` | `ItemIndex` selection set and parent-chain scope tailored to tree-shaped item models. |
| `Gui/Models/LteItemModel.hpp` | Qt-free model/index/role vocabulary shared by list, table, tree, and combo controls. |
| `Gui/Models/LteProxyModel.hpp` | Base index-mapping proxy model and concrete sort/filter proxy for item views. |
| `Gui/Models/LteSelectionModel.hpp` | Shared row-selection set decoupled from individual list-view scrolling and current row. |
| `Gui/Models/LteSelectionScope.hpp` | Preserves row selection against source items when a proxy model sorts or filters rows. |

### `Gui/Access/` (1 header)

| Header | Contents |
|---|---|
| `Gui/Access/LteAccessible.hpp` | Assistive-technology role, state, snapshot, and notification contract implemented by widgets. |

## Key conventions and boundaries

- **Backend conventions are not a caller concern.** `Gfx::ClipSpaceConventions` resolves
  y-axis orientation, `[0, 1]` depth projection, front-face winding, and top-left-to-HAL
  viewport/scissor rectangles once per device via `ResourceFactory::conventions()`.
- **Plugins own importers and procedural recipes.** glTF 2.0 (\ref mod_gltf), Assimp
  (\ref mod_assimp), and procedural-material recipe evaluation (\ref mod_procedural) stay out
  of `Lib/Lotte/`; JSON/YAML loaders live in `Sandbox/` (for example `CursorJson`,
  `IconSetJson`).
- **One material model and one font container.** `MaterialDescription` (`.lss` / glTF) is the
  single PBR model; `WODF` v1-5 and `WODI` serialize deterministically through
  `Elv::Io::DataStream` and `Elv::Io::System`/`Device`.
- **Variable-font and sampler limits.** `WODF` v5 variation axes move HarfBuzz metrics and
  features via `hb_font_set_variations()`, while stored SDF glyph bitmaps stay at the
  rasterized instance. `ForwardPass` packs 32 sampled textures (the GL profile limit) and
  16 sampler slots (the D3D11/12 limit) using 3x1 cascade, 2x2 spot, and 6x4 point atlases.
- **Explicitly refused renderer features.** Hardware ray tracing, mesh shaders,
  bindless/descriptor indexing, variable-rate shading, volumetric 3D-texture GI, and stereo
  rendering remain excluded to preserve the five-target baseline (`KaldiVK` 1.0, GL 4.3/4.5,
  GLES 3.2, D3D11 SM 5.0, D3D12); see `docs/graphics/RENDERING_ROADMAP.md` §8.
- **NaN and LTC limits.** `Material::normalizeOr` guards directions before `saturate`
  (`clamp01(NaN)` stays NaN in CPU references); the 64x64 Heitz LTC table covers isotropic
  GGX only without area-light shadows/SSAO.
- **Cursor origin rules.** Anchored corner/edge/center crawls (`Diagonal`, `Vertical`,
  `Horizontal`, `Radial`) stop at the first opaque pixel center (`x + 0.5`, `y + 0.5`).
- **Custom precompiled shaders (`Gfx::ShaderLibrary`).** `GFX/LteShaderLibrary.hpp` resolves
  precompiled SPIR-V modules in strict order (in-memory overrides, game-embedded `EmbeddedShader`
  tables, mounted `Elv::Io::System` directories such as `PhysFS::System`, and built-in
  `embeddedShaders()`), integrated across `SurfaceScript` / `MaterialDescription`
  (`CustomShaderSpec`), `ForwardPass`, `SceneRenderCache`, `DeferredPass`, `WboitPass`,
  `ParticlesPass`, `KaldiGuiRenderer`, and `TextRenderer`. No runtime shader compiler is linked.
- **Rendering roadmap ownership.** Closed tier 0-5 features and §10.1 items live in
  `docs/graphics/RENDERING_ROADMAP.md` §10 rather than being duplicated here.

## TODOs and known gaps

- [ ] **Radiance cascade GPU profiling and Sandbox wiring.** Wall-clock GPU timing for the
      2D/3D cascade passes (beyond the deterministic `radianceCascadeCost` model) and wiring
      `RadianceCascadeProducerPass` into the Sandbox frame remain open
      (`docs/graphics/RENDERING_ROADMAP.md` §5.5, §10).
- [ ] **[Deferred]** **10-bit output hardware validation.** `HdrChainDescription::outputFormat`
      set to `RGB10A2U` with `DitherDepth::TenBit` and `bTenBitOutput` compile and test on CPU,
      but remain unvalidated on a live 10-bit scanout device
      (`docs/graphics/RENDERING_ROADMAP.md` §5.7).
- [ ] **[Deferred]** **Non-Linux and Wayland live validation.** Active rendering, text, and
      GUI suites target Linux X11/XCB + Vulkan/GL/GLES and headless captures; native Windows,
      macOS, iOS, Android, BSD, and Wayland live validation remain deferred (\ref doc_sdk_roadmap §8).
