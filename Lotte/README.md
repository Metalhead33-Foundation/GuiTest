\page mod_lotte Lotte

# Lotte

![Mascot](Lotte.jpg)

Lotte is the higher-level graphics and GUI library of MhLib. It sits on top of Kaldi
(the graphics HAL) and Euphemy (assets, images, text-adjacent I/O), and is where
renderer-facing integration belongs so that Euphemy can stay independent of Kaldi.

**Status: partial.** Lotte owns the Kaldi bridge types, the CPU-to-GPU asset upload
scheduler, the FontPacker-compatible font/vector-image formats, the rich-text
pipeline (MML parsing, text layout, glyph quads), the mesh/GUI geometry batches, a
run-time-loaded Kaldi rendering context with a resource factory, a dirty-rectangle
writable texture and a working GUI renderer with anchored (2D and 3D) cursors.
Its 3D side reaches **tier 0** of `docs/graphics/RENDERING_ROADMAP.md`: a camera, a
render target with a scoped pass, and a Lambert surface function (`Material/LteShading`)
that `GFX/LteForwardPass` draws, with its HLSL transcription checked against the
reference. The GUI base hierarchy (render tree, widget state machine, textured widget,
root node) and an abstract theme contract now exist; concrete controls, layout and
input routing are still on the TODO list.

## Build and consumption

| Item | Value |
|---|---|
| qmake target | `Lotte` (`TEMPLATE = lib`, `CONFIG += shared c++2a`, no Qt) |
| Export macro | `MH_LOTTE_EXPORT` while building, `MH_LOTTE_API` for consumers |
| Consumer hook | `include(Lotte/Lotte.pri)` adds the include path and links Lotte/Euphemy/Elvavena |
| Dependencies | Elvavena, Euphemy, Kaldi headers, GLM, utfcpp (header-only, `#include <utf8cpp/utf8.h>`). **No shader compiler**: modules are embedded at build time by the `ShaderGen` subproject |

Compiled units: `Asset/LteGpuAssetStreamer.cpp`, `Conf/LteBackendConfig.cpp`,
`GFX/LteKaldiContext.cpp`, `GFX/LtePipeline.cpp`, `GFX/LteResourceFactory.cpp`,
`GFX/LteForwardPass.cpp`, `GFX/LteImageDecode.cpp`, `GFX/LteWriteableTexture2D.cpp`,
`Gui/Core/LteCursor.cpp`,
`Gui/Core/LteGuiRenderable.cpp`, `Gui/Core/LteGuiRootNode.cpp`, `Gui/Core/LteKaldiGuiRenderer.cpp`,
`Gui/Core/LteTexturedWidget.cpp`, `Gui/Core/LteWidget.cpp`, `Gui/Core/LteThemeDefinition.cpp`,
`Procedural/LteGuiAtlas.cpp`, `Procedural/LteGuiMaterials.cpp`,
`Procedural/LteIconGlyphs.cpp`, `Procedural/LteIconRenderer.cpp`, `Procedural/LteIconSdf.cpp`,
`Procedural/LteShelfPack.cpp`, `Procedural/LteSurfaceCanvas.cpp` and the ten `Text/*.cpp`
files. `Procedural/LteSdf.hpp` and the remaining `Gui/` and `GFX/` headers are header-only
(templates plus inline recording helpers).

Kaldi is consumed header-only through `Kaldi.pri`. Do not add `-lKaldi` or `libKaldi`
to Lotte; use the top-level include path.

## Shaders

**Lotte contains no shader compiler.** `offline-shaders-experiment` removed the
run-time path entirely: no Naga, no SPIRV-Tools, no `compileShaderProgram()`, no
compiled-shader cache - `ldd libLotte.so` shows neither library.

Every module the library ships is produced **at build time** by the `ShaderGen`
subproject from `Shaders/shaders.manifest`:

1. `dxc -spirv -T <profile> -E main -fspv-target-env=vulkan1.0` for an `hlsl` entry,
   `naga --keep-coordinate-space` for a `wgsl` one (**HLSL is the primary
   authoring language**; WGSL is supported through the same offline step);
2. validated with SPIRV-Tools, optimized with `spirv-opt -O`, validated again;
3. written into `LotteShaders.cpp` in the build tree as `const std::uint32_t` arrays
   plus an `EmbeddedShader` table, which this project compiles in.

At run time the only step left is a lookup:

```cpp
const Lotte::Gfx::EmbeddedShader& vs = Lotte::Gfx::embeddedShader("gui.colour.vert");
const Lotte::Gfx::EmbeddedShader& fs = Lotte::Gfx::embeddedShader("gui.colour.frag");
Lotte::Gfx::Pipeline pipeline({ Gfx::ShaderBinary(vs.stage, vs.wordSpan()),
                                Gfx::ShaderBinary(fs.stage, fs.wordSpan()) },
                              attributes, stride);
```

The modules are *Vulkan* SPIR-V 1.0, so one blob per stage serves every backend:
Vulkan consumes it, the GL/GLES and D3D11/D3D12 backends cross-compile it with
SPIRV-Cross. That translation is the one compile that still happens in the process,
and the GL backends additionally cache the driver's own linked program
(`GlProgramCache`).

Two properties are tested rather than assumed: every embedded module validates as
Vulkan 1.0 SPIR-V and cross-compiles to GLSL (`[shader][embedded]`), and the six names
the GUI and text renderers ask for are part of every build.
[`docs/graphics/OFFLINE_SHADERS.md`](../docs/graphics/OFFLINE_SHADERS.md) records the
experiment (what it measured, deleted and kept) and
[`docs/graphics/SHADERS.md`](../docs/graphics/SHADERS.md) is the policy.

## Implemented

| Header | Contents |
|---|---|
| `LotteLib.hpp` | `MH_LOTTE_API` export macro |
| `LteKld.hpp` | Lotte aliases over the Kaldi facade: `CommandBuffer`, `Buffer`, `Framebuffer`, `Fence`, `Image`, `Pipeline`, `ComputePipeline`, `QueryPool`, `Sampler`, `Texture`, `Swapchain`, `RenderPass`, plus `OpAllocator`/`HandleAllocator` |
| `Asset/LteGpuAssetStreamer.hpp` / `.cpp` | `GpuAssetStreamer` - bridges Euphemy's CPU `ResourceRegistry` to Kaldi command buffers. Queues buffer/texture uploads and evictions, accounts GPU bytes against a budget, clamps requested mip counts to the decoded dimensions, and records work into move-only `GpuCommandBatch` objects that keep payload memory alive until commit or fail |
| `Text/LteFontFace.hpp` | FontPacker-compatible `WODF` font-face format (versions 1-3): SDF/MSDF/MSDFA channel types, distance metrics, glyph metrics, kerning tables, v2+ distance ranges/encoding flags/midpoint, float advances (26.6 decoded on import), deterministic absolute-offset TOC, and both importer (`operator>>`) and exporter (`operator<<`) over `Elv::Io::DataStream` |
| `VectorGraphic/LteStoredVectorImage.hpp` | FontPacker-compatible `WODI` stored-vector-image format with mip levels, encoding flags and stream import/export, plus the `readStoredVectorImage`/`writeStoredVectorImage` wrappers a caller of a `.wodi` file actually uses. The format is the icon pipeline's asset container in both directions: `Procedural::toStoredVectorImage` writes one, `Procedural::iconSdfFromStoredVectorImage` reads one back as an icon payload |
| `Conf/LteBackendConfig.hpp` / `.cpp` | Bridge between `Kld::ConfigProvider` and `Euph::Conf::Configuration`: writes a backend's field defaults into an `.ini`, serializes/parses the text, loads/saves through `Elv::Io::System`, and applies the file back through a `Kld::ConfigReader` (which clamps every value) |
| `GFX/LtePipeline.hpp` / `.cpp` | `ShaderBinary` (owning SPIR-V blob + its `Kld::ShaderBinaryDescriptor` view), `Pipeline` (the stages and vertex input of one pipeline, plus `shaderDescriptors()` for the create command) and `shaderStageName()`. **No compiler**: this file stopped compiling shaders on `offline-shaders-experiment` - it owns data the offline step produced. |
| `GFX/LtePipelineCache.hpp` / `.cpp` | `PipelineKey`/`pipelineKeyFor` content-derived keys, `GraphicsPipelineCache` (reuses equal shader/vertex/binding layouts and owns backend handles), `applyMaterialState` (dynamic rasterizer/depth-stencil/blend ops) and `RenderStateCache` (records only changed material state). `ForwardPass`/`ShadowPass` accept an optional cache; `[graphics][pipeline][cache]` pins reuse and state coalescing |
| `GFX/LteEmbeddedShader.hpp` / `.cpp` | The shader modules compiled into this library at build time: `EmbeddedShader` (name, stage, entry point, language, words), `embeddedShaders()`, `findEmbeddedShader()`, `embeddedShader()` (throws with the available names) and `embeddedShaderToolchainTag()`. Backed by the table `ShaderGen` generates into the build tree, so a shipped Lotte needs no shader file and no compiler. |
| `Shaders/` | The HLSL sources of Lotte's own pipelines - the GUI (`gui_colour.*`, `gui_textured.*`), text (`text.*`), the surface pass (`lambert.*`, `lambert_skinned.vert`), the shadow pass (`shadow.*`), mesh and tessellation passes, and the compute framebuffer effects (`skybox.comp`, `ssao.comp`, `grading.comp`, `bloom_*.comp`, `smaa.comp`, `fxaa.comp`, `blur.comp`, `taa.comp`, `ssr.comp`, `fog.comp`, `transmission.comp`, `decal.comp`, `dof.comp`, `motion_blur.comp`, `wboit_resolve.comp`, `dual_kawase.comp`) - their `shaders.manifest`, and nothing else. The manifest is what the `ShaderGen` subproject compiles, validates, optimizes and embeds; editing a `.hlsl` file rebuilds them. |

### `GFX/` and `Gui/` - context, resources, cursor

| Header | Contents |
|---|---|
| `GFX/LteKaldiContext.hpp` / `.cpp` | `KaldiContext` - the promoted `Sandbox/KaldiContext`: `dlopen`s a Kaldi backend, creates its device, owns one `CommandBuffer` plus a `ResourceFactory`, and provides the `beginFrame()` (BeginFrame + clear) / `endFrame()` (EndFrame + Present + swap + submit) protocol |
| `GFX/LteResourceFactory.hpp` / `.cpp` | `ResourceFactory` - the one place Lotte allocates Kaldi handles through `Kld::oop_detail`: `createTexture2D` (raw pixels, `DecodeTarget`, or a shared `DecodeTarget` the factory retains), `createBuffer`, `createSampler`, `createPipeline`, `createImage2D`, `createFramebuffer`, plus `retain()`/`submit()` for the payload lifetime Kaldi requires. It also hands out `conventions()`, the backend's resolved clip-space/winding/depth conventions, so renderers never read capabilities themselves |
| `GFX/LteWriteableTexture2D.hpp` / `.cpp` | `WriteableTexture2D` - CPU RGBA8 surface mirrored by a Kaldi texture with a dirty rectangle: `setPixel`, `fill`, `blitRgba8` (atlas stamping), `resize`, and `recordUpdate()` which records one `UpdateTexture2D` per dirty row (one for a full-width rectangle) |
| `GFX/LteImageConvert.hpp` | Header-only Euphemy → GUI conversion: `Rgba8Image`, `toRgba8()` for the 8-bit `RGBA/BGRA/RGB/BGR/RG/R` layouts, and `isRgba8Convertible()` |
| `GFX/LteClipSpaceConventions.hpp` / `.cpp` | `ClipSpaceConventions` - the single place that knows how a backend interprets clip space, and the fix for the whole family of "everything is upside down on Vulkan" bugs: `pixelToClip()` (2D, top-left pixels), `projection()`/`perspective()`/`orthographic()` (3D, y-up `[0,1]` depth adapted per backend), `frontFace()` (the front-face declaration for culled geometry; identical on every backend - both APIs name winding as seen on screen and the y mirror already restores the picture) and `halRect()` (top-left pixels → the HAL's bottom-left viewport/scissor rectangles). Renderers get it from `ResourceFactory::conventions()` |
| `GFX/LteImageConvert.hpp` | The GUI's RGBA8 name, aliased onto `Euph::Media::Image::Image2D<PixelRGBA_U8>`; `toRgba8` delegates to Euphemy's converter and only turns `std::nullopt` into an exception. `blitOver()` is the atlas-stamping compositor the two procedural atlas builders share. The struct and the format switch it used to own are gone (`docs/REUSE.md` §5.2) |
| `GFX/LteImageDecode.hpp` / `.cpp` | `decodeImagePayload()` - one encoded image payload (as a `WODF` glyph or a `WODI` mip stores it) decoded to `Rgba8Image`, dispatching through `ImagePayloadFormat`/`parseImagePayloadFormat` on the FontPacker tag. The body of what used to be `LteFontAtlas.cpp`'s private `decodePayload()`, shared with the icon payload reader |
| `GFX/LtePingPong.hpp` / `.cpp` | `PingPong<T>` - two identically shaped buffers with a `read()`/`write()` pair and a `swap()` that moves no data, plus `createPingPongTexture()` (two `CreateTexture2D`s with the same description) and `isValid()` overloads for the texture and image cases. The prerequisite of every multi-pass effect (`docs/graphics/BLUR.md` §1) |
| `GFX/LteBlur.hpp` / `.cpp` | Separable box/Gaussian CPU reference (`blurImage`, `effectiveBlurSigma`) and reusable `BlurPass` with a ping-pong `RenderTarget` pair, two `blur.comp` compute dispatches (horizontal then vertical), and the horizontal/vertical uniform blocks; pinned by `[blur]` |
| `GFX/LteDualKawase.hpp` / `.cpp` | Dual-Kawase CPU reference (`dualKawaseDown`, `dualKawaseUp`, `dualKawaseBlur`, `dualKawaseLevelExtent`/count/sample-distance clamps) and the reusable compute pass `DualKawasePass`: `levels + 1` `StorageTarget`s, `dual_kawase.comp` dispatched 8x8 per level over a down then up chain, an `OpImageBarrier` after every dispatch, per-pass constant blocks and a linear clamp sampler; pinned by `[blur][kawase]` |
| `GFX/LteColorGrading.hpp` / `.cpp` | `GradeSettings` (exposure, `ToneMap` including Lottes, CLUT strength, ordered/blue-noise dither, VDR quantization and film grain) with a **CPU reference** (`shade`, including the pixel-coordinate dither cell and animated grain seed) and `ColorGradingPass`: the composite that closes the HDR chain. An 8x8 compute dispatch (`grade.composite`), the scene target at slot 0, the CLUT as a 3D texture at slot 1, one sampler, one 64-byte block (with the destination rect), a destination storage image and `DispatchCompute`; the destination image and its extent are explicit `record` arguments. `DitherMode::Ordered` uses the 4x4 `Elv::Util::OrderedDither<uint8_t>` table, `DitherMode::BlueNoise` uses `Elv::Util::BlueNoiseDither` (interleaved-gradient threshold); both and the luminance-scaled interleaved-gradient grain are applied after the sRGB curve and can be switched off with `GradeSettings::dither`/`ditherMode` / `GradeSettings::grain`. The scene handle may be a **render target image** - the backends fall through to the image table when a texture lookup misses, which is what makes render-to-texture work |
| `GFX/LteRenderTarget.hpp` / `.cpp` | `RenderTarget` and `RenderPassScope` - seam §3.2: one or more colour images (any format, `IMAGE_USAGE_COLOR_ATTACHMENT`, optionally `IMAGE_USAGE_SAMPLED`, and `IMAGE_USAGE_STORAGE` unless `RenderTargetDescription::storage` is cleared), an optional depth image, the framebuffer that binds them, and a RAII pass with load/store/clear policy. `extraColorFormats`/`extraClearColors` turn it into an MRT target; the HDR scene target uses attachment 1 for the geometric normal and attachment 2 for ambient-only radiance. The attachment array and the pass descriptor are heap objects the factory **retains until submission**, so dropping the scope cannot leave a dangling pointer in the batch. `StorageTarget` is the other half of the seam - an `IMAGE_USAGE_STORAGE` and `IMAGE_USAGE_SAMPLED` image a compute pass writes through `bindStorage` - `RenderTarget::bindStorage` / `recordBindStorageImage` do the same for any storage-capable target, and `recordImageBarrier` records the explicit `OpImageBarrier` dependency a compute-to-read hand-off needs |
| `GFX/LteRenderSurface.hpp` | `RenderSurface` - the producer side of the GUI composition seam: validity, size/resize, `render()` (records, does not submit), `presentImage()` (the final sampleable LDR image) and a `revision()` for cached presenters. `SceneView` is the first implementation; the interface owns no GUI state and no paint callback |
| `GFX/LteCamera.hpp` / `.cpp` | `Camera` and its `Ray` alias of `Elv::Util::Ray` - the first of the renderer seams (`docs/graphics/RENDERING_ROADMAP.md` §3.1): `lookAt`, perspective and orthographic projections built through `ClipSpaceConventions` (so the matrix is correct on every backend), `frustum()` for `Elv::Util::cullByFrustum`, and `rayThroughPixel()` for picking. A ray is deliberately backend-independent: only the projection is mirrored. `depthRange()` picks the clip `z` form - `ZeroToOne` (the default, and the only one to draw with) or `MinusOneToOne` for the CPU consumers that document the OpenGL convention (`ClusterGrid`, `HierarchicalDepthBuffer`); the switch is one row (`z' = 2z - w`), and the picture, the frustum and the rays are identical either way. `setProjectionJitter`/`setProjectionJitterPixels` offset the drawing projection for TAA while `frustum()`, `rayThroughPixel()` and `unjitteredViewProjection()` stay unjittered |
| `Material/LteShading.hpp` | The surface functions (`docs/graphics/RENDERING_ROADMAP.md` §3.3, §5.2). **`shade()`** is Lambert in linear space - `albedo * (1/pi * pow(clamp(N·L, 0, 1), 1) * lightColour + ambient)`, with `unlit` bypassing the light set. **`shadePbr()`** is the shipping Cook-Torrance model: `alpha = roughness²` (clamped by `ggxAlpha`), the GGX distribution, the height-correlated Smith visibility (already `G / 4 N·L N·V`), Schlick Fresnel with `F0 = mix(0.04, albedo, metallic)`, the `(1 - F)` diffuse split and a `1/pi`-free ambient that makes the white-furnace check exact. `shadingNormal()` is the normal-map path: a tangent-space sample through a TBN built from the geometric normal (so the flat sample is the geometric normal, bit for bit) scaled by `normalScale`. `linearToSrgb`/`srgbToLinear` are the output transform, applied once at the end of the chain. `SurfaceInputs::shadow` scales the direct term (the shadow map's visibility) and `MaterialSample::dielectricF0` is per-channel so `KHR_materials_specular`/`iridescence` can move it. Header-only and device-free |
| `GFX/LteForwardPass.hpp` / `.cpp` | `FrameUniforms`/`frameUniformsOf` and `ForwardPass` - the first renderer (`docs/graphics/RENDERING_ROADMAP.md` §7): `BeginRenderPass` -> `SetViewport` -> `BindPipeline` -> the mesh bindings -> the cascade/spot shadow textures and samplers -> the core and named material surface texture slots (base colour, metallic-roughness, normal, occlusion, emissive plus clearcoat/sheen/transmission/thickness/iridescence/anisotropy/specular/multiscatter slots at 17..29, the detail multiplier at 30 with a white fallback, the macro multiplier at 31, the portal target at 32 and the height map at 33 with a black fallback) -> the cluster map, the skybox cubemap and the point-shadow face atlas at slot 11 (the six faces as 3x2 tiles of one depth target, because a GL fragment stage has at most 32 samplers and this module sits at `ForwardPassSampledTextureSlotCount`, 29) -> frame block (896 bytes, including hashed-alpha enable/frame seed and the floating-origin `worldOrigin`), `SurfaceConstants`, punctual/area lights, and the 848-byte `MaterialSurfaceUniforms` block at slot 3 (factors, feature mask, detail strength/scale, height scale in `surface.w`, and per-slot UV transform rows) -> storage buffers -> `DrawIndexedTriangles` -> `EndRenderPass`. The fragment stage writes an MRT quintuple: HDR colour (0), encoded world geometric normal (1), ambient-only radiance (2), the transmission record (3) and volume attenuation (4). A uniform block is rebuilt only when its contents change, the mesh bindings and the draw come from `Gfx::recordBind`/`recordDraw`, and missing maps bind neutral fallbacks rather than requiring a shader variant |
| `GFX/LteClusterPass.hpp` / `.cpp` | The GPU cluster assignment: an embedded WGSL compute pipeline over light boxes, settings, counts, dropped counts and packed indices, with the same 16 x 8 x 24 grid as the CPU reference. It owns the five storage buffers and exposes the count/index handles to `ForwardPass`; `render()` dispatches once per frame before the scene pass. Capacity is 32 (the full punctual-light limit), so a cluster never drops a light |
| `GFX/LteShadowCascades.hpp` / `.cpp` | Cascaded shadow maps as a seam (`docs/graphics/RENDERING_ROADMAP.md` §5.3, §10): `CascadeView`/`CascadeSettings`, `cascadeSplits` (practical scheme), `cascadeCorners`, `snapToTexel`, `selectCascade` (split-band blend selection), and `computeCascades` with fixed light-space grid snapping and `radiusQuantum` so the texel grid does not swim. `LteShadowStability.hpp` provides the edge-flicker/coverage/temporal-range metric |
| `GFX/LteScreenSpace.hpp` | The screen-space seams (§5.4, §5.7): the `DepthNormalSource` contract with `PlaneDepthSource` as its degenerate case, the SSAO depth-difference reference (`computeOcclusion`, `SsaoSettings`) and `SsaoVariant` HBAO/SAO/GTAO references (`computeHbaoOcclusion`/`computeSaoOcclusion`/`computeGtaoOcclusion`), the thin-lens `circleOfConfusion`, `velocityOf` motion vectors, the Halton(2,3) `haltonJitter` and `filmGrain`. Header-only and device-free; `[screenspace]` pins each |
| `GFX/LteSsao.hpp` / `.cpp` | The GPU half of the normal-oriented SSAO seam: a compute dispatch (`ssao.comp`, explicit storage destination) that reconstructs world positions from the scene depth attachment, reads the MRT geometric-normal and ambient-only attachments, runs a hemisphere test over a 24-tap spiral and writes the AO-modulated HDR colour for bloom (AO scales ambient attachment 2 only; direct radiance is preserved). Distance, falloff (`worldRadius`) and bias are world-space values, and the pixel tap radius is projected from the centre depth; the 160-byte block carries both the inverse and forward view-projection. It shares `SsaoSettings` with `LteScreenSpace` and is enabled through `HdrChainDescription::aoEnabled` |
| `GFX/LteTransmission.hpp` / `.cpp` | The bounded screen-space transmission/refraction pass: reads the opaque scene colour/depth and a separate transmissive-surface MRT target (colour, depth, normal, transmission and volume records), marches refracted rays (three IORs when dispersion is present) with a fixed step bound, applies Beer-Lambert and writes a resolved HDR colour target through a `transmission.resolve` compute dispatch (explicit storage destination). `Material/LteTransmission.hpp` is the matching CPU reference (`refractionDirection`, `marchScreenSpaceRefraction`, `compositeTransmission`). Enabled through `HdrChainDescription::transmissionEnabled`; no hardware ray tracing |
| `GFX/LteSkybox.hpp` / `.cpp` | The cube-map skybox compute pass (`skybox.comp`): reconstructs a world ray from the inverse view-projection and samples a `TextureCube` as linear radiance. `prepare()` owns the per-frame uniform buffer outside a render pass; `prepareAtmosphere()` stores the sun direction and enables the optional `atmosphereLut` `Texture2D` term (`SkyboxUniforms` is 112 bytes, including the destination rect); `record()` dispatches the pass into the scene target storage image and emits an image barrier whose destination includes the colour-attachment stage. The sandbox decodes the horizontal-cross PNG into six faces and uploads it through Kaldi's cube-map commands |
| `GFX/LteInstancing.hpp` | The geometry seams (§5.8): `InstanceRecord`/`instanceTexels` (the four-columns-plus-tint `RGBA32F` form), `InstanceBuffer`/`recordBind`/`recordInstancedDraw` (per-instance SSBO + `OpDrawTrianglesInstanced`/`OpDrawIndexedTrianglesInstanced`), `screenSpaceError`/`selectLod` for LOD chains, and `FloatingOrigin` for camera-relative rendering. `GFX/LteLod.hpp` adds the abstract `LodChain`, `LodMeshChain` and stateful `LodSelector` (hysteresis/debounce, shadow-bias hook). `[instancing]`/`[instancing][draw]`/`[instancing][lod]` pin the packing, the draw, the selection and the origin's grid stability |
| `GFX/LtePostChain.hpp` / `.cpp` | The HDR chain (`docs/graphics/RENDERING_ROADMAP.md` §5.7, §7.5). CPU references: bloom, morphological SMAA, luma-edge FXAA and temporal-resolve arithmetic. Recorders: `BloomPass`, `SmaaPass`, `FxaaPass`, `SsaoPass`, optional `TransmissionPass`, optional `FroxelFogPass`, optional `TaaPass`, optional `WboitPass`, optional `DofPass`, optional `BokehDofPass`, optional `MotionBlurPass`, and `HdrChain` - every recorder above is a compute dispatch into a storage-capable target, so the chain opens no render pass of its own - 5-attachment HDR scene target plus optional transmissive-surface/fog targets, temporal history pair, `AntialiasMode::None`/`Smaa`/`Fxaa`, `resolve()` = optional AO -> optional transmission -> optional WBOIT -> optional fog -> optional TAA -> optional DOF -> optional bokeh -> optional motion blur -> bloom composite -> `ColorGradingPass` -> selected AA, and `buildPlan()` describing the same graph |
| `Gui/Core/LteKaldiGuiRenderer.hpp` / `.cpp` | The first concrete `GuiRenderer`: two pipelines built from embedded modules (coloured `ColouredGuiVertex`, textured `ColouredTexturedGuiVertex`), CPU pixel→clip-space transform via `ClipSpaceConventions` (so Vulkan's y-down clip space and OpenGL/Direct3D's y-up both render upright), `GuiGeometryBatch` per pipeline, texture-state runs and straight-alpha blending. `beginFrame()` resets the caches, `flush()` records uploads + draws. Clipping is a real primitive here: `supportsClipping()` answers true, `pushClip()`/`popClip()` flush the current batch and record the intersecting rectangle as the `SetScissor` of the next one, and `clipRect()` reports the effective rectangle (the whole viewport when nothing is pushed). `beginFrame()` clears an unpopped clip so it cannot leak into the next frame |
| `Gui/Core/LteCursor.hpp` / `.cpp` | `AlphaCoverage` (alpha mask) + `CursorMetadata` (anchor, crawl mode, threshold, explicit hotspot, scale, visibility) + `Cursor`. Nine anchors (four corners, four edge midpoints, center) and five crawl modes (`NoCrawl`, `Diagonal`, `Vertical`, `Horizontal`, `Radial`); a 2D image visual (with atlas UVs) or a 3D model visual with a model-space origin and `modelPlacement()` |
| `Gui/Core/LteControlPaint.hpp` / `.cpp` | Drawing primitives a control is built from rather than a widget of its own. `drawFocusRing()` is a one-pixel dotted rectangle emitted as quads, so it lands in the widget's own batch and needs no line primitive or blending mode; the dashes start on opposite phases on the two horizontal edges, which keeps the corners from doubling up, and a rectangle smaller than the inset draws nothing rather than drawing outside itself. The vocabulary is deliberately small: a primitive earns its place when two controls want it and neither owns it. `[gui][controlpaint]` counts the dashes and checks they stay inside the rectangle |

#### Backend conventions are not a caller concern

Kaldi reports `HalCapabilities::clipSpaceYAxis` (HAL 1.2) because Vulkan's clip space is y-down while OpenGL's and Direct3D's is y-up. Everything that follows from that difference - the 2D pixel transform, a 3D projection matrix, and the top-left versus bottom-left origin of viewport/scissor rectangles - is resolved once, in `Gfx::ClipSpaceConventions`, and handed to renderers by `ResourceFactory::conventions()`:

| What you have | What you call | What you never think about |
|---|---|---|
| A GUI position in pixels | `space.pixelToClip(position, targetSize)` | Vulkan drawing it upside down |
| Camera parameters, or an existing y-up `[0, 1]` projection | `space.perspective(fovY, aspect, near, far)`, `space.orthographic(...)`, `space.projection(matrix)` | projection handedness |
| A front-face declaration for culled 3D geometry | `space.frontFace(Kld::FrontFace::CounterClockwise)` | that it is the same winding on every backend |
| A sub-rectangle coming from a layout (a 3D view inside a 2D frame) | `space.halRect({x, y, width, height}, targetHeight)` | the HAL measuring rectangles from the bottom |

The canonical space is fixed and documented in the header: **2D** is top-left pixels with `+y` down and `z = 0`; **3D** is right-handed with `+y` up and depth in `[0, 1]` (the `_ZO` convention, which Vulkan wants directly and the GL backend rewrites in the shader). A game therefore never mentions a backend, a renderer never reads capabilities, and a `[-1, 1]`-depth projection is the only way to break it - which is why the builders exist instead of a bare matrix multiply. `ResourceFactory::setDevice()` refreshes the conventions when the backend is selected late.

The cursor origin rules, in one place:

| Anchor | Default crawl | What it does |
|---|---|---|
| `TopLeft`, `TopRight`, `BottomLeft`, `BottomRight` | `Diagonal` | walks the anchored diagonal towards the opposite corner until an opaque pixel shows up |
| `Top`, `Bottom` | `Vertical` | walks the middle column inwards |
| `Left`, `Right` | `Horizontal` | walks the middle row inwards |
| `Center` | `Radial` | nearest opaque pixel by Chebyshev ring; an opaque center keeps the exact center point |

A crawled origin is the center of the pixel it found (`x + 0.5`, `y + 0.5`), which is
what makes an arrow tip or a reticle visually stable. `CursorMetadata` is the aggregate
a JSON descriptor will deserialize into later; no JSON is parsed today.

```cpp
// Sandbox/GameSystem.cpp, abbreviated
Lotte::Gfx::KaldiContext context(windowInfo, width, height, settings);
Lotte::Gui::KaldiGuiRenderer gui(context.resources(), { width, height });
Lotte::Gfx::WriteableTexture2D texture =
    Lotte::Gfx::WriteableTexture2D::fromDecodeTarget(context.resources(), decodedPng);
Lotte::Gui::CursorMetadata metadata;
metadata.anchor = Lotte::Gui::CursorAnchor::TopLeft;
metadata.alphaCrawl = true;
const Lotte::Gui::AlphaCoverage coverage =
    Lotte::Gui::AlphaCoverage::fromDecodeTarget(decodedPng);
Lotte::Gui::Cursor cursor({ texture.handle(), { texture.width(), texture.height() } },
                          &coverage, metadata);

context.beginFrame();
gui.beginFrame();
cursor.render(gui, mousePosition);
gui.flush();
context.endFrame();
```

### `Text/` - rich text pipeline

| Header | Contents |
|---|---|
| `LteFontWeight.hpp` | `FontWeight` - CSS-style 100-900 weight ladder, normal 400, bold 700; value/clamping helpers, CSS `bolder`/`lighter` steps, and `effectiveWeight()` compatibility with the legacy boolean `bold` flag |
| `LteTextAttributes.hpp` | `Colour`, `TextDirection` (auto/LTR/RTL), `FontWeight` (CSS 100-900; normal 400, bold 700), `TextAttributes` (colour, family, size, weight/bold/italic/underline/strikethrough) and `TextRun` (one `std::u32string` plus its attributes) |
| `LteBidi.hpp` / `.cpp` | Dependency-free UAX#9 subset: `BidiClass`, `bidiClassOf`, `resolveBidiLevels`, `visualBidiOrder`, `resolveBidiRuns`, `visualBidiText` and `containsRightToLeft`; paragraph base direction, strong RTL/LTR runs, European/Arabic numbers, neutrals and the L2 reversal pass; `[text][bidi]` |
| `LteUtf.hpp` | UTF-8 ↔ UTF-32 conversion over [utfcpp](https://github.com/nemtrif/utfcpp) (replaces the deprecated `std::codecvt` usage); invalid input decodes to U+FFFD instead of throwing |
| `LteRichText.hpp` / `.cpp` | `RichTextProcessor` - buffers UTF-8, emits `TextRun`s on attribute changes, merges adjacent runs with equal attributes, and keeps the original `enable*`/`disable*`/`Manipulator`/`operator<<` surface |
| `LteMarkupStack.hpp` / `.cpp` | `MarkupStack` - per-attribute nesting depths (colour, family, size, bold, italic, underline, strikethrough) driving a processor |
| `LteMml.hpp` / `.cpp` | `MmlParser` - the MML state machine and tag tables (`b`, `strong`, `i`, `em`, `u`, `s`, `del`, `strike`, `br`, `p`, `font=`, `size=`, `color=`/`colour=`), the provisional `class=`/`id=` parameter grammar, and the optional `MmlElementObserver` hook that lets a stylesheet drive the processor |
| `LteCssStyle.hpp` / `.cpp` | **Optional, needs `libcss`.** The vendored checkout in `extern/netsurf/libcss` is built (with its own buildsystem, PIC, statically) into `build/.../netsurf` by `extern/netsurf/netsurf.pri`; `LOTTE_USE_SYSTEM_CSS=1` at qmake time links the host copy instead. `CssStylesheet` (markup defaults + author sheet, `css_select_ctx`), `CssStyleResolver` (MML element stack -> libcss node tree -> `TextAttributes`, with inheritance via `css_computed_style_compose`, unit conversion and decoration propagation) and the one-call `styleMarkup()`. Scope, limits and the libcss 0.9.2 landmines are documented in [`Text/MML.md`](Text/MML.md) |
| `LteHtmlEntities.hpp` / `.cpp` | Named/decimal/hexadecimal HTML character references; the 2,124-entry table is carried over verbatim from the old tree |
| `LteMarkupColour.hpp` / `.cpp` | `parseMarkupColour()` - web colour names, `#RGB(A)` / `#RRGGBB(AA)` hex, and normalized or byte component lists |
| `LteTextLayout.hpp` / `.cpp` | `layoutRun()` / `layoutRuns()` / `layoutResolvedRuns()` - glyph placement from a `PreprocessedFontFace` (intended box, bearings, measured line height, newline handling, italic shear, per-run underline/strikethrough segments, optional word spacing), cross-run kerning, runtime `LigatureRule` substitutions (`PreprocessedFontFace::ligatures`), `maxWidth` greedy wrapping at spaces/hyphens/CJK boundaries, and bidi ordering through `TextDirection` producing `PlacedGlyph`/`DecorationLine`/`TextStyle`. Each glyph records its face (`TextLayout::faces` + `faceIndex`), effective em size and effective numeric weight, so a renderer can pick the right atlas and synthesize the remaining weight delta. `TextLayout::bounds()` returns the `TextBounds` box the quads cover and `TextLayout::translate()` moves a finished layout, which is what lets a caller centre a block inside a rectangle it only learns about after layout |
| `LteFontAtlas.hpp` / `.cpp` | `FontAtlas` - lazy, multi-page glyph atlas for one face: decodes `StoredCharacter::sdf` through Euphemy (PNG/TGA/JPEG/WebP), shelf-packs `S x S` tiles into `WriteableTexture2D` RGBA8 pages with a gutter, records uploads, and implements `GlyphAtlasMapping` including `pageForGlyph()`; `appendGlyphQuads()` turns a layout into textured quads |
| `LteFontRepository.hpp` / `.cpp` | `FontRepository` - resolves a family name and numeric `FontWeight` request to the nearest registered `PreprocessedFontFace` (real weight variants or regular for shader-synthesized weight) and owns one lazily created `FontAtlas` per face. WODF has no weight metadata, so `FontStyle` registration supplies it (default 400; bold alias 700). `addFaceFromFile()` opens through an `Elv::Io::System`; `addFaceFromDevice()` consumes an already-open `Elv::Io::Device`. `loadFontFace()` accepts the same two forms and parses a `.wodf` through `FontDataStream` |
| `LteTextRenderer.hpp` / `.cpp` | `TextRenderer` - one SDF/MSDF/MSDFA pipeline and one vertex format for glyphs and decoration quads. `prepare()` ensures/records atlas uploads outside the frame, `render()` batches quads per atlas page, and `flush()` records the indexed draws. Colour is per vertex, weight is a per-vertex SDF threshold offset *in pixels* derived from the requested-vs-face weight delta (`TextRendererSettings::boldStrength`, 2.5% of the em per 300 units) plus a constant negative `weightBias` (-1% of the em) that thins every run slightly, because a per-axis-normalised SDF contour otherwise reads fatter than the drawn outline; the shader divides by the pixel range, so a 1 px offset dilates by exactly one pixel instead of saturating the whole padded quad (400 -> 700 reproduces the historical 4%-of-em dilation), and `3` in `params.x` draws solid underline/strikethrough quads that use `fwidth()` on their UVs for SDF-style edge anti-aliasing |
| `MML.md` | The MML language specification and the CSS integration study |

### `Procedural/` - the procedural theme atlas

| File | What it implements |
|---|---|
| `Procedural/LteSdf.hpp` | Signed distance fields and their algebra: rounded box, circle, capsule, polygon, diamond, star, union, inset, outline and `roughen()`. A shape is `std::function<float(glm::fvec2)>` (negative inside, distance in pixels), which is what makes bevels, strokes and erosion one-liners. The interior distance is the real distance: an `outline()` of a box is a frame, not a fill |
| `Procedural/LteSurfaceCanvas.hpp` / `.cpp` | Layered `paint(shape, material)` writing albedo + height + micro-height + material ids, `glow()`, `blit()`, and one deferred `shade()` pass: height -> normal, top-left key light, ambient occlusion from a blurred height field, Blinn-Phong specular, metal tint, emissive and a drop shadow. `toDecodeTarget()` hands the result to Euphemy's encoders |
| `Procedural/LteGuiMaterials.hpp` / `.cpp` | The material set: eight named `StonePalette`s with chisel streaks, Voronoi-fed fissures and frosted edge wear, `goldMaterial`, `flatMaterial`, `gemMaterial`, `parchmentMaterial`, plus `GuiField` (a sampled float mask) and `makeVoronoiCrackField()` which uses Euphemy's tile Voronoi for the crack mask. Every generator comes from `Euphemy/Util/EuphNoise.hpp` (gradient fbm with rotated octaves for the faces, one stretched lattice for a fibre); the recipes only compose them |
| `Procedural/LteGuiAtlasParts.hpp` | The atlas vocabulary on its own: `GuiAtlasPart`, its name table, `GuiAtlasSlice` (manifest slice hint with a `fits(width, height)` check) and `GuiAtlasRect` (rect plus slice). Split out so the theme schema can name a part without pulling in the painter |
| `Procedural/LteGuiAtlas.hpp` / `.cpp` | Element recipes (panel, four button states, slot, title plate, two checkbox states, two radio states, slider track and thumb plus the plain, vertical and volume-wedge variants, slider teeth, dial face/tick/needle, parchment, bar, up/down arrows, dropdown triangles, scroll track/thumb, tabs, frame, inventory slot group, border strip, gem tile) shaded and shelf-packed into one RGBA8 image, with an enum-keyed manifest (`GuiAtlasPart`, `guiAtlasPartName`/`parseGuiAtlasPart`) carrying a `GuiAtlasSlice` hint per part; `validateGuiAtlas()` checks rectangles and slice bounds. No file output: the caller encodes. The packing loop is `shelfPack()` and the stamping is `Gfx::blitOver()`, both shared with the icon atlas. **Emblems** (`GuiAtlasEmblem`, `GuiAtlasInlay`) chase a decoded vector/icon payload into a named element with the atlas' gold or gem material, so an artist-drawn `WODI` asset and the procedural elements share one atlas |
| `Procedural/LteShelfPack.hpp` / `.cpp` | `shelfPack()` - the one shelf layout rule the two atlas builders place rectangles with: sizes in, placements plus the grown sheet size out, a too-wide rectangle widening the sheet instead of being clipped |
| `Procedural/LteIconSdf.hpp` / `.cpp` | The icon distance payload: `IconSdfFormat` (Grey8 / MSDFA), `IconSdfMetrics` (`L`, `S`, `P`, the encoded radius - the *FontPacker* padding block, with `paddingInTexels`, `contentFraction`, `quadExpansion` and the UV-to-content maps), `IconSdfView` (filtered sharp/smooth samples, the MSDF median and error guard, central-difference gradients, the outside-the-rectangle distance correction), `IconSdfImage` (owning, typed `Image2D` payload), `IconShape`/`shapeSdf` (even-odd polygon geometry), and two rasterisers - `rasteriseIconShape` (exact Euclidean distance, or the corner-aware multi-channel MSDF) and `rasteriseIconSdf` (an analytic field). The container traffic runs both ways: `toStoredVectorImage` writes the payload as a real `WODI` file through Euphemy's PNG encoder, while `iconSdfFromStoredVectorImage` and `iconSdfFromStoredCharacter` decode a `WODI` level or a stored glyph back into a payload through `Gfx::decodeImagePayload`, and `iconSdfFunction` places any payload as an ordinary `SdfFunction` for `SurfaceCanvas` |
| `Procedural/LteIconGlyphs.hpp` / `.cpp` | The stock symbol library the reference demos each carried separately: `IconGlyph` (circle, ring, diamond, octagon, cross, bolt, spire, wedge, star4, star5, eye, flower, gear, burst, chevrons, claw) with one name table, and `iconGlyphShape()` returning the contours of one glyph in a `[0, 1]` box - one representation for both the analytic and the raster form |
| `Procedural/LteIconRenderer.hpp` / `.cpp` | The icon pipeline of the five `forceicons2` references, with the union of their features: `IconLayerSpec` stacks (`Plate`/`Accent`/`Glyph`/`Overlay`/`Detail` and a geometry-only `Cut`) with offset/scale/rotation/mirror/grow, per-layer `IconLayerStyle` (solid, vertical, radial, metallic-bevel and emissive-core fills, plus a `Material` fill; normal/additive/screen blends; outline, inner rim, directional chamfer, specular, gloss, inner and outer glow, drop shadow, extrusion, plate ornaments), `IconPaletteName` (seven themes), `IconStyle` presets (`Flat`, `Mini`, `Compact`, `Glyph`, `Cube`), `renderIcon()` and `buildIconAtlas()`. The cube is a ray-cast chamfered box with a procedurally grained stone face, a recessed dish and the glowing emblem inlaid into its front; everything ends as a `Gfx::Rgba8Image`. **`iconPaletteFromGuiAtlas()`** derives the palette from a generated widget atlas - the panel's stone for both the cube and the badge, the button's metal lip, the checked box's gold, the thumb's ruby - so an icon can wear the theme its interface wears; **`iconSurfaceMaterial()` / `iconTexturedLayerStyle()`** go one step further and cut a layer out of the interface's *surfaces*: `IconMaterial` (`Stone`, `Steel`, `Gold`, `Gem`, `Parchment`) names a `LteGuiMaterials` recipe built in an `IconPalette` (chisel grain, Voronoi fissures, edge wear, tarnish), the fill samples it once per pixel and tilts the normal by the slope of its micro-height so the grain embosses, and `IconLayerStyle::materialTint` is how a palette reaches a texture |

### `Material/`, `Asset/LteGltfIO` and `Asset/LteAssimpMaterial` - one material model, three dialects

| Header | Contents |
|---|---|
| `Material/LteMaterialModel.hpp` / `.cpp` | The unified `MaterialDescription`: PBR appearance, legacy Phong appearance (`ambientColour`, `specularColour`, `transparentColour`, `reflectiveColour`, `reflectivity`, `shininess`, `shininessStrength`, `shadingModel`), per-slot texture bindings and stacked layers (`stack`, `op`, `mapping`, `mappingAxis`, `flags`), a sampler, resolved `RenderState` (including `wireframe`), `MaterialStage`, and the core surface fields directly on the description (clearcoat, sheen, transmission/scatter/volume, IOR, iridescence, anisotropy, dispersion, specular) with `MaterialFeature` bits derived from them. 26 texture slots: the 19 glTF PBR slots plus the seven legacy slots; only the first 19 occupy the forward uniform block. glTF `KHR_materials_*` and Assimp `AI_MATKEY_*` names exist only at the importers; `.lss` and the renderer use the same core fields |
| `Material/LteMaterialSurface.hpp` | The core material surface reference: `MaterialTextureSamples` (one named slot per map/channel contract), `MaterialSurfaceSample`, `shadeMaterial` (base `shadePbr` plus clearcoat with normal frame, sheen, transmission/scatter, volume, iridescence, specular/IOR and anisotropic GGX), `thinFilmTint`, `volumeTransmittance`, `parallaxOffset` and bounded `parallaxOcclusion` (POM/silhouette/self-shadow), `ShellSettings`/`shellOffset`/`shellOpacity`, `dispersionIor` and `distributionGgxAnisotropic`. `Material/LteTransmission.hpp` holds the screen-space refraction reference |
| `Material/LteLtc.hpp` | `LtcMatrix`/`LtcTable`, `areaLightCorners`, `clipQuadToHemisphere` and `areaLightLtc`; compact analytic LTC table for the area-light seam; `[material][lighting][ltc]` |
| `Material/LteLighting.hpp` | The lighting seams (§5.2, §5.5, §5.9): `PunctualLight`/`incidentLight`/`shadePunctual` with the range window and the spot cone, `AreaLight`/`rectangleSolidAngle`/`areaLightRadiance`/`areaLightSpecular`/`shadeArea`, `integrateBrdf` (Karis' split-sum fit) with the `EnvironmentLight`/`ConstantEnvironment` and `IrradianceField`/`ConstantIrradiance` contracts, and `shadeEnvironment`/`shadeIrradiance` (the environment's optional `brdf()` lookup defaults to the analytic fit). `[lighting]`, `[ibl]` and `[gi]` pin them |
| `Material/LteEnvironment.hpp` / `.cpp` | CPU IBL preprocessing: `CubemapImage` (six linear faces), bilinear `sampleCubemap`, clamped-cosine `convolveIrradiance`, GGX `prefilterRadiance`, `generateBrdfLut`/`BrdfLut`, and `CubemapEnvironment` implementing `EnvironmentLight` over the generated maps/LUT; pinned by `[ibl][prefilter]` |
| `Material/LteProbeGrid.hpp` / `.cpp` | `IrradianceProbeGrid` implementing `IrradianceField`: bounded world-space probe grid with per-probe `setProbe`/`probe`, trilinear `irradiance` lookup, bounds clamping and an empty-grid fallback; the trilinear formula is the free `sampleTrilinearGrid(minimum, maximum, counts, values, position)` shared with the baked lightgrid; pinned by `[gi][probes]`, `[lightgrid]` |
| `GFX/LteFlares.hpp` / `.cpp` | Lens-flare / light visibility: `LensFlare`, `FlareSettings`, `ScreenFlare`, `screenEdgeFade` and `resolveScreenFlares` (clip-space projection, behind-eye/off-screen/`maxDistance` rejection, size `clamp(baseSizeScale*worldSize/w*0.5*height, min, max)`, edge fade, and occlusion by testing a small world box around the flare against the existing `HierarchicalDepthBuffer` - only `Occluded` hides); pinned by `[occlusion][flare]` |
| `GFX/LteWorldData.hpp` / `.cpp` | Static world-data model: `LightgridField` (baked probes sampled via `sampleTrilinearGrid`, `toProbeGrid()` into `IrradianceProbeGrid`), `FogVolume`/`FogVolumeScene` (`densityAt`/`scatteringAt` with box falloff and density-weighted scatter mixing) + `bakeFogVolume` (world-box `FroxelVolume` with per-cell `exp(-density*cellThickness)`), and `SkyShell` + `sampleSkyShell` (`CubemapImage` sky plus a yaw-scrolling cloud layer through `sampleCubemap`); pinned by `[lightgrid]`, `[fog][volume]`, `[sky][shell]` |
| `Material/LteTransparency.hpp` | The transparency seams (§5.6): `TransparencyQueue` (stable back-to-front ordering), `interleavedGradientNoise`/`hashedAlpha` (coverage equal to alpha) and `WeightedBlendedBuffer` with `accumulateWeightedBlended`/`resolveWeightedBlended`, asserted order-independent |
| `Material/LteSurfaceScript.hpp` / `.cpp` | The Lotte surface script (`.lss`), a rebranded Quake-style material text format: `ScriptParser` (line oriented, `std::istream`, diagnostics with line numbers, Quake spellings accepted as aliases), `writeSurfaceScripts()` for the canonical normalised form, `resolveTexturePaths()` and `toMaterial()`. It parses *our* format in two files and adds no dependency; `docs/graphics/MATERIALS.md` §3-§4 is the grammar and the divergence table, and §3.3 is a tutorial with nine complete surfaces (a wall, a two-pass glow, a scrolling sky, an animated liquid, a deforming banner, a decal, glass, a PBR panel and a converted Quake material). Core factors (`baseColour`, `metallic`, `roughness`, `emissive`, `emissiveStrength`, `normalScale`, `occlusionStrength`), surface factors and `textureSlot <slot> { ... }` named-slot bindings and `textureLayer <slot> <stack> { ... }` stack layers (path, sampler, texCoord, UV transform, factor, textureOp, textureMapping, mappingAxis, texFlags) plus legacy Phong/Assimp fields (`ambient`, `specularColour`, `transparent`, `reflective`, `reflectivity`, `shininess`, `shininessStrength`, `shadingModel`, `wireframe`, `opacity`, `scatter`, `colourWriteMask`, sampler wrapR/anisotropy/LOD extras) and stage texture-stack metadata parse into `SurfaceScript` and write back canonically; the complete model round-trips (comments alone are dropped, and the parser normalises `texturePaths` into writer order) |
| `Asset/LteGltfIO.hpp` / `.cpp` | glTF 2.0 import (JSON or GLB) into the same model: materials, samplers, textures, images-by-reference, accessor metadata with bounds, primitives with `VertexSemantic` streams, cameras, nodes (TRS, with the matrix form decomposed), skins and scenes; animation summaries plus accessor-backed channel clips (the Sandbox plays node TRS and material base-colour pointer clips). glTF 1.0 is detected and refused by name (§6.2 of the same note). Material extensions beyond the factor directives are documented in `docs/graphics/MATERIALS.md` §5.1; `KHR_texture_basisu` is gated by name (`UnsupportedExtension` when required or when no core fallback exists) but no Basis transcoder is shipped. **fastgltf is private to the `.cpp` and opt-in**: `qmake GLTF=1`, because it also needs simdjson and simdutf |
| `Asset/LteAssimpMaterial.hpp` / `.cpp` | Temporary Assimp material bridge: reads every documented `AI_MATKEY_*` property (legacy colours, reflectivity, wireframe, twosided, shading model, blend, opacity, shininess, shininess strength, refractivity, and every `TEXTURE(t,n)` stack with TEXBLEND/TEXOP/MAPPING/UVWSRC/MAPPINGMODE_U/V/TEXMAP_AXIS/TEXFLAGS) into the unified model plus a texture-path table; also reads modern Assimp PBR factor keys when present. The public header only forward declares `aiMaterial`, so retiring the run-time Assimp dependency deletes this one translation unit |

### The mesh pipeline - one type, three inputs, one file

| Header | Contents |
|---|---|
| `GFX/LteMeshData.hpp` / `.cpp` | `MeshData`: the CPU mesh the whole pipeline speaks - an interleaved vertex blob plus the `VertexLayout` that describes it, an index buffer, submeshes, optional `MeshPatch` topology and `batchSubmeshesByMaterial` batching. `pushVertex`/`setVertexChannel` write floats into whatever the layout says (`F2x16`, `UN8x4`, ...), so no importer writes packing code; `readAttribute`/`writeAttribute`/`toHalfFloat` are the conversion core |
| `GFX/LteMeshFormat.hpp` / `.cpp` | The `.lmesh` binary: magic, version, name, stride, channel list, vertex blob, big-endian indices, submeshes; the layout is rebuilt on read and compared against the stride. Compression and encryption are *device* composition (`ZstdCompressor`, `CryptoProxyDevice`), not format flags |
| `Asset/LteGltfMesh.hpp` / `.cpp` | **Opt-in with the importer (`GLTF=1`).** Accessors to `MeshData`: attribute semantics become channels, `GltfMeshOptions` picks each channel's storage, one mesh per primitive. Needs `importGltfFile()` (the bytes overload cannot resolve a sidecar `.bin`) |
| `Asset/LteAssimpMesh.hpp` / `.cpp` | `aiMesh` to `MeshData`: positions/normals/tangents/bitangents/8 UV sets/4 colour sets, per-bone `mWeights` inverted into per-vertex influences with a four-influence cap and renormalisation, and quads fan-triangulated. The only mesh file that includes an Assimp header |
| `GFX/LteMeshUpload.hpp` / `.cpp` | The last hop: `uploadMesh()` records the vertex and index buffer creations from a `MeshData` (payloads point at its bytes, so it outlives the commands), `UploadedMesh::view()` borrows the layout, `drawRangesOf()` turns submeshes into `MeshDrawRange`s |
| `GFX/LteSkinPalette.hpp` / `.cpp` | The joint palette: `jointWorld * inverseBind` per joint, `UploadedSkinPalette` recording the SSBO (one `mat4` per joint), and `texels()` producing the `RGBA32F` fallback image (four texels per matrix; two for a dual quaternion) |
| `GFX/LteMorphTarget.hpp` / `.cpp` | `MorphTarget`/`MorphTargetSet`: per-vertex position/normal/tangent deltas, clamped weights and the CPU weighted sum. The importer records glTF targets and default weights; the GPU delta buffer stays paired with the skinning palette rather than the vertex layout |
| `GFX/LteShadowMap.hpp` / `.cpp` | `DirectionalShadowMap`: an orthographic light camera, world-to-shadow coordinates, a bilinear-weighted 2x2 PCF tap, `visibilityPcss`/`visibilityVsm` soft-shadow references and normal/slope bias, plus `applyTo(FrameUniforms&)` / `applyTo(FrameUniforms&, cascade)`, which write the light matrices and the four lookup parameters into the forward frame block (an unconfigured map writes the "no map" flag); `SpotShadowMap`: one perspective spot camera using the same depth pass; `PointShadowMap`: six 90-degree face cameras (+X,-X,+Y,-Y,+Z,-Z) written into `FrameUniforms::pointViewProjection` with a light-indexed lookup block; `ShadowPass`: the depth-only pipeline + uniform (80 bytes with `worldOrigin`) + indexed draw into a target's depth image, plus the skinned palette overload using `shadow_skinned.vert.hlsl`. The forward fragment shader's transcription of the same lookups lives in `Shaders/lambert.frag.hlsl`, and `[shadow][point]`/`[shadow][skinned]` pin the halves; camera-motion shadow stability is still an open study (`docs/graphics/RENDERING_ROADMAP.md` §5.3) |

### `Gui/` and `GFX/` - geometry and draw vocabulary

| Header | Contents |
|---|---|
| `Gui/Core/LteGuiVertex.hpp` | `ColouredGuiVertex`, `TexturedGuiVertex`, `ColouredTexturedGuiVertex` with Kaldi `VertexDescriptor`s, and `appendGlyphVertices()` |
| `GFX/LteVertexFormat.hpp` / `.cpp` | Vertex layouts from a *channel set* instead of a struct per combination: `VertexChannel` (position, normal, tangent, 4 colour sets, 8 UV sets, two joint/weight sets, four custom channels), a `Kld::PrimitiveType` per channel with packing defaults, and `VertexLayoutBuilder`/`VertexLayout` computing offsets, stride and the `Kld::VertexDescriptor` Kaldi consumes. The FVF answer to the import permutation problem; `docs/graphics/MATERIALS.md` §8.1 |
| `Gui/Core/LteGuiRenderCache.hpp` | `GuiGeometryBatch<Vertex>` - CPU vertex/index cache that records create/resize/upload, bind and indexed draw commands, with an explicit sub-range |
| `Gui/Core/LteGuiRenderer.hpp` | GUI primitive vocabulary (`ColouredQuad`, `GradientQuad`, `TexturedQuad`, `ColouredTexturedQuadCorners` for angled sprites, ...), the abstract `GuiRenderer` with its bulk-submission helpers, and the clip contract: `supportsClipping()` (false by default, true for the Kaldi renderer), `pushClip(Gfx::PixelRect)` / `popClip()` in top-left pixels, nesting by intersection - the primitive a scroll area needs |
| `Gui/Core/LteGuiRenderable.hpp` / `.cpp` | Abstract `Renderable` node: local/accumulated z-index, two `updateRenderList()` overloads (optional min/max tracking), stable painting-order sort child-iteration callbacks, `rendersOwnChildren()` - the hook a container uses when it has to bracket its subtree (a scroll area's clip), which makes the flattened list leave that subtree to the node - and `visible()`, which takes a hidden widget's whole subtree out of the list (a hidden combo box used to leave its rows on the previous screen) |
| `Gui/Core/LteWidget.hpp` / `.cpp` | Abstract `Widget` base: `WidgetStateFlag` bitmask (`Enabled`, `Clicked`, `InMouseFocus`, `Expanded`, `Focused`), state index for per-state assets, normalized rectangle/hit test, hidden flag, `Elv::Util::Signal` state/position notifications and the backend-neutral `onClick()` / `onPointerMove()` / `onWheel()` / `keyPress()` / `timedUpdate()` hooks (a widget answers "did I use it" and lets a container forward what it does not want), where the motion hook is a no-op unless a control has to follow the pointer between press and release. Focus and tab order are here too - `selectable()` (the class-level answer), `tabStop` and `tabIndex` (the instance-level ones), `hasFocus()`/`setFocused()` over the `Focused` bit, `wantsFocusRing()` and `activate()` (what Space and Enter do) - because a focus router needs to ask every widget the same questions and no widget should have to remember to answer them differently A press can also carry modifiers the pointer path has no room for, so the scene sets `pointerModifiers()` before it delivers and a widget that cares - a list with Shift and Control - reads it. `pointerCursor()` is the host hint (`Arrow`, `Text`, `Hand`, resize shapes, `NotAllowed`); a widget overrides it, the scene reports the deepest hovered one, and the host draws it. `preferredSize()`/`autoSize()`/`adjustSize()` are the general sizing contract: the base asks every child for its preferred size at that child's position (so an arbitrary composite follows a measured caption), leaves override it (Label, Button) and a layout panel applies its dock rules; `setBounds(position, extent, BoundsSpecified)` changes only the named edges (`NoBounds` is the X11-safe spelling of "keep every edge") |
| `Gui/Core/LteTexturedWidget.hpp` / `.cpp` | Concrete display-only `TexturedWidget`: `GuiTextureBinding` plus an 8-entry `TextureCoordDuo` atlas table indexed by `Widget::stateIndex()`, rendered through `TexturedQuad`; click/animation/child hooks are no-ops for subclasses to override |
| `Gui/Controls/LteTextureView.hpp` / `.cpp` | Concrete display-only `TextureView`: one `GuiTextureBinding`, a normalized source window, `TextureFit` (`Stretch`/`Contain`/`Cover`), V-flip and tint, submitted as one `ColouredTexturedQuad`. It presents a `RenderSurface` image or a cached texture and never starts a render pass itself |
| `Gui/Core/LteGuiViewport.hpp` / `.cpp` | `GuiViewport` - the resolution-independent mapping: a virtual canvas (`ViewportSettings::canvas`, e.g. 800x600) fitted into the framebuffer by one uniform factor (`fit` keeps the whole canvas and letterboxes, `fill` covers the window and crops). It reports `scale` (real pixels per canvas unit), `visibleSize()` (the canvas the window shows, which grows when the window is not the canvas aspect) and `canvasOrigin()` (centred, negative when cropped), and converts points, lengths and `0..1` fractions in both directions. `uiScale` is a multiplier on the fitted factor; `minimumScale`/`maximumScale` are opt-in clamps, the seam a "big screens get more room" policy would plug into |
| `Gui/Controls/LteAbstractSlider.hpp` / `.cpp` | `AbstractSlider` - the shared base of `Slider` and `Dial`: one `RangeValue`, `setRange`/`setValue`/`setStops`/`clearStops`, `minimum`/`maximum`/`step`/`value`/`fraction`/`valueAtFraction`, the stop queries and the single `valueChanged` signal. A subclass owns only its gesture and its theme/painter |
| `Gui/Controls/LteSlider.hpp` / `.cpp` | `Slider` - the first continuous control: `minimum`/`maximum`/optional `step` with snapping and clamping, thumb-centre pointer mapping (press jumps and starts a drag, `onPointerMove()` continues it), horizontal or vertical travel, and a `valueChanged` signal that only fires on a real change. The clamp/snap arithmetic is `RangeValue` (`LteRangeValue.hpp`), and `fractionAt` is public so a subclass can tell a thumb press from a groove press. It draws through `ThemeElement::SliderTrack`/`SliderThumb` when the theme has them and falls back to `SliderStyle` quads otherwise. A theme may also answer `SliderFill`, which is revealed by cropping the *UV window* to the current fraction - that is what makes the wedge-shaped volume fader possible - and `setThumbBand` places the thumb along the short axis so the wedge keeps its gem in the low groove. Three looks, one widget: `SliderTrack`/`SliderTrackVertical` (gold ring), `SliderTrackPlain`/`SliderTrackVerticalPlain`, and the horizontal `SliderTrackWedge`; the vertical form never stretches the horizontal slab. `setTickFrequency()` plus `SliderTickStyle` draws range ticks on one or both sides of the groove; `[gui][slider][ticks]` pins the count. The fill/level indicator is off by default; `setFillVisible(true)` (or script `fill: 'wedge'`) opts in, and the Settings volume rows are the only demo that does. `setStops({1, 5, 15, 100})` makes the small-enum/gear form: values snap only to a stop, and the fallback painter draws one detent line per stop (`[gui][slider][stops]`) |
| `Gui/Core/LteRangeValue.hpp` | `RangeValue` - the clamp-and-snap model `Slider` had spelled out in its own members, extracted so a dial, a scroll bar and a progress bar share one implementation: `setRange`, `normalise` (step relative to the minimum), `setValue` (returns "did it move", no signal - the widget owns its notifications), `fraction`/`valueAtFraction`, plus optional explicit `stops` with equal fraction spacing and nearest-stop snapping. Stops are for small enums; for a large integer or fixed-point range keep the continuous form and scale its fraction on the consumer side |
| `Gui/Controls/LteScrollBar.hpp` / `.cpp` | `ScrollBar` - a `Slider` with the scrollbar parts (`ScrollTrack`/`ScrollThumb` via `setThemeElements`) and the scrollbar gesture: a press on the groove **pages** towards the pointer, only a press on the thumb drags, and the release of a page press does not jump the thumb. `pageFraction`, `pageUp()`/`pageDown()`; a vertical scroll bar puts fraction zero at the top, unlike a volume fader |
| `Gui/Controls/LteScrollArea.hpp` / `.cpp` | `ScrollArea` - the first user of the renderer clip: a content extent, a clamped offset, children placed in content space (pixels), and a render that brackets them with `pushClip(viewportRect())`/`popClip()`; bands for a vertical and a horizontal `ScrollBar`, hidden when the content fits, taken out of the viewport so content is never under a bar. It answers `rendersOwnChildren() == true`: the flat render list cannot bracket a subtree, so the area paints its own children (and the hook stops the list from recursing). Hit testing and hover are forwarded to the bars and the topmost child |
| `Gui/Controls/LteDial.hpp` / `.cpp` | `Dial` - a rotary range control on the same `RangeValue`: `setRange`/`setValue`/`fraction`, `fractionAt(offset)` maps a pointer angle to a value (screen angles: `0` right, clockwise positive, 7:30-4:30 sweep with a bottom gap that snaps to the nearer end), a press jumps and starts a drag, and the fallback draws a face quad, a segmented ring, ticks and a needle as `ColouredLine`s. A `Dial` skin from the theme replaces the face only; themed tick and needle sprites are drawn through angled textured quads, while the fallback ring/lines remain for a theme without those sprites. It shares `RangeValue::setStops` with the slider, so a stopped dial is the gear-like form: one tick per stop, and the needle can only land on a permitted value (`[gui][dial][stops]`) |
| `Gui/Controls/LteTabber.hpp` / `.cpp` | `Tabber` - a tab strip that *is* a `RadioGroup`: each header is a `Button` in the group, and the group's `selectionChanged` is the only path that changes the page (no second selected-index state machine). The strip divides its width equally, pages fill the rectangle below it, the current page is the only visible one, and clicks/hover are forwarded to a header or to the current page. The strip is a focus stop: Left/Right step, Home/End jump, and Ctrl+Tab works when the focus policy lets the key through. `[gui][tabber]` pins the exclusive check state, the page visibility, the keyboard step and the index bookkeeping on removal. `TabAlignment` moves the strip to any edge; `multiline` wraps headers into rows; `closable` draws a close glyph and emits `tabCloseRequested` without removing the tab itself. `[gui][tabber][layout]` pins the three |
| `Gui/Controls/LteDialog.hpp` / `.cpp` | `Dialog` - a `GroupBox` frame (drawn, not owned in the tree), a message `Label` and a row of `Button`s each carrying an integer result; clicking one sets `lastResult`, emits `finished(this, result)` and closes unless `setClosesOnResult(false)`. `Accepted`/`Rejected` are the conventional results; `defaultResult()` marks a confirmation, but nothing activates it yet (no focus router). `[gui][dialog]` pins the centred row geometry, the result contract and the closed/disabled swallowing |
| `Gui/Controls/LtePopupHost.hpp` / `.cpp` | `PopupHost` - the surface content draws on when it has to *escape* its owner, as a **stack**: `open()` replaces the base, `push()` puts a submenu on top, `closeTop()` peels one level (Escape), `close()` dismisses all, and `widgetAt()` answers the *topmost* level under the point so a press on a parent while its child is open still reaches the parent. Levels are drawn bottom to top (`zIndex 1000`, `rendersOwnChildren()`), the host takes a press before any control, a press outside every level dismisses the stack and reports where it landed (`dismissedAt`), a release never dismisses (the press is the decision, and a menu opened by that press must survive its release), and `levelClosed(Widget*)` lets an owner reset per-level state. Owned by the scene, handed to controls through `GuiScene::popups()`; the note is `docs/gui/CONTROL_MODEL.md` §3 |
| `Gui/Controls/LteSplitter.hpp` / `.cpp` | `Splitter` - a two-pane container and its draggable divider. One pixel position with `minSize`/`minExtra`, `setSplitPosition()`/`setSplitRatio()`, `paneRect()`/`dividerRect()`, live drag with the grab offset preserved, arrow/Home/End nudging (Shift moves four steps), presses outside the divider forwarded to the pane under them, and a `splitPositionChanged` signal. The divider is a `Panel` in the existing theme vocabulary (`InMouseFocus` hover, `Clicked` drag, `Focused` keyboard) with a three-dot grip; `[gui][splitter]` pins the arithmetic, both minimum clamps, the tiny-rectangle squeeze, the drag and the pane forwarding. A splitter positions two named children; the N-child edge layout is `DockPanel` |
| `Gui/Core/LteDockPanel.hpp` / `.cpp` | `DockPanel` - docking at the container level, because the tree has no parent pointer: an ordered child list where each child names an edge (`DockStyle::Top/Bottom/Left/Right/Fill/NoDock`) and a thickness (zero uses the child's current axis size). Edges consume the remaining rectangle in insertion order; `Fill` is laid out last whatever its position, and `NoDock` is left alone. Padding insets the whole rectangle, hidden children are skipped, and a strip larger than the panel clamps instead of inverting. Presses go to the topmost child under the pointer and the release follows it; motion and focus reach the children through the ordinary walk because the panel does not paint its children itself. An optional `Panel`-themed background; `[gui][dock]` pins the order, Fill-last, thickness, padding, clamping and the press path. A `Dock` property on *any* widget is available through `LayoutPanel`; `DockPanel` keeps its own per-child values |
| `Gui/Core/LteAnchorPanel.hpp` / `.cpp` | `AnchorPanel` - the other half of the layout container vocabulary. Each child names edges (`Anchor::Left/Top/Right/Bottom`) and the panel captures its current margins at add time; a single edge keeps the child's size while preserving that margin, two opposite edges stretch it, and no anchor leaves it alone. `setChildAnchors()` recaptures from the current rectangle, `recaptureMargins()` does so without changing the bits, and the press/background/child-iteration paths are `DockPanel`'s. `[gui][anchor]` pins the one-edge, two-edge, corner, unanchored and late-anchor cases. Per-widget anchors are available through `LayoutPanel`; `AnchorPanel` keeps its own per-child values |
| `Gui/Core/LteLayoutPanel.hpp` / `.cpp` | `LayoutPanel` - the general container the parent/ordered-child work was for. `Widget` now carries `parent()`, `dock()`, `dockSize()` and `anchors()`; the panel reads those properties instead of a per-child table. Edges consume the remaining rectangle in insertion order, `Fill` goes last, anchors/manual children use the **full** panel rectangle, and a dock wins when both are set. Anchor margins are captured when the child is added or when its `anchors()` mask changes, so a resize preserves them. `[gui][layout]` pins the mixed dock/anchor/manual case, dock precedence, zero thickness, Fill-last, anchor recapture, parent set/clear and press forwarding. Its `preferredSize()` sums docked edges and takes the largest fill/edge extent, so a composite `setAutoSize(true)` follows its children; `[gui][layout][autosize]` pins it |
| `Gui/Core/LteLayoutPass.hpp` / `.cpp` | `layoutTree(root)` - the universal pass. It calls each widget's virtual `layout()` and then recurses, so the scene never enumerates container types. `Widget::layout()` is the generic implementation: it reads the per-widget dock/anchor properties of an arbitrary container's children, which means a custom container participates without a `LayoutPanel`. `DockPanel`, `AnchorPanel`, `LayoutPanel`, `Splitter`, `ScrollArea` and `Tabber` override the hook. The pass is idempotent because placement is guarded. `suspendLayout()`/`resumeLayout()` batch a container's own work; the nested count means an intermediate resume does not re-flow. `[gui][layout][pass]` pins a non-layout-overriding container, nested containers and a resize; `[gui][layout][suspend]` pins the batch |
| `Gui/Core/LteLayoutTransaction.hpp` / `.cpp` | `LayoutTransaction` - a tree-scoped RAII transaction: suspends every `Widget` in a subtree on entry, makes `layoutTree()` a no-op for that root and its descendants while alive, and on the outermost exit resumes with `layoutNow = false` and runs exactly one pass. Nested transactions join the outer one. `[gui][layout][transaction]` pins suspend/resume, the single pass, nesting and a still `LayoutPanel` |
| `Gui/Core/LteFlowLayout.hpp` / `.cpp` | `FlowLayout` - left-to-right packing that wraps: children at `preferredSize()` (zero axis falls back to current size), wrapper at the inner edge, rows sized by their tallest child, `rowAlignment` offset without stretching, padding/gaps, oversized child clamped, hidden children skipped, click forwarding like `LayoutPanel`. `preferredSize()` is the single-row strip. `[gui][layout][flow]` |
| `Gui/Core/LteTableLayout.hpp` / `.cpp` | `TableLayout` - explicit cells `(column, row, columnSpan, rowSpan)` with `TableTrack` policies per column/row (`Auto`, `Absolute`, `Percent`, `grow` by `weight`), span shortfall distributed across the spanned `Auto` tracks by increasing span, `fill` cells stretching to the cell, hidden/out-of-range cells skipped, natural `preferredSize()`. `[gui][layout][table]` |
| `Gui/Core/LteTextMeasureCache.hpp` / `.cpp` | The host's `TextMeasurer` alias (moved out of `LteLabel.hpp`, which includes this header) plus `TextMeasureCache`: bounded FIFO cache keyed by text, family, size, effective weight and italic (colour/decorations do not invalidate), `measurer()` to install on labels/fields, hit/miss counters, capacity zero disables. `[gui][layout][measure]` |
| `Gui/Controls/LteToolTip.hpp` / `.cpp` | `ToolTip` - a timed, click-through hint. `Widget::toolTip()` carries the text; the scene's one tooltip is a root child at z-index 2000, above the pop-up host, with `hover(widget)`/`tick(dt)`/`hide()`. It waits `initialDelay`, places above the widget (below at the top edge, clamped), hides after `autoPopDelay` and stays suppressed for that widget until the pointer leaves, and uses `reshowDelay` when the pointer returns quickly. `ToolTipStyle::maximumWidth` wraps the caption at spaces, then inside an over-wide word, so a long hint cannot leave the body. `onClick()` hides and returns **false**, and the scene hides it on every press, key and wheel, so the click still reaches the control underneath. Body `ThemeElement::ToolTip`, caption `ThemeTextRole::ToolTip`; `[gui][tooltip]` pins the clock, auto-pop suppression, the reshow delay, placement flips, wrapping and click-through. `Widget::toolTipTitle()` adds a bold title line above the caption (a title-only hint is valid), `Widget::setToolTipIcon()` adds an info/warning/error square, and `Widget::setShowToolTipAlways(true)` makes the shown hint ignore `autoPopDelay` until the pointer leaves. `ToolTipStyle::balloon` adds a triangular tail that flips with the body and points at the target; when the body has a theme skin, the tail is rasterised from one-per-row textured quads sampled from that skin, so it follows the body art and tint instead of a flat fallback colour. `Widget::setToolTipDelays(initial, reshow, autoPop)` overrides the clock for one widget, with negative values falling back to the style. `[gui][tooltip][title]` pins the title and `ShowAlways`; `[gui][tooltip][balloon]` pins the icon glyph, the tail direction, the flip and the textured tail; `[gui][tooltip][delay]` pins per-widget delays |
| `Gui/Controls/LteListBox.hpp` / `.cpp` | `ListBox` - the row engine every list-shaped control shares: `currentIndex`, `topIndex` and `itemHeight`, with `visibleCount()`, `contentHeight()`, `maximumTopIndex()` and `ensureVisible()` derived from them. Press selects and drags, a release on the selected row emits `activated` (Enter does too), the wheel moves three rows, arrows/Home/End/PageUp/PageDown move the selection with the view following, and the body is one `Panel` skin with idle rows transparent, a hovered row drawn like a hovered `Button` and the selected one like a pressed `Button` - no new theme element. `[gui][list]` pins the viewport arithmetic, the hit test after a scroll, the wheel, the keyboard and the clamping. Rows, the highlight bar and the scroll indicator all live inside `frameBorders()`, so nothing is ever drawn on the border art; the body is the theme's `TableView` skin drawn nine-sliced (`drawSkin`), with a flat panel and border from `ListBoxStyle` when the theme has no art for it - the two agree because `frameBorders()` and the nine quads call the same `clampedBorders()`. A hovered row is drawn in `itemTextHover` and underlined, so the next click has an unmistakable target The rows are laid out inside the frame *and* the `contentPadding` gap, so the first row, the highlight bar and the scroll indicator never sit on the art; the pop-up is sized rows + bands + that padding. The body part is the same full-bleed frame the text fields wear (`frame_text`), because a tile with a transparent margin slices into a thick rim that matches nothing else. Selection is a *set* with a policy: `SelectionMode` is `NoSelection`, `One`, `MultiSimple` (a press toggles) or `MultiExtended` (Shift ranges from an anchor, Control toggles, a plain press picks one), and every press, drag and arrow funnels into one `selectRow()` so the modes cannot disagree; `selectedIndices()`, `setSelected()`, `selectAll()`, `clearSelection()` and a `selectionChanged()` signal are the programmatic side, and `setSelectionMode()` clamps a selection the new mode cannot represent. The rows come from `rowCount()`/`rowText()` - the one place the widget talks about them - so a subclass can answer from anywhere, which is how a virtual list holds nothing; `contentTopInset()`, `paintRowBackground()`, `paintRowContent()` and `paintAboveRows()` are the drawing hooks a list view overrides. `[gui][list]` pins each policy, the anchor arithmetic, the drag-as-scrub case and that every selected row is drawn highlighted. `setRowHeightProvider()` replaces the fixed pitch with a function of the row index: `visibleCount()` becomes a fit calculation, `contentHeight()` a sum, `rowRect()`/`indexAt()`/`ensureVisible()` use row offsets, and `maximumTopIndex()` lets the last row reach the top. `ListRowIcon` is an atlas region plus a size; the single-column content draws it at the row's left and starts the caption after it (a list view's cells remain its own), and `setRowIcons()`/`setRowIcon()` keep the vector aligned with the item list. `[gui][rows]` and `[gui][icon]` pin the arithmetic and the quad. `ItemModel` is the shared read-only row source (`count`/`text`/`icon`/`height`/`cells`), installed with `setModel()`; it now derives from `AbstractItemModel`, and new sources can derive from `AbstractListModel`/`AbstractTableModel` directly. `StringItemModel` is the vector-backed compatibility implementation, model signals re-clamp automatically (`refreshModel()` remains the silent-mutation escape hatch), and `setItems()` clears the model. `setMultiColumn(true)` flows rows top-to-bottom into columns of `ListBoxStyle::columnWidth`, with `firstColumn()`/`setFirstColumn()` and horizontal wheel paging; hit testing and row rectangles use the same flow. `[gui][listbox][model]` and `[gui][listbox][multicol]` pin both. `ListOverflow` closes the viewport: `Scroll` (default) clips the rows to the content rectangle with `GuiRenderer::pushClip`/`popClip` and lets the wheel/keys scroll, `Truncate` clips and pins the viewport to the top (only complete rows), and `Expand` is the legacy unclipped mode; a partially visible row keeps its clipped highlight but not its text, and a renderer without a scissor skips that row entirely instead of spilling it. `[gui][list][overflow]` pins the clip, the fallback and the policy transitions. |
| `Gui/Controls/LteCheckedListBox.hpp` / `.cpp` | `CheckedListBox` - a `ListBox` whose rows carry a `CheckState` (`Unchecked`/`Checked`/`Indeterminate`), a check column (`checkRect()`), a press-on-box toggle that swallows its release, `setCheckState()`/`toggleCheck()`/`checkedCount()` and `itemCheckStateChanged`. The box, border and tick are quads/lines, so no new texture is required. `[gui][checkedlist]` pins the toggle and the signal |
| `Gui/Models/LteBinding.hpp` / `.cpp` | `BindingList` + `CurrencyManager` + `BindingValue<T>`/`TwoWayBinding<T>` - the small change-notification stack: the list emits `changed`/`itemChanged`/`inserted`/`removed`, the manager observes one list and clamps a cursor, and the scalar binding gives a widget property a two-way connection with a re-entrancy guard. `ListBox::bindCurrentIndex()`, `ComboBox::bindCurrentIndex()` and `TextInput::bindText()` are the widget helpers. This is not the item-model stack; see the model rows. `[gui][binding]` pins the one-way and two-way paths |
| `Gui/Models/LteItemModel.hpp` / `.cpp` | The model vocabulary: `AbstractItemModel` (stable `ItemIndex`, `parent`/`sibling`, row/column counts, `data(index, role)`, `flags`, `headerData`), `ItemRole`/`ItemData`, `AbstractListModel`, `AbstractTableModel`, the vector-backed `StringItemModel`/`StringTableModel`, the hierarchical `StringTreeModel`/`StringTreeNode` (retained nodes keep their id across a root rebuild), and the compatibility `ItemModel` that now derives from `AbstractListModel`. Changes are `modelReset`, `rowsInserted`/`rowsRemoved`/`rowsMoved`, `dataChanged` and `layoutChanged` through `Elv::Util::Signal`. `[gui][model]` pins indexes, roles, compatibility and model-backed lists. |
| `Gui/Models/LteProxyModel.hpp` / `.cpp` | `AbstractProxyModel` owns a source, connects its signals through `Elv::Util::ScopedConnection`, and leaves `mapToSource()`/`mapFromSource()` to the subclass; `SortFilterProxyModel` adds role/column filtering and numeric-or-text sorting with both mapping directions. A source structural change rebuilds the mapping and emits `modelReset` (conservative because a filter can move an unrelated row). `[gui][model][proxy]` pins the mapping and reset propagation |
| `Gui/Models/LteSelectionModel.hpp` / `.cpp` | `SelectionModel` - the shareable selected-row set. `setSelected()`, `setRows()`, `selectAll()`, `clear()`, `isSelected()`, `indices()` and one `changed` signal; it stores row numbers only, because the view owns the current row and the row count. `ListBox::setSelectionModel()` (and therefore `ListView`/`TreeView`) publishes the local selection and applies remote changes with a re-entrancy guard. `[gui][selection][model]` pins two views sharing one set |
| `Gui/Models/LteSelectionScope.hpp` / `.cpp` | `SelectionScope` - keeps a `SelectionModel` attached to source items through a `SortFilterProxyModel`. It captures the selected proxy rows as source `ItemIndex`es, and on a proxy `modelReset` maps those indexes back with `mapFromSource()` (filtered rows simply do not restore). `[gui][selection][proxy]` pins a selection that follows its source item through ascending and descending sorts |
| `Gui/Models/LteHierarchicalSelection.hpp` / `.cpp` | `ItemSelectionModel` - an index set for tree selections (row numbers cannot name a node under several parents) - and `HierarchicalSelectionScope`, which captures each selected node as a root-to-leaf `ItemIndex` chain and restores it after a reset by internal id, falling back to parent-local row/column. `[gui][selection][hierarchy]` pins a child that follows its parent through a root reorder. |
| `Gui/Controls/LteListView.hpp` / `.cpp` | `ListView` - a `ListBox` with columns: `setColumns()` (`ListViewColumn` = caption, width, align, where a width of zero takes whatever is left), `setRows()` with one vector of cells per row, `setCellText()`/`cellText()`, a header strip whose height is reported through `contentTopInset()` so the list's own `visibleCount()`/`rowRect()`/`indexAt()` and scroll indicator all start below it, `columnRect()`/`columnAt()` for the layout, and `columnClicked(int)` for a press on the header (which selects no row and swallows its release). A row's text for the base class is its first cell, so the inherited selection, signals and input keep working. `setVirtualRows(count, provider)` makes it virtual: the view holds no rows, `rowCount()`/`rowText()` ask the source, and only the rows being painted are asked for (cached per row, so a row of eight cells costs one call); a new count re-clamps the selection, a cell write is the source's business while the mode is on, and `setRows()` leaves it again. `setTextMeasurer()` installs the host's `TextMeasurer` and makes a cell (or a header caption) that is too wide end in an ellipsis - cut on code points, never bytes, and never shortened without a measurer, because guessing a width is worse than overflowing. `[gui][listview]` pins the column arithmetic, the header inset, the header press and that a row draws one block per non-empty cell. `setCellIcon(row, column, ListRowIcon)` draws an atlas region at the start of the cell and shifts that cell's text, keyed by `(row, column)` so a virtual view can supply icons for the rows it is about to paint; `clearCellIcons()` empties the map, and a new row set or virtual count clears it. `[gui][listview][icon]` pins the quad and the shifted caption. `setModel()` accepts the shared `ItemModel`; its `cells(row)` supplies the columns and `cellText()`/`itemText()` read through it, while `setRows()` and `setVirtualRows()` each leave the other source. `[gui][listview][model]` pins the model cells. `ListViewGroup` inserts a header row before its items (ungrouped rows follow); `moveColumn()`/`setColumnOrder()` reorder the display without touching the cell data; `ListViewColumnBlock` is the second header band spanning a run of columns. `[gui][listview][groups]` pins all three. |
| `Gui/Controls/LteGrid.hpp` / `.cpp` | `Grid` - the 1.0 table control on the item models: virtual (asks `rowCount`/`columnCount`/`index`/`data`/`flags`/`headerData` only for what it draws or measures), `GridCell`/`GridRange` rectangular selection with `SelectionMode` (`NoSelection`/`One`/`MultiExtended`, Shift extends), keyboard and pointer navigation with a scroll-into-view band, frozen rows/columns, per-column widths and `autoSizeColumn()` over the visible rows through `TextMeasurer`, a `TextInput` cell editor gated by `ItemFlag::Editable` with an optional validator and `lastEditError()`, host-callback TSV clipboard with optional headers, and sorting through an installed `SortFilterProxyModel` with the current cell following its source index across sort/filter resets. Deferred: variable row heights, column reorder, non-text cell types, Ctrl-toggle selection, themed skins, accessibility adapter. `[gui][grid]` |
| `Gui/Access/LteAccessible.hpp` / `.cpp` | The accessibility contract: `AccessibleRole`/`AccessibleStateFlag`/`AccessibleAction` with name tables and parsers, `AccessibleInfo` (what a widget reports), `AccessibleNode`/`AccessibleNodeRef` (a recording snapshot node, widget or item), `buildAccessibleTree()`/`findAccessibleNode()`/`flattenAccessibleTree()`, and `AccessibilitySession` - `snapshot()`, `performAction()`/`setFocus()` requests, `notifySelectionChanged()`/`notifyValueChanged()`/`notifyNameChanged()`/`notifyStateChanged()`/`announce()` on one `event` signal, focus synchronised from `FocusRouter::focusChanged`. Per-control models live on the controls (`AbstractButton`, `RadioButton`, `Label`, `TextInput`, `ComboBox`, `ListBox`/`ListView`/`TreeView`, `Grid`, `AbstractSlider`, `ProgressBar`, `ToolTip`, `GroupBox`, `Dialog`); `Dialog::setFocusRouter()` gives `open()`/`close()` their focus scope. Deferred: OS adapters (AT-SPI/UIA/NSAccessibility) and roles for menus/tabber/splitter/scrollbars. `[gui][access]` |
| `Gui/Controls/LteTreeView.hpp` / `.cpp` | `TreeView` - a hierarchy flattened into the `ListBox` row engine. A `TreeNode` is a caption, an icon (`ListRowIcon`), an `expanded` flag and children; the view flattens only the visible subset and answers `rowCount()`/`rowText()` from it, so scrolling, selection, hit testing and the body art stay the list's. Expanding rebuilds the rows and keeps the current *node* selected; folding an ancestor selects the folded node. `Right` expands or enters the first child, `Left` collapses or backs to the parent; a press on the triangle toggles without selecting and swallows its release, a double click toggles the row. The row painter draws the indent, the expander triangle (`TreeViewStyle`), the node icon and the caption. `[gui][tree]` pins the flattening, the selection identity across a fold, the expander geometry and the horizontal keys. `TreeNode::childLoader` is the lazy source: `hasChildren()` is true while a loader is pending, the first expansion runs it once and replaces the children, and a loader that returns none leaves a leaf. `[gui][tree][lazy]` pins the one-shot load. Check boxes (`setCheckBoxes()`, `CheckState`, `checkBoxRect()`, parent tri-state propagation), type-ahead (`typeAhead()`/`clearTypeAhead()`), a drag gesture (`beginDrag`/`updateDrag`/`drop`/`moveNode`) and selection that survives a collapse are additive; `[gui][tree][check]`, `[gui][tree][typeahead]`, `[gui][tree][drag]` and `[gui][tree][selection]` pin them |
| `Gui/Controls/LteTreeModelAdapter.hpp` / `.cpp` | `TreeModelAdapter` - a lazy bridge from a hierarchical `AbstractItemModel` to `TreeNode` roots. It makes one node per model row, reads `Display`/`Decoration`, and sets a `childLoader` that asks `rowCount()`/`index()` only on first expansion. Nodes are keyed by `ItemIndex` internal id, so a source reset for retained nodes reuses the same `TreeNode` and keeps its expansion state; already-loaded children are reconciled, and new nodes get fresh pointers. A source structural signal emits `rootsChanged`; `refresh()` is the silent-mutation escape hatch. `StringTreeModel` and `StringTreeNode` are the small concrete model in `Gui/Models/LteItemModel.hpp`; `[gui][tree][model]` pins the index/parent, the view path and identity across a reset |
| `Gui/Controls/LteMenu.hpp` / `.cpp` | `Menu` + `MenuBar` - the first pop-up that is not a list. `MenuItem` is a caption, an enabled flag, a separator or a submenu (no per-item widget); `Menu` draws one `MenuItem`-styled row per entry, skips separators and disabled rows with the keyboard, and opens a submenu as a *second level on the host's stack* (`Right` or a hover), placed beside the parent row and flipped left when the surface has no room. `triggered(Menu*, int)` reports the commit; Enter/Space commits, Left closes the child, Escape is the host's. `MenuBar` owns its menus and their titles, opens below a title (above when the bar is at the bottom), switches on hover while a menu is down, and uses the host's `dismissedAt` point to switch when the click that dismissed a menu landed on another title. Theme elements `MenuBar`/`Menu`/`MenuItem` (state `InMouseFocus` for the current row, `Clicked` for the open submenu row); fallbacks in `MenuStyle`/`MenuBarStyle`. `[gui][menu][popup]` pins the stack, the Escape/Left peel, the row arithmetic, the submenu placement and the bar's press/hover switching. **Mnemonics** are the reference's ampersand syntax (`&File`, `&&` literal): the marker is stripped from the painted caption, underlined through the measurer, and `mnemonicIndex()`/`activateMnemonic()` expose it; `MenuBar::keyPress` consumes Alt+letter and F10, and an open menu gives its own rows the first refusal. **Title overflow** reserves `MenuBarStyle::overflowWidth` for a chevron; the hidden titles become a normal `Menu` (`overflowMenu()`), and choosing one opens that title's menu. **Rows** can also carry a leading `ListRowIcon` or a check/radio mark (`MenuItem::makeCheck`/`makeRadio`, `setItemChecked`, `setItemIcon`): the column is reserved only when some row uses it, and the icon wins over a mark. `[gui][menu][glyph]` pins the leading column, the glyphs and the icon quad; Left/Right move between bar titles while a menu is down. **Merging** is `Menu::merge(source)`: each source row's `MenuMerge` (`Add`/`Replace`/`Remove`/`MergeItems`) matches by `MenuItem::mergeKey` (or caption), recursively for submenus; `[gui][menu][merge]` pins the four actions and the unmatched cases |
| `Gui/Controls/LteMenuMergeCoordinator.hpp` / `.cpp` | `MenuMergeCoordinator` - the scene-owned merge policy around the row operation. `setBase()` snapshots the base rows, `addSource()` registers menus in merge order (duplicates and the base itself are ignored), and `rebuild()` restores the snapshot before merging every source, so an `Add` never stacks on a second rebuild. `captureBase()` adopts a deliberate base edit. It never owns a menu; the scene/bar keeps them alive. `[gui][menu][merge]` pins the snapshot, duplicate-source, remove-source and recapture cases |
| `Gui/Controls/LteMenuCommandRouter.hpp` / `.cpp` | `MenuCommandRouter` - stable command routing for rows a merge can move. `MenuItem::command` is the identity; `bind()` installs a handler, `attach()` subscribes to a menu's `triggered` signal and `dispatch()` runs the handler by name. It owns no menus, disconnects on destruction, and ignores duplicate attaches. `[gui][menu][command]` pins a merged row routed after its index changes |
| `Gui/Controls/LteComboBox.hpp` / `.cpp` | `ComboBox` - a **field**, not a button: it paints its own header as a frame (`ThemeElement::ComboBox`) with the drop-down marker (`ThemeElement::ComboBoxArrow`) at the right and the caption inset inside both, plus a `ListBox` handed to the `PopupHost` while open. `popupRect()` derives the list size (`min(items, maxVisibleItems)` rows, header width or `dropDownWidth`) and the placement (below, flipped above when only that side has room, clamped otherwise); a press inside the list selects and commits, a press outside is the host dismissal, the wheel scrolls the open list, and the keys split by state: arrows move the selection while closed, Enter opens, the list owns them while open and Escape closes. Hover and press light the frame a little; nothing else changes, because a combo is a value that can be changed, not a push button. The marker fills the strip between the frame bands and keeps the tile's aspect ratio (`sourceSize`), so a theme can change its shape but never squash it, and it points up while the list is down through `WidgetStateFlag::Expanded` - a state, not a widget flag, so the same `(element, state)` lookup that paints a hovered button picks `tri_up`. `[gui][combo]` pins the placement, the commit, the key split and the marker state A themed frame is drawn with `fittedBorders()`, so its bands yield to the caption instead of letting a centred line spill over the art; the caption is placed with the same bands the frame was drawn with. `ComboBoxMode::Simple` keeps the list inline below the header, drawn and hit-tested by the combo itself; `DropDown`/`DropDownList` retain the pop-up path. `[gui][combo][simple]` pins it. `setModel(model, column)` uses the new item-model stack for both the drop-down text and the committed caption; `setItems()` remains the string path. |
| `Gui/Controls/LteFormValidator.hpp` / `.cpp` | `FormValidator` - the focus-leave policy over `FocusRouter`: `addField()` for a `TextInput`/`ComboBox` (rule over the text / current item) or any widget (`FieldRule`), `setMode()`, `setParent()` for `Inherit` across nested validators, `validateField()`, `validateAll()` (own fields then children), `isValid()`, `firstInvalid()`, `removeField()`/`clearFields()`. A field that holds an error re-validates on `textChanged`/`currentChanged`; errors go through the installed `ErrorProvider` or straight to `Widget::setErrorText`. Installs the router's focus guard: `PreventFocusChange` refuses the move while invalid and Tab is consumed in place. `[gui][validation]` |
| `Gui/Controls/LteErrorProvider.hpp` / `.cpp` | `ErrorProvider` - per-widget errors with one source of truth: `setError`/`clearError`/`clear`/`errorText`/`tracks`/`hasErrors`/`errorCount`/`errors` and `errorChanged(Widget*, bool)`; the message lives on the widget (`Widget::setErrorText`, `Invalid` + `errorText` in the accessibility tree), and `ToolTip` shows it in preference to the help hint. `render(GuiRenderer&)` is the host-invoked decoration pass (like the focus ring): an `ErrorProviderStyle` badge (left/right, size, padding) with a drawn exclamation mark plus a bottom underline, the `ErrorIndicatorSide` name table, and `applyColourTokens()` adopting `ThemeColourTokens::error` (light/dark/high contrast, 4.5:1 floor). `[gui][error]` |
| `Gui/Controls/LteAutoComplete.hpp` / `.cpp` | `AutoComplete` - completion for one `TextInput`: `AutoCompleteMode` (`none`/`suggest`/`append`/`suggest-append`) and `AutoCompleteSource` (`none`/`custom-source`/`list-items`) with name tables; candidates from a string list, an `AbstractItemModel` column or a `CompletionProvider` callback, prefix-matched ASCII case-insensitively (`completionHasPrefix`), source order, duplicates dropped. `Suggest` shows a `ListBox` on the scene `PopupHost` (below/above/clamped, Up/Down/Enter/Tab/Escape, `accept()`); `Append` inserts the first longer candidate's suffix selected in place (`prefix()`, typing replaces it, Right/End keep it, Escape removes it, Backspace/Delete consume it without re-append, Ctrl+Z takes the suffix back first); keys arrive through `TextInput::setKeyHook`. `ComboBox::setAutoCompleteMode()` is the `ListItems` path (type-ahead selection, a repeated character cycles, the prefix clears on focus loss). OS sources and an editable combo are deferred. `[gui][autocomplete]` |
| `Gui/Core/LteKeyEvent.hpp` | The keyboard seam Lotte states instead of taking a windowing dependency: `KeyCode` (the editing subset: arrows, Home/End, Backspace/Delete, Enter/Tab/Escape, PageUp/PageDown), `KeyModifier` as a bitmask with `hasModifier()`, `KeyEvent` and `keyCodeName()` |
| `Gui/Controls/LteLabel.hpp` / `.cpp` | `Label`, the display primitive every other control is partly made of: one class with three content kinds (`Colour`, `Texture` from a `GuiTextureBinding` + `TextureCoordDuo` atlas region, `Text`). Text is handed to the application-installed `TextPainter` as a `TextBlock` (text, attributes, rectangle, alignment, optional caret and a `TextRange` selection with its plate colour), because glyphs come from `Text::TextRenderer` and not from `GuiRenderer`. `TextRange` is the half-open UTF-8 byte range a caret and a selection share; the painter draws the plate because it is the only side that knows where a byte lands. Display-only: a click is not consumed. **Animated textures** are a frame table: `setAnimation()` stores atlas regions and a per-frame duration, `playAnimation()`/`pauseAnimation()`/`stopAnimation()` control the clock, `advance()`/`timedUpdate()` move it, `frameChanged` reports the sampled frame and `animationFinished` fires once for a non-looping table. `setAnimationGraph()` switches to the branching `LabelAnimationGraph`; its `stateChanged`/`frameChanged`/`stateFinished` are relayed into the label. `TextMeasurer` (declared in `Gui/Core/LteTextMeasureCache.hpp` next to the cache that wraps it) is the host's `std::function` that answers a text's size in the same pixels the painter draws in, so a widget can fit text into a box (or map a pointer to a caret) without owning a font. `[gui][label][animation]` pins the frames, loop, finish and stop; `[gui][label][animation][graph]` pins a predicate branch and a finish transition. |
| `Gui/Controls/LteLabelAnimation.hpp` / `.cpp` | `LabelAnimationGraph` - a branching state machine over atlas frame tables. Each `LabelAnimationState` has frames, a duration and a loop flag; `addTransition(from, to, predicate, onFinish)` creates an ordered branch. `setState()` selects, `play()`/`pause()`/`stop()` control the clock, `advance()` moves frames and evaluates transitions, and `stateChanged`/`frameChanged`/`stateFinished` report the branch. The graph is data plus host predicates, not a sprite editor or a second renderer. |
| `Gui/Controls/LteWidgetAnimation.hpp` / `.cpp` | `WidgetAnimationGraph` - the scene-level counterpart of `LabelAnimationGraph`: a predicate-driven state machine whose states set a clip on several labels (weak pointers, so the graph does not own them) and run callbacks; `setState()` enters the tracks, `advance()` moves the shared clock, and `stateChanged`/`stateFinished` report the branch. `[gui][label][animation][widget]` pins two labels moving together and a timed state stopping the clock. |
| `Gui/Controls/LteButton.hpp` / `.cpp` | `AbstractButton` - the interaction machine almost every control inherits: `Enabled`/`Clicked`/`InMouseFocus` bits, `isDown()`/`isHovered()`, click on release inside, `pressed`/`released`/`clicked` signals, `ButtonCheckState` with checkable/tri-state/auto-exclusive modes, `hoverHighlights()` (a button may keep its idle face while hovered), a composed `Label` caption, and virtual `paintFace()`/`paintContent()`/`onPress()`/`onClicked()`. `Button` adds the themed-or-flat face. No keyboard activation until the focus router exists `captionInset()` is the one number the caption's rectangle and `preferredSize()` both use - which is how a check box's glyph grows a self-sizing box by exactly the space the caption is shifted by - and `setAutoSize(true)` wears the measured caption plus that inset.
| `Gui/Controls/LteCheckBox.hpp` / `.cpp` | `CheckBox` = `AbstractButton` + a glyph + the caption label, with `CheckBoxStyle` (box, mark, size, gap) and a theme skin path (`CheckBox`/`TickBox`). `RadioButton` = `CheckBox` with a dot glyph that cannot be clicked off. `RadioGroup` keeps one member checked through each member's `toggled` signal (`ScopedConnection`, so a dead button is never delivered to) and exposes `checkedIndex()`/`setCheckedIndex()`/`selectionChanged` |
| `Gui/Controls/LteProgressBar.hpp` / `.cpp` | `ProgressBar`: a display-only track and fill over `[minimum, maximum]`, horizontal (left-to-right) or vertical (bottom-up, like a vertical slider), themed through `ProgressTrack`/`ProgressFill` or `ProgressBarStyle`. The percentage caption is composed, not built in - a number format belongs to the spin box. `setMarquee(true)` switches to a moving band; `advance(dt)` moves it and `marqueePhase()` reports the position; `[gui][progress][marquee]` pins the travel |
| `Gui/Controls/LteGroupBox.hpp` / `.cpp` | `GroupBox`, the container primitive: a titled frame (style or `Panel` skin) that owns children through `std::shared_ptr` in insertion order, with the `RootNode`'s add/remove/iterate API and the title as a composed `Label`. Children keep the rectangles they were given unless `setGridLayout()`/`setFormLayout()` opts into measured grid or label/field placement |
| `Gui/Controls/LteTextInput.hpp` / `.cpp` | `TextInput`, the one interactive control that is not a button: a UTF-8 `std::string` buffer, a byte caret that always sits on a code-point boundary, single-line and multi-line shapes (one flag), `keyPress(const KeyEvent&)` for the editing keys and `insertText()` for the backend's text events, `maxLength`, read-only mode, focus + caret blink (`timedUpdate`), `textChanged`/`returnPressed`/`editingFinished`/`focusChanged`, and a `TextPainter` block that carries the caret position. **Selection is an anchor and a caret**: `selection()` is derived from the pair, so a range grows and shrinks under Shift+arrows, Home/End, Up/Down, Shift+click and a drag; `selectionStart()`/`selectionLength()`/`setSelection()`/`selectAll()`/`clearSelection()`/`selectedText()` are the programmatic half and `selectionChanged` reports a moved range. Typing, Backspace, Delete, Cut and Paste all replace the range; Ctrl+A/C/X/V arrive as a chord and the clipboard itself is a host service (`setClipboard`), because Lotte has no windowing dependency. A pointer press maps to the nearest code-point boundary through the host's `TextMeasurer` (no measurer, no invented width: the caret goes to the end as before). The block reports the selected bytes and the plate colour, and the painter draws the plate - the widget never guesses glyph metrics. A themed frame is drawn with `fittedBorders()`, so its bands yield to the caption instead of letting a centred line spill over the art; the caption is placed with the same bands the frame was drawn with. `[gui][textinput][selection]` pins the anchor arithmetic, the collapse rules, the edit-replaces-range rules, the clipboard seam, the pointer mapping and the painter report. **Undo/redo** keeps snapshots of the buffer and both selection ends (`undo`/`redo`/`canUndo`/`canRedo`/`clearHistory`, one step per edit, 100 deep), with Ctrl+Z/Ctrl+Y/Ctrl+Shift+Z; a programmatic `setText` starts a new baseline. **Word editing** adds Ctrl+Left/Right movement, Ctrl+Shift word ranges, double-click word selection, Ctrl+Home/End and Ctrl+Backspace/Delete, over the generated Unicode letter/digit/mark range table (`LteWordBreak.hpp`) with apostrophes kept in the run and Han ideographs stepped one at a time; dictionary segmentation is the host-installed `WordSegmenter` callback or `DictionarySegmenter` longest-match word list (the library ships neither). **Horizontal scrolling** shifts the painted block by `horizontalScroll()`, clips it to the content rectangle, and `ensureCaretVisible()` follows the caret on every paint; `setHorizontalScroll()` lets a host drive the same offset, and pointer hit-testing adds it back. `[gui][textinput][editor]` pins the history, the word arithmetic and the double click; `[gui][textinput][scroll]` pins the offset, clamping, clipping and click mapping. **Right-click** (button 1, normalized by the scene) opens a Cut/Copy/Paste `Menu` on the `PopupHost` installed with `setPopupHost()`; the caret is untouched and the items enable from the selection/read-only/clipboard state. `[gui][textinput][context]` pins the menu and copy path. **Input modes** (`TextInputMode`: `Text`, `Integer`, `Decimal`, `Hexadecimal`, plus the general `setInputFilter`) validate the whole candidate buffer before an edit, so a numeric field can accept a transient `-`/`0x`/`.` and reject a letter without touching the caret or undo history; `setText()` stays the programmatic bypass. Its `pointerCursor()` is `Text`; the sandbox host draws an I-beam instead of the textured arrow |
| `Gui/Controls/LteSpinBox.hpp` / `.cpp` | `SpinBox`, the composite the family was built for: a `TextInput`, two `Button`s and a **type-erased** `SpinBoxValue` (`makeSpinBoxValue<T>()` for every fixed-width integer, `float`, `double` and `Elv::Util::fixed_point`; a new numeric domain is a new model, never a new widget class). Range, step snapping, radix 2-36 (`to_chars`/`from_chars`, exact decimal text for fixed point; radix 16 formats with an `0x` prefix and parses an optional one), a candidate filter that rejects non-numeric text in the active radix (with `.` only for a fractional model), buttons-only mode (`setEditable(false)`) and the button pair on any side. Parts are children of the node, so the render list draws them |
| `Gui/Core/LteGuiRootNode.hpp` / `.cpp` | Owning `RootNode` (a `Widget`): shared-child vector, duplicate/null rejection, add/remove/clear APIs that set/clear `parent()`/`parentNode()`, insertion-order iteration, explicit sibling order (`indexOf`, `moveChild`, `bringToFront`, `sendToBack`, `raiseChild`, `lowerChild`) for equal-z painting, a no-op render and the generic root layout over its own rectangle |
| `Gui/Core/LteSkinDraw.hpp` / `.cpp` | The nine-slice primitive: `drawSkin()` splits a themed part into four corners (authored size and UVs), four edges (stretched along one axis) and a middle (stretched along both), emitting one quad when the skin has no `slice` so a gem or an icon needs no special case, and nothing when it is untextured. `clampedBorders()` answers the same geometry without drawing, which is what a widget places its rows and captions against; `fittedBorders()` is the content half of the same contract - the bands yield so the middle can hold a line of text, and the widget draws with exactly the bands it laid the text out with. The bands are *authored pixels* - a 10 px rim stays 10 px however tall the list is - and only a destination too small for both bands scales them down, because inverted quads draw the art transposed. `[gui][skin]` pins the nine quads, their exact UVs, the tiling (no gap, no overlap), the fitting, the clamping and the tint; `[gui][skin][dial]`, `[gui][skin][progress]`, `[gui][skin][slider]` and `[gui][skin][radio]` pin the controls that previously bypassed the slicer. |
| `Gui/Core/LteFocusRouter.hpp` / `.cpp` | `FocusRouter` - who has the keyboard. The chain is rebuilt on demand from the roots it was given, depth-first, children after their parent and in (tab index, yielded order) within one container, so a page that is rebuilt cannot leave it holding a dangling widget; `setRoots()` drops the focus when its widget left the chain. A widget is in it when it is `selectable()`, enabled and visible - as is every container above it - and its `tabStop` is set. `focusNext(forward, wrap)` is the Tab walk (a chain of one still consumes Tab, it just does not move), `keyPress()` takes Tab and Shift+Tab before the widget sees anything because a widget that swallowed Tab would trap the keyboard, and offers everything else to the widget first and to `activate()` second - which is why a field can type a space while a button activates on one. `renderFocusRing()` draws the ring with `LteControlPaint` - off by default, because a dotted frame over skinned art is a debugging aid and not an art direction, and `setFocusRingEnabled()` is the run-wide switch a headless capture turns on - and `focusChanged(previous, next)` tells the scene. `[gui][focus]` pins the order, the skips, the wrap, the exclusivity, the activation and the ring |
| `Gui/Core/LteTheme.hpp` | Abstract `Theme` contract: `ThemeElement`/`ThemeTextRole` enums (the GUI elements include the menu trio `MenuBar`/`Menu`/`MenuItem`), `ThemeSkin` with UV/tint/nine-slice source rectangle, `ThemeMetrics` and pure `skin()`/`textStyle()`/`metrics()` queries, plus an overridable `elementTextStyle()` that exposes an element's own `text` block (a widget that draws its own caption asks for it and falls back to the label role) |
| `Gui/Core/LteThemeCss.hpp` / `.cpp` | Turns a theme document's CSS declaration block into a text style, metrics and atlas hints through libcss: the explicit JSON values become a `* { ... }` rule, the document's block follows it, and the computed padding/border/colour come back as `ThemeMetrics` and `GuiAtlasSettings` (bevel + face tint). Resolved once in `DefinitionTheme`, so no widget ever parses CSS while drawing |
| `Gui/Core/LteThemeContrast.hpp` / `.cpp` | WCAG 2.1 contrast arithmetic and the solver: `relativeLuminance()`, `contrastRatio()`, the 1.4.3/1.4.6/1.4.11 thresholds plus this tree's disabled-text floor, `isLargeText()` / `requiredTextContrast()`, `ensureContrast()` (moves a failing foreground to the nearest compliant luminance, keeps hue and alpha, falls back to the better extreme), `blendTowards()`, `disabledForeground()` and `disabledTint()` - the disabled-state policy a themed button caption and the Sandbox's skins share. `[theme][contrast]` |
| `Gui/Core/LteThemeColorScheme.hpp` / `.cpp` | The appearance layer: `ThemeColorMode` (`Classic`/`System`/`Dark`) with its name table, `SystemThemePreference`, `ThemeAppearance`, `resolveThemeAppearance()`, the built-in `ThemeColourTokens` (light/dark/high-contrast, each checked against its own contrast floor) and `ThemeMetricTokens` in logical pixels with `scaledMetricTokens()` through the DPI rounding rule. `AppearanceTheme` is the runtime wrapper and `applyThemeAppearance()` the data-form equivalent: `Classic` leaves the theme as authored, while `Dark` and high contrast assert a surface and repair only the text styles that fall below their required ratio (raising borders to the high-contrast token too); procedural atlas pixels are not re-paletted yet. `[theme][appearance]` |
| `Gui/Core/LteValidation.hpp` / `.cpp` | Validation values: `ValidationResult` (`ok()`/`failed(message)`), `ValidationMode` (`disabled`/`prevent-focus-change`/`allow-focus-change`/`inherit`) with its name table and `resolveValidationMode()`, and `ValidationRule` (`std::function<ValidationResult(std::string_view)>`) with `requiredTextRule`, `lengthRangeRule` (UTF-8 bytes, the field's own unit), `numericRangeRule` (finite number, locale-independent parse) and `allOfRules` (first failure wins). `[gui][validation]` |
| `Gui/Core/LteDataObject.hpp` / `.cpp` | The clipboard and drag-and-drop data model: `DataObject` is an ordered list of `(format, bytes)` entries - MIME-style format strings with `DataFormats::Text`/`Mml`/`ImagePng`/`FileList` - with `setText`/`addText`/`addBytes` (an existing format is replaced in place), `hasFormat`/`formats`/`bytes`/`text` and `bestFormat(accepted)` (the caller's preference list wins; `std::nullopt` means no overlap; empty list picks the first offered). `Clipboard { read: () -> DataObject; write: (DataObject) -> void }` is the host service; `DropEffect` (`copy`/`move`/`link` mask) with its name table/parser and `chooseDropEffect(allowed, targetAllowed, proposed)` (intersection, proposal survives, else Copy > Move > Link). `[gui][data]` |
| `Gui/Core/LteDragDrop.hpp` / `.cpp` | `DragDropManager` - one drag session: `beginDrag(source, data, allowed)`, `setHotspot`/`setProposedEffect`, `dragMove(target, localPoint)` (enter/over/leave transitions, deterministic hover effect through `chooseDropEffect`), `drop(target, localPoint)` (the target's performed effect is clamped to the hover effect; zero cancels), `cancel()`, signals `hoverChanged`/`dropped`/`cancelled`. The `Widget` hooks `dragEnter`/`dragOver`/`dragLeave`/`drop` default to refusing; `TextInput` accepts a `DataFormats::Text` drop as Copy or Move and inserts it as an ordinary undoable edit. `[gui][dragdrop]` |
| `Gui/Core/LteUiDispatcher.hpp` / `.cpp` | `UiDispatcher` - the UI-thread work queue: `post` (safe from any thread), `pending`, `drain` (FIFO, runs tasks posted during the drain, reports a throwing task to the error handler and keeps going), `invoke` (inline on the owner thread, otherwise posts and waits and rethrows the task's exception), `setOwnerThread`/`ownerThread`/`isOwnerThread` (no owner set = every thread is the UI thread), `setErrorHandler`. `[gui][dispatch]` |
| `Gui/Core/LteMessageFilter.hpp` / `.cpp` | Pre-dispatch filters: `MessageKind` (`key`, `text`, `text-editing`, `pointer-move`, `pointer-button`, `wheel`, `drag-enter`, `drag-over`, `drag-leave`, `drop`, `close`) with its name table/parser, `HostMessage` (kind plus key/text/cursor/pointer/wheel/modifier/drag payload as a value), and `MessageFilterChain` (`add` returns an id, `remove(id)`, `clear`, `filter` runs a snapshot in registration order; the first true consumes). `[gui][filter]` |
| `Gui/Core/LteFormHost.hpp` / `.cpp` | `FormHost` - the scene's modal/filter host: modal stack (`pushModal`, `popModal`, `topModal`, `hasModal`, `modalDepth`, `isModal`, `modalOwns` walking `parent()` and a composite's yielded subtree), the filter chain (`messageFilters`, `preFilter`, `routeKey` filters first then routes only when the focused widget is inside the top modal), and `runModal(dialog, pump)` - the nested loop that opens a `Dialog`, pumps and drains the `UiDispatcher` until it closes, aborts cleanly when the pump returns false, nests, and returns `Dialog::lastResult()`. `[gui][modal]` |
| `Gui/Core/LteThemeDefinition.hpp` / `.cpp` | The data form of a theme: `ThemeDefinition` (atlases, `(stateMask, skin)` variants per element, metrics, one text style per role), the enum name tables (`parseThemeElement`, `parseThemeTextRole`, `parseThemeAtlasRecipe`, ...), `validate()`, and `DefinitionTheme` which resolves a definition plus a texture resolver into the `Theme` interface (pixel rect + atlas size become UVs; the most specific matching state mask wins). A skin may name a `GuiAtlasPart` instead of a rect; the atlas binding answers the rectangle/transform from its manifest (`partRect` + `partTransform`), while the skin's explicit `slice` stays the authoritative nine-slice margin |
| `Gui/Core/LteThemeRecipe.hpp` / `.cpp` | The generation-recipe contract: `GuiThemeRecipe`, per-element recipe families/material/state variants, `defaultGuiThemeRecipe()` for all 39 non-excluded elements, `resolveGuiRecipe()` to the atlas part it paints, and `materializeGuiThemeRecipe()` into the runtime `ThemeDefinition`; the five menu/progress elements are explicitly excluded until a textured pass |
| `GFX/LteMesh.hpp` | `MeshView` (buffer handles + layout + counts + index width + `MeshDrawRange` groups) with inline `recordBind`/`recordDraw`/`recordDrawInstanced`, and `MeshBuilder<Vertex>` that owns the buffers and records uploads |
| `GFX/LteLightClusters.hpp` / `.cpp` | The clustered-light assignment: `LightBounds`, `ClusterGrid` (+ `ClipDepthRange`), `projectBounds`, `clusterRangeFor` and `assignLightsToClusters` into a capacity-bounded `ClusterLightLists`. One pass over the lights, a half-open cell range per light, and drops counted instead of overwritten. The GPU counterpart is `UnitTests/shaders/light_cluster.comp.wgsl`; the reasoning is in `docs/graphics/CLUSTERED_LIGHTS.md` |
| `GFX/LteOcclusion.hpp` / `.cpp` | Occlusion culling behind one seam: `HierarchicalDepthBuffer` (a conservative max/min depth pyramid over a window-space image, with a clip-depth convention and CPU `test`), the `OcclusionGate` interface, `HierarchicalOcclusionGate`, and `QueryOcclusionGate` (`createPool`/`resetRange`/`begin`/`end`/`readResults` record Kaldi's query vocabulary and the callback resolves an earlier frame into the result table; `testQuery` answers `Visible`/`Occluded`/`Unknown`). `OccluderTriangle` + `rasterizeOccluderDepth` render a low-poly occluder set into that depth image in software (near clipping, pixel-centre fill, far-plane initialisation), and `cullBoxes` composes the frustum test with a gate |
| `GFX/LteTaa.hpp` / `.cpp` | `TaaPass`: ping-pong `RGBA16F` history targets, reprojection through the previous unjittered view-projection, 3x3 neighbourhood history clamp and reset-on-first-frame; `resolveTemporal`/`clampTemporalHistory` are the CPU twins in `LteScreenSpace.hpp`; pinned by `[camera][taa]`, `[screenspace][taa]`, `[postchain][taa]` |
| `GFX/LteWboitPass.hpp` / `.cpp` | `WboitPass` (`TransparencyPass` alias): two `RGBA16F` accumulation/revealage targets and an `RGBA16F` resolve target; CPU `compositeWeightedBlended`; `[transparency][wboit]` |
| `GFX/LteDofPass.hpp` / `.cpp` | Bounded golden-angle DOF (`dofPixel`, `DofPass` over scene colour/depth); `[postchain][dof]` |
| `GFX/LteBokehDof.hpp` / `.cpp` | Near/far bokeh DOF: `BokehSettings`, `bokehKernelOffsets`, `bokehFill`, `bokehGatherPixel`, `bokehDofImage` and the four-shader `BokehDofPass` over scene colour/depth; `[postchain][dof][bokeh]` |
| `GFX/LteMotionBlurPass.hpp` / `.cpp` | Bounded velocity-channel motion blur (`motionBlurPixel`, `MotionBlurPass`); `[postchain][motionblur]` |
| `GFX/LteParticles.hpp` / `.cpp` | `Particle`/`ParticlePool` CPU integration and recycling, `softParticleFade`, and `ParticlesPass`: HLSL compute update (`particles.comp.hlsl`) + indirect indexed billboard draw (`[particles]`) |
| `GFX/LteGpuCulling.hpp` / `.cpp` | `cullInstances` CPU reference and `GpuCullPass`: HLSL `gpu_cull.comp.hlsl` writes `DrawIndexedIndirectCommand` records (`[culling][gpu]`) |
| `GFX/LteOcean.hpp` / `.cpp` | Deterministic `buildOceanSpectrum`, `inverseDftHeights`, `forwardDft` and HLSL `ocean.comp.hlsl` compute dispatch (`[ocean]`) |
| `GFX/LteProbeUpdate.hpp` / `.cpp` | `updateProbeGrid` CPU reference and `ProbeUpdatePass` HLSL compute fill (`[gi][probes]`) |
| `GFX/LteDecals.hpp` / `.cpp` | Bounded projected `DecalProjection`, `decalLocal` and `DecalPass` (`decal.comp.hlsl`), plus the world-decal clip/batch CPU layer: `DecalSurfaceTriangle`, `DecalTriangle`, `DecalFragment`, `DecalBatch`, `clipDecalToSurface` (rejects invalid projections, `noMarks` and back-facing surfaces, clips a triangle against the decal box in local space with Sutherland-Hodgman, fans the polygon back to world space with UVs `0.5*local+0.5`) and `batchDecalFragments` (merge by non-empty material in first-seen order); pinned by `[decals][clip]` |
| `GFX/LteBezier.hpp` / `.cpp` | Bicubic `BezierPatch`/`evaluateBezierPatch`/`bezierNormal` and `recordBezierDraw` over `OpDrawPatches`, plus `BezierTopology` (a `(3*pu+1)x(3*pv+1)` shared control lattice, `patchAt`), `BezierDisplacementSettings`/`displaceBezierTopology`, `bezierPatchLevel` (adaptive level from the row/column chord error over view distance and tolerance) and `tessellateBezierSurface` (per-patch grid mesh with normals/UVs, seam stitching by raising adjacent patches to the larger level so shared edges match); pinned by `[bezier][tessellation]`, `[detail][tessellation]` |
| `Asset/LteAnimationMetadata.hpp` / `.cpp` | `AnimationNotify`/`AnimationClipMetadata` with `advanceAnimationNotifies` (non-loop `(prev, cur]`, loop wrap `(prev, 1]` then `[0, cur]`), and `MeshLodLevel`/`MeshTag`/`MeshMetadata` with `selectMeshLod`, `findMeshTag` and `meshTagTransform`; `[asset][anim]`, `[asset][metadata]` |
| `GFX/LteDecalMeshPass.hpp` / `.cpp` | GPU mesh-decal pass over `DecalBatch` triangles (`decal_mesh.vert/frag.hlsl`): 20-byte vertex layout, 80-byte view-projection + opacity block, dynamic vertex/index buffers with per-batch indexed draws; `[decals][mesh]` |
| `GFX/LtePortalConsumer.hpp` / `.cpp`, `GFX/LteReflection.*` portal pairs | `PortalPair`/`portalTransform`/`buildPortalPairViews` (teleport transform, clip at exit) and `PortalViewTargets` (RGBA16F+depth target per depth); `isMirrorSurface`/`portalSurfaceFromMaterial` consume `SurfaceFlag::Mirror`/`Portal`; `[portal][teleport]`, `[portal][targets]`, `[portal][material]` |
| `GFX/LteTessellationPass.hpp` / `.cpp`, `Lotte/Shaders/bezier.{vert,hull,domain,frag}.hlsl` | Four-stage Bézier pipeline recording `OpDrawPatches` with an 80-byte uniform block; `LteMeshFormat` adds `writeBezierTopology`/`readBezierTopology` (`LBP1`, version 1, big-endian); `[bezier][pipeline]`, `[bezier][asset]` |
| `GFX/LteHiZTrace.hpp` / `.cpp`, `Lotte/Shaders/hiz_trace.comp.hlsl` | `traceHiZ` CPU reference (conservative nearest-behind-farthest test over the pixel rectangle) and `HiZTracePass` (uploads level-0 depth/bounds/settings, dispatches 64-wide, records `ReadBuffer` readback); `[occlusion][hiztrace]` |
| `Material/LteAtmosphere.hpp` / `.cpp` | `AtmosphereSettings`, `atmosphereScattering`, `AtmosphereLut`/`generateAtmosphereLut`; `SkyboxPass` consumes the LUT (`[atmosphere]`) |
| `Material/LteDetail.hpp` | The detail layer's CPU reference: `DetailSettings` (`strength` in `[0, 1]`, `scale`), `detailUv(baseUv, settings) = baseUv * scale` and `blendDetail(base, detail, settings) = base * mix(1, max(detail, 0), clamp(strength))`; `TextureSlot::Detail`/`MaterialFeature::Detail`/`.lss` `detail` and the forward shader (slot 30, `uvFor(19) * scale`) use the same formula (`[detail]`, `[detail][material]`, `[detail][surface]`, `[detail][forwardpass]`) |
| `GFX/LteReflection.hpp` / `.cpp` | `planarReflection`/`reflectAcrossPlane` (mirror matrix, reflected view-projection, virtual eye), the bounded `marchScreenSpaceReflection` CPU reference and `ScreenSpaceReflectionPass` (`ssr.comp`); screen-space only with an entry-colour fallback; plus the portal/mirror child-view builder: `PortalKind`, `PortalSurface`, `PortalViewSettings`, `PortalChildView` and `buildPortalViews` (breadth-first recursive reflected views with per-view clip plane oriented to the parent eye, front-facing/in-frustum visibility, `maxDepth` and per-path ancestor exclusion); pinned by `[reflection][planar]`, `[reflection][ssr]`, `[portal][mirror]` |
| `GFX/LteFroxelFog.hpp` / `.cpp` | `henyeyGreenstein`, `fogTransmittance`, `integrateFogSegment`, the `FroxelVolume` CPU grid with trilinear sampling and `FroxelFogPass` (`fog.comp`, bounded compute composite with an explicit storage destination); pinned by `[fog]` |
| `GFX/LteFrameGraph.hpp` / `.cpp` | The frame-graph seam: `FrameGraph` (reset, declare, add pass, compile, order), `FrameGraphPassDesc`/`FrameGraphResourceDesc`/`FrameGraphHazard`, and `LinearFrameGraph` - producer binding in either declaration order, `ReadAfterWrite`/`WriteAfterRead`/`WriteAfterWrite` hazards, cycle refusal and undeclared-resource validation. The compile also emits a barrier plan, transient alias slots, a queue filter and optional dead-pass culling; `Kld::GfxOp` recording remains the renderer's step |
| `Procedural/LteMaterialLibrary.hpp` / `.cpp` | The world-material recipes: wood (five species), marble and granite (four families each), brushed metal with edge corrosion, running-bond brick, sand, snow, dirt, water, clouds and a galaxy, plus `terrainMaterial`, which blends ground bands by a caller-supplied elevation field. Each is a `SurfaceMaterial`, i.e. a pure per-pixel function, composed from the noise/pattern primitives plus `Elv::Util::lerp`/`smoothStep` |
| `Procedural/LteMaterialGpu.hpp` / `.cpp` | Compute translation of the material library: `ProceduralMaterialParams` (144-byte packed block), per-recipe `proceduralParams`, CPU reconstruction/evaluation, `ProceduralSample` packing, `generateProceduralSamples`, and `ProceduralMaterialPass` dispatching `Shaders/procedural_material.comp.hlsl` (which includes `procedural_noise.hlsl`); pinned by `[procedural][materials][gpu]` |
| `Material/LteProceduralMaterial.hpp` / `.cpp` | 2D-to-3D bridge: `glossToRoughness`, `applyProceduralSample`, `materialDescriptionFromProcedural`; pinned by `[procedural][materials][bridge]` |
| `GFX/LteProceduralMaterialTextures.hpp` / `.cpp` | Packs the compute sample buffer through `Shaders/procedural_material_pack.comp.hlsl` into five `RGBA16F` storage images, exposes `MaterialTextureHandles`, and caches identical sets in `ProceduralMaterialCache` (`[procedural][materials][gpu]`) |
| `Procedural/LteGuiAtlas.hpp` / `LteGuiAtlasParts.hpp` | Generates the packed widget atlas, enum-keyed part manifest with `GuiAtlasSlice` hints, `exportOnly`/`flip`/`tile`/`sliceMirror` metadata and exact-mirror part deduplication (`validateGuiAtlas()` checks them); `ThemeAtlasDefinition` carries `manifestPath`/`cachePath` for exported/artist sheets (`[theme][atlas]`) |
| `Procedural/LteIconGpu.hpp` / `.cpp` | `IconComputePass`: bounded SDF/MSDFA rasteriser (`icon_sdf_raster.comp.hlsl`) and face painter (`icon_paint.comp.hlsl`) with CPU twins and `[procedural][icon][gpu]`; terrain composition lives beside it in `LteMaterialGpu` (`terrain_material.comp.hlsl`, `[procedural][materials][terrain]`) |
| `Procedural/LteIconGpuRenderer.hpp` / `.cpp` | `IconGpuRenderer`: full compute icon compositor — role fields/Cut, EDT, blurred normals, contexts, built-in material fills, full per-layer painter, whole-stack shadows/glow, patterns/extrusion, resolve, and stone cube face/dish/emblem/ray-cast/halo; pinned by the flat/material/cube op-stream tests and the headless icon capture |

### FontPacker binary formats

`Text/LteFontFace.hpp` implements the FontPacker `WODF` preprocessed-font container and
`VectorGraphic/LteStoredVectorImage.hpp` implements the standalone `WODI` vector-image
container. Both use `Elv::Io::DataStream` with big-endian byte order, including the
null-inclusive UTF-8 string encoding and `uint32`-sized containers, and follow the
upstream specification:

<https://github.com/Metalhead33-Foundation/FontPacker/blob/master/BINARY_FORMAT.md>

`WODF` versions 1, 2 and 3 are readable and writable. New faces are written as
version 3; a loaded older face keeps its version. Version 2 added `distanceRangeX`/`Y`,
`encodingFlags` and `midpointAdjustment` to the header; version 3 stores each glyph's
advances as float pixels instead of raw 26.6 (version 1 SVG faces stored plain pixels).
The importer always exposes float pixels in `StoredCharacter`, and the exporter
re-encodes the advances for the container version it is writing. Glyphs and kerning
pairs are written in ascending code-point order, so the output is deterministic.

Both containers keep the padding inside the logical size (`(L - 2P)` content box).
Drawing a glyph therefore means mapping the whole `S x S` tile onto the intended
`width x height` box expanded by `width * P / (L - 2P)` and `height * P / (L - 2P)`;
`LteTextLayout` applies that expansion, and `LteFontAtlas` documents the atlas side of
the contract. The CBOR map variants described by the specification are not implemented.

### Assimp

The project currently links [the Asset-Importer Library, also known as Assimp](https://www.assimp.org/) for loading 3D models.

However, this decision is to be revisited in the future - just like [the potential for going offline-only for HLSL-to-SPIRV compilation](../docs/graphics/SHADERS.md) and [the FontPacker precedent](https://github.com/Metalhead33-Foundation/FontPacker/), we **might** opt to use Assimp in tooling only *(converting the various mesh formats Assimp supports to our own bespoke binary format)*

### Typical asset flow

1. Euphemy's `AssetCatalog`/`ResourceRegistry`/`StreamingScheduler` load and decode an
   asset into a CPU `ResidentPayload`.
2. `Lotte::Asset::GpuAssetStreamer::requestBuffer` / `requestTexture` queue it.
3. `recordUploads` records Kaldi create commands into a `GpuCommandBatch`.
4. The caller submits the batch to a `Kld::Device`.
5. `commitUploads` publishes the Kaldi handle, or `failUploads` records the backend
   rejection. Eviction follows the same record/commit/fail cycle.


### The 2D control family is a composition tree, not a class zoo

The controls added for the GUI share one rule: a control that looks like two things is **two
things**, not a new drawing path. That is what keeps the family small and what makes the next
control cheap to add:

```text
Widget
 +-- Label                     (colour | atlas region | text through TextPainter)
 +-- AbstractButton            (press/release/click, hover, checkable, caption Label)
 |    +-- Button               (+ themed or flat face)
 |    +-- CheckBox             (+ glyph box, caption shifted past it)
 |         +-- RadioButton     (+ dot glyph, cannot be clicked off)
 +-- ProgressBar               (track + fill, display only)
 +-- GroupBox                  (frame + title Label, owns children)
 +-- TextInput                 (buffer + caret + KeyEvent seam)
 +-- SpinBox                   (= TextInput + 2 x Button + SpinBoxValue)
```

Text is the one thing that is *not* a quad: every control that shows text owns a `Label`, and the
application installs a single `TextPainter` over its `Text::TextRenderer`. That is why a check
box, a combo box and a dialog will all agree on typography without knowing what a glyph is.


## TODOs and known gaps

- [x] A concrete GUI renderer exists (`Gui/Core/LteKaldiGuiRenderer`) for the 2D primitive
      vocabulary: coloured/textured/gradient quads, triangles and lines, batched per
      pipeline and flushed on texture change.
- [ ] **The remaining 2D controls**, all compositions of the primitives above (the dialogs,
      scroll areas and tabbers do not need new drawing code, only new containment):
  - [x] `Dial` - a pointer-angle control on `RangeValue`, with the bottom-gap snap and the
        fallback lines only when the theme supplies no generated tick/needle sprites; a theme `Dial` skin replaces the face and the generated ticks/needle are angled textured quads.
  - [x] `ComboBox` - a header `Button` plus a popup list built on `ScrollArea`, raised while open
        through `setZIndex`; the list stays inside the combo's own rectangle so the scene's hit
        test reaches it.
  - [x] `Dialog` - a `GroupBox` frame + `Label` + a row of `Button`s, an integer `finished`
        signal and the close-on-result rule. The default button still waits for the keyboard.
  - [x] `ScrollArea` + `ScrollBar` - a clipped viewport with two page-scrolling bars; needs (and
        now uses) `GuiRenderer::pushClip`/`popClip` and `Renderable::rendersOwnChildren()`. Wheel
        scrolling waits for the scene to forward `SDL_MOUSEWHEEL` and hit-test the area first.
  - [x] `Tabber` - a row of `Button`s made exclusive by `RadioGroup`, with one visible page per tab.
  - [x] Item views (table, tree), the shared `ItemModel`/`StringItemModel` row source,
        `MultiColumn`, lazy tree children, list groups/column order/blocks, tree checks/type-ahead/
        drag/persistent selection, `CheckedListBox`, simple `ComboBox`, tab alignment/multiline/close,
        slider ticks, progress marquee and `BindingList`/`CurrencyManager`.
  - [x] The item-model/index/role stack, model-backed `ListBox`/`ListView`/`ComboBox`, the
        sort/filter proxy and `BindingValue`/`TwoWayBinding`.
  - [x] A minimal **grid** on the item models: `Gui/Controls/LteGrid` 1.0 subset - virtual
        access, rectangular selection, keyboard/pointer navigation, frozen rows/columns,
        autosize over visible rows, cell editing with validation and error text, TSV clipboard,
        sorting through the proxy. Variable row heights, column reorder, non-text cell types,
        themed skins and the accessibility adapter are recorded as deferred.
  - [x] Accessibility contract: `Gui/Access/LteAccessible` defines roles, states, actions and
        the `AccessibleNode` recording tree, with `AccessibilitySession` carrying focus
        synchronisation (`FocusRouter::focusChanged`), selection/value/name/state notifications
        and live-region announcements. Per-control models cover buttons, labels, text fields,
        combos, list/tree/grid item nodes (visible grid cells only), sliders, progress bars,
        tooltips, group boxes and the `Dialog` focus scope (`open()` focuses the first button,
        `close()` restores the previous widget). Deferred: OS adapters (AT-SPI/UIA/Cocoa) and
        roles for menus, tabber, splitter and scrollbars.
  - [x] Form validation, error indication and completion: `Gui/Core/LteValidation` (results, rules,
        the four focus-leave modes), `Gui/Controls/LteFormValidator` (rules per field, guards
        `FocusRouter` so `PreventFocusChange` holds the keyboard, `validateAll` across nested
        validators), `Gui/Controls/LteErrorProvider` (per-widget messages on `Widget::errorText`,
        `Invalid`/`errorText` in the accessibility tree, a badge-and-underline decoration pass and
        the error tooltip), and `Gui/Controls/LteAutoComplete` (Suggest/Append/SuggestAppend over
        a list, model or callback source, plus `ComboBox` type-ahead). OS completion sources (file
        system, history) and an editable combo box remain deferred.
  - [x] Composition and input-data contracts: `TextInput` shows an IME pre-edit
        (`setCompositionText`/`commitComposition`/`cancelComposition`, `TextBlock::composition`,
        `compositionOffset`, `compositionCursor`) without touching the buffer, selection or caret;
        `Gui/Core/LteDataObject` is the multi-format `(format, bytes)` payload with `bestFormat()`
        and `Clipboard { read, write }` (the legacy text pair is wrapped in a `Text` object);
        `Gui/Core/LteDragDrop` adds `DropEffect`/`chooseDropEffect`, `DragDropManager` and the
        `Widget` drag hooks, and `TextInput` accepts plain-text drops. Sepha carries the composition
        cursor anchor, the input-language event/query and drag/drop position/effect payloads (plus
        script commands). OS adapters for clipboard, drag/drop and candidate windows remain deferred.
  - [x] Modal windows, UI-thread dispatch and message filters: `Gui/Core/LteUiDispatcher` (thread-safe
        `post`/`drain`/`invoke` with exception routing), `Gui/Core/LteMessageFilter` (`MessageKind`
        + `HostMessage` + ordered `MessageFilterChain`) and `Gui/Core/LteFormHost` (modal stack,
        `modalOwns`, filter-first `routeKey`, nested `runModal(dialog, pump)` that drains the
        dispatcher and returns the dialog's result); Sepha `Window` carries owner and modal flags
        (recorded by the null window). OS owner/modal adapters (Win32 `EnableWindow`, X11
        transient/grab, Cocoa sheets) remain deferred.
  - [x] `preferredSize()`/`AutoSize`/`BoundsSpecified`; Label/Button measure, `LayoutPanel` sums docks,
        and the base composite asks each child for its own preferred size.
  - [x] Hierarchical `TreeView` model support (`StringTreeModel` + `TreeModelAdapter`) with stable
        node identity across a source reset, the shared `SelectionModel` and `SelectionScope` across
        proxy sorts, animated label frame tables and branching `LabelAnimationGraph` states,
        indeterminate progress bars and nine-sliced framed controls.
  - [ ] Grid/form-specific layouts are now available as an **opt-in**: `GroupBox::setGridLayout()`
        and `setFormLayout()` place measured child widgets inside the frame; absolute rectangles
        remain the default.
  - [x] A focus router, and with it keyboard activation (Space/Enter on a focused button) and
        Tab traversal.
  - [x] Display and text scale: `Gui/Core/LteDpiScale` (`DpiScale`, normalisation, logical-pixel
        rounding and the text factor), `GuiViewport::setDisplayScale()` with `logicalScale()` /
        `logicalResolution()`, and text scale applied where text sizes resolve
        (`dpiScaledTextSize`, `dpiScaledAttributes`). The Sandbox maps `Sph::WindowScale` to
        `DpiScale`, re-applies its labels on `ScaleChanged`, and multiplies the viewport scale by
        the text factor when it lays a caption out.
  - [x] Colour modes and contrast: `Gui/Core/LteThemeColorScheme` resolves `Classic`/`System`/
        `Dark` and high contrast against a host preference, assumes the scheme's surface and
        repairs only failing text through `Gui/Core/LteThemeContrast` (WCAG ratio, solver, disabled
        policy, logical metric tokens); the Sandbox reads `[Gui] sColorMode` / `bHighContrast`,
        seeds the focus ring from the tokens and reports contrast in `--theme`. The procedural
        atlas pixels themselves are not re-paletted in dark mode yet.
  - [x] Layout containers beyond dock/anchor: `Gui/Core/LteFlowLayout` (left-to-right packing,
        wrapping, padding, gaps and row alignment), `Gui/Core/LteTableLayout` (explicit cells,
        column/row spans, `Auto`/`Absolute`/`Percent`/grow tracks and `fill` cells),
        `Gui/Core/LteLayoutTransaction` (tree-scoped suspend with one pass on exit) and
        `Gui/Core/LteTextMeasureCache` (bounded cache in front of `TextMeasurer`, installed by
        the Sandbox scene).
  - [x] Selection and clipboard in `TextInput` (Shift+arrows, Ctrl+A/C/X/V), a mouse caret
        position through the host's `TextMeasurer`, and the painter's selection plate.
  - [x] Text-editor refinements: word/paragraph selection on a double click, Control+arrow movement,
        hover cursors, and the right-click Copy/Paste menu.
- [ ] **The renderer is partial**. A camera, a render target with a scoped pass, the forward
      surface pass and a skinned variant exist; the Sandbox 3D frame now runs three cascaded
      shadow maps, one spot map, the GPU cluster assignment and a state-keyed material cache.
      A reusable material-to-pipeline cache is still missing because Kaldi's graphics-pipeline
      creation does not carry rasterizer state; the portable layer is the dynamic state cache.
      A **material system exists**
      (`Material/LteMaterialModel`, the `.lss` surface scripts and the opt-in glTF importer, see
      [`docs/graphics/MATERIALS.md`](../docs/graphics/MATERIALS.md)) and so does the whole CPU mesh
      pipeline. The portability work a 3D renderer needs is already done:
      `GFX/LteClipSpaceConventions` supplies the projection builders (y-up `[0,1]` depth, adapted
      per backend), the front-face declaration and the top-left pixel rectangle conversion.
      **The plan is written down, not implied**:
      [`docs/graphics/RENDERING_ROADMAP.md`](../docs/graphics/RENDERING_ROADMAP.md) names the
      seams, the tiers and the test each feature family ships with.
- [x] glTF animations, skins and instancing are **partially implemented**: the importer
      records the summaries, joint lists, `GltfNode::instanced` and the morph targets/weights;
      hard skinning ships as `GFX/LteSkinPalette` (SSBO) plus the `lambert_skinned.vert` module and
      `Gfx::ForwardPass`'s palette binding/`record()` overload. `GltfMeshOptions` still carries
      instancing and animation keyframe playback as the next pieces, not a second mesh path.
- [x] Morph (blend-shape) targets have a **seam, not a shader path**: glTF's
      `primitives[].targets[]` and the weight vectors are recorded by the importer, and
      `GFX/LteMorphTarget` owns the per-vertex deltas plus the CPU weighted sum. The GPU half
      belongs with the skinning palette, as `docs/graphics/MATERIALS.md` §8.2 records, rather than
      with the vertex layout itself.
- [x] A GUI base hierarchy exists: `Renderable`, `Widget`, `TexturedWidget` and
      `RootNode`, plus the abstract `Theme`/`ThemeSkin`/`ThemeMetrics` contract.
      `TexturedWidget` selects its atlas rectangle from the state bitmask and is
      deliberately the only concrete widget for now.
- [x] Concrete controls, layout/anchoring/docking, input routing, focus, tooltips and a theme
      implementation are in `Gui/Controls` and `Gui/Core`; framed skins go through
      `Gui/Core/LteSkinDraw`, and `ElvSignal.hpp` provides the state/position notifications.
      A few optional pieces (window frames) remain future work.
- [ ] Cursor metadata is a C++ aggregate (`Lotte::Gui::CursorMetadata`); there is no JSON
      loader yet, and only the 2D image visual is drawn. The 3D model visual produces a
      placement matrix (`Cursor::modelPlacement`) that a 3D renderer must consume.
- [x] Glyph atlases exist. `Text/LteFontAtlas` decodes each `StoredCharacter::sdf`
      on first use, shelf-packs the square tiles into RGBA8 `WriteableTexture2D`
      pages (with a one-texel gutter), records dirty-rectangle uploads and exposes
      whole-tile UVs plus a page index through `GlyphAtlasMapping`. Pages are 2D,
      not array layers: `maxImageArrayLayers` (2048) cannot hold a CJK set, so a
      face spills into additional pages (`FontAtlasSettings::maxPages`, default 128;
      at 64 px tiles a 1024 page holds 225 glyphs, so the default covers ~28k).
      The payload facts are unchanged: every tile is a square `bitmapSize` image
      because the metric box is stretched before downsampling, the padding is baked
      in, MSDF is stored as RGB888, and the quad is the intended box expanded by the
      padding runway (`width * P / (L - 2P)` per axis).
- [ ] No text shaping beyond glyph placement: kerning is applied per pair within a run
      (offsets are pixels at the face's reference size, as FontPacker stores them), but
      pairs that straddle a run boundary are not kerned, and there is no bidi, no line
      breaking by width, and no ligature substitution.
- [x] Bold and italic are supported without another atlas. `TextAttributes` carries a
      numeric `FontWeight` (normal 400, bold 700); `FontRepository` selects the
      nearest registered face, and the renderer turns the remaining weight delta into
      a per-vertex SDF threshold offset (`4%` of the em for 400 -> 700). The legacy
      `bold` flag remains an alias for weight 700. Italic remains a layout shear.
      Colour is per vertex, so a colour change does not split a draw run.
- [x] `FontRepository` resolves MML/CSS family names case-insensitively to a face and
      owns one lazily created atlas per face. `loadFontFace()` / `addFaceFromFile()`
      are the standalone `.wodf` loaders and use an `Elv::Io::System` (or an existing
      `Elv::Io::Device`), never a host path directly.
- [ ] **3D rendering has crossed tier 0, tier 1 and tier 2's post chain.** `GFX/LteMeshData`/
      `LteMeshUpload` and `GFX/LteSkinPalette` cover geometry and joint palettes; the skinned draw,
      GGX, sRGB output, alpha test, the shadow map (CPU half, depth-only pass **and** the forward
      sampling binding) and the `RGBA16F` chain (`GFX/LtePostChain`: bloom, tonemap + CLUT, one-pass
      AA) are in. `GFX/LteLightClusters` only answers "which lights touch which cell" (no shading,
      no consumer inside Lotte yet), and the fixed-function state, a scene loop and the Sandbox
      frame that would show it are still missing; everything above tier 2 in
      [`docs/graphics/RENDERING_ROADMAP.md`](../docs/graphics/RENDERING_ROADMAP.md) is
      **documentation-only**, with the tier, the seam and the test story for each family.
  - [x] **Tier 0, the seams**: `GFX/LteCamera` (view/projection/near-far plus the frustum from
        `ElvFrustum`), `GFX/LteRenderTarget` (colour and depth-stencil images, the framebuffer
        and `RenderPassScope` over `OpBeginRenderPass`/`OpEndRenderPass`), and the surface
        function with its forward pass - which is what unblocks the frame graph's barriers and
        aliasing (§3, §7).
  - [ ] **Tier 1, correct surfaces**: Cook-Torrance GGX, the sRGB output transform, the alpha
        test and the directional shadow map - including the forward shader's sampling binding
        (`DirectionalShadowMap::applyTo` + the frame block's light matrix and biases) - are in
        (`Material/LteShading`, `lambert.frag.hlsl`, `GFX/LteShadowMap`, the composite pass). The
        normal-map sampling binding is the remaining shader/resource work, and a skinned caster
        needs the palette in `ShadowPass`.
  - [x] **Tier 2, HDR and the post chain**: `GFX/LtePostChain` - `RGBA16F` scene target, the bloom
        mip chain with its energy-preserving construction and CPU reference, the tonemap + CLUT
        composite (`GFX/LteColorGrading`), and a one-pass morphological AA - recorded as four
        passes and described to `LinearFrameGraph`. Ordered dithering and luminance-scaled animated
        film grain are wired into the composite; 10-bit output and TAA are the remaining pieces of
        the tier (§5.7).
  - [x] **Detail-map GPU integration**: `TextureSlot::Detail` (slot 19,
        `MaterialUniformSlotCount = 20`), `MaterialFeature::Detail`, `MaterialDescription::detail`
        (`DetailSettings`), `.lss` `detail "<path>" <scale> [<strength>]` with canonical
        round-trip, forward binding 30 with the white identity fallback, and `lambert.frag.hlsl`
        multiplying the albedo by `mix(1, max(detail, 0), strength)` at
        `uvFor(19) * scale` - the same formula as `Lotte::Material::blendDetail`. A macro-variation
        layer and a per-material quality switch remain deferred.
  - [x] **Decal clipping and batching**: `clipDecalToSurface` clips a surface
        triangle against the decal box in local space (rejecting `noMarks` and back-facing
        triangles) and fans the polygon back with UVs; `batchDecalFragments` merges fragments by
        material in first-seen order. The GPU mesh-decal pass remains a seam; the fullscreen
        `DecalPass` is unchanged.
  - [x] **Portal/mirror child-view recursion**: `buildPortalViews` builds
        breadth-first reflected child views (`viewProjection = parent * mirror(plane)`, reflected
        eye, clip plane on the parent eye's side), skipping back-facing/off-screen portals and any
        portal already on the view's own path, bounded by `maxDepth`.
  - [x] **Bézier topology, adaptive tessellation and seam stitching**:
        `BezierTopology` shared control lattice + `patchAt`, `bezierPatchLevel` view-distance error
        metric, `tessellateBezierSurface` with stitched per-patch levels and matching boundary
        vertices. GPU hull/domain modules and a `.lmesh` patch producer remain open.
  - [x] **Hi-Z flare visibility**: `resolveScreenFlares` consumes the existing
        `HierarchicalDepthBuffer` for conservative occlusion, with screen-edge fade, distance
        attenuation and size clamps. The GPU Hi-Z trace and mirror material consumer remain open.
  - [x] **Static lightgrid / fog-volume / sky-shell data model**:
        `LightgridField` (shared `sampleTrilinearGrid`), `FogVolumeScene` + `bakeFogVolume`, and
        `SkyShell` + `sampleSkyShell` (scrolling cloud layer over a cubemap). Binary formats and
        GPU uploads remain open.
  - [x] **Engine services**: `ElvNetReplicationPolicy` (roles/scheduler/coalescer),
        `ElvSettings` + `ElvLogging` (runtime settings, console, log bus, progress, subsystem hooks),
        `LteAnimationMetadata`, `HrAudioScene` + `HrkWaveMetadata`, `ElvInputMapping`.
  - [x] **GPU producers**: `DecalMeshPass`, portal pairs + `PortalViewTargets` +
        `LtePortalConsumer`, `TessellationPass` + `bezier.*` shaders + `writeBezierTopology`,
        `HiZTracePass` + `hiz_trace.comp`. World-data binary formats/uploads remain deferred.
  - [~] **Surface detail**: normal mapping and the tangent/derivative TBN path are rendered,
        bump mapping has `bumpNormal`/`bumpNormalFromHeights`, single-step parallax reaches
        forward binding 33 (`surface.w`) and the shader runs a bounded POM fixed-point march
        whose CPU reference is `parallaxOcclusion`, and `ShellSettings`/`shellOffset`/
        `shellOpacity` provide the fur/foliage shell contract. `MeshData` carries `MeshPatch`
        topology and `displaceBezierTopology` supplies the displacement pre-pass reference; the
        full silhouette/horizon-clipped SPOM shader, a production shell draw and GPU
        displacement smoke captures remain (§5.1).
  - [~] **Lighting and BRDF**: GGX Cook-Torrance is the shipping model, Blinn-Phong is the CPU
        compatibility reference (`shadeBlinnPhong`), point/spot/directional lights and the
        cluster-grid consumer are in `LteLighting`/`lambert.frag.hlsl`, area lights have the
        `AreaLight`/`shadeArea`/`areaLightLtc` seam with a compact `LtcTable`, and IBL has CPU
        cubemap convolution, GGX prefiltering and the split-sum BRDF LUT plus runtime forward
        sampling. The offline 64x64 Heitz LTC tables and GPU uploads of precomputed IBL cubes
        remain (§5.2).
  - [~] **Shadows**: directional, cascaded (texel-snapped), spot and point maps are in
        `LteShadowMap`/`LteShadowCascades` with the forward binding; `visibilityPcss` and
        `visibilityVsm` provide the CPU quality-tier references. The shader still records PCF;
        stencil shadow volumes and the GPU PCSS/VSM variants are consciously deferred (§5.3).
  - [~] **Ambient occlusion and reflections**: the depth/normal SSAO pass and CPU reference are
        in, with `computeHbaoOcclusion`/`computeSaoOcclusion`/`computeGtaoOcclusion` variants;
        SSR/SSPR use bounded screen-space marches with Hi-Z verification where available
        (`LteReflection`, `LteTransmission`, `LteHiZTrace`). The GPU pass still uses the
        normal-oriented SSAO kernel; the four-variant shader dispatch remains (§5.4).
  - [ ] **Global illumination**: radiance cascades (2D first, probes later) as the flagship
        compute experiment, with DDGI-style probes and baked lightmaps as the honest
        alternatives. It is the one family that must wait for a frame-cost baseline (§5.5).
  - [~] **Transparency**: sorted blending and alpha test from the existing `RenderState`,
        hashed alpha testing (needs TAA to look right), weighted blended OIT as the default
        answer, and layered/stochastic WBOIT as the quality upgrade. `WboitPass`/CPU resolve is
        landed (`[transparency][wboit]`); layered/stochastic quality remains. Deferred shading costs us
        alpha-tested foliage, *not* OIT - the compatibility table is in the note (§5.6).
  - [~] **Post-processing**: the `RGBA16F` chain has bloom (with a physical prefilter variant),
        tonemapping (`None`/Reinhard/ACES/Hable/Lottes), ordered/blue-noise dither, VDR
        quantization (`quantizeVdr`), film grain, DOF with bokeh, motion blur, SMAA/FXAA and
        TAA. MSAA needs a multisampled `RenderTarget` resolve and 10-bit output remains
        unvalidated on 8-bit devices (§5.7).
  - [~] **Geometry and scale**: `InstanceBuffer` uploads the per-instance `RGBA32F` SSBO and
        `recordInstancedDraw` emits `OpDrawIndexedTrianglesInstanced`; `batchSubmeshesByMaterial`
        groups by material; `GpuCullPass` records compute-driven indirect draws; `LodChain`/
        `LodSelector`/`LodMeshChain` and `FloatingOrigin`/`FrameUniforms::worldOrigin` cover LOD
        selection and camera-relative worlds; `Elv::Util::Ray` + `Camera::rayThroughPixel` +
        `GltfSceneView::pick` cover 3D picking. The automatic LOD simplifier and a production
        instance-scene binding remain (§5.8).
  - [~] **Sky, water and particles**: skybox and cubemaps (which double as the IBL source),
        a precomputed atmosphere, FFT-based fBm for water (a compute shader with a forward-DFT
        CPU reference, exactly the light-cluster pattern), GPU particles, and froxel
        volumetrics on the cluster grid (§5.9). The CPU atmosphere LUT + skybox term, HLSL
        ocean compute reference, GPU particle compute/indirect seam and froxel fog are landed;
        production bakes/refinement remain.
  - [ ] **Explicitly refused** for now, with the reason in the note: hardware ray tracing, mesh
        shaders, bindless/descriptor indexing, variable-rate shading, volumetric 3D-texture GI
        and stereo rendering. The five-target promise (Vulkan 1.0, GL 4.5, GLES 3.2,
        D3D11 SM 5.0, D3D12) is what refuses them, not taste (§8). Two things that *used* to be
        on this list - per-sample shading and hardware tessellation - turned out to be available
        on every target and moved to "planned", which is why the note keeps the two lists apart.
- [~] The material library has a CPU reference and a compute-shader translation: each recipe is
      a per-pixel pure function, packed into `ProceduralMaterialParams` and evaluated by
      `Shaders/procedural_material.comp.hlsl` with the shared `procedural_noise.hlsl` include;
      `LteProceduralMaterial` maps samples to the 3D `MaterialDescription`,
      `ProceduralMaterialTextures` packs the sample buffer into forward material images and
      `ProceduralMaterialCache` reuses them. Terrain composition and the full icon compositor
      (including material fills and the stone cube) have compute pipelines
      (`terrain_material.comp`, `IconGpuRenderer`); a custom `SurfaceMaterial` callback still
      needs pre-baking or the CPU path, and motion blur still lacks a Sandbox velocity source
      (`docs/PROCEDURAL.md` §8, `docs/graphics/RENDERING_ROADMAP.md` §11).
- [x] The procedural **icon** generator exists: the union of the five `forceicons2`
      references - padded SDF/MSDFA payloads (`Procedural/LteIconSdf`), the stock glyph
      library (`LteIconGlyphs`), per-layer materials, five style presets, the ray-cast stone
      cube and a name-keyed atlas (`LteIconRenderer`). `[procedural][icon]` pins the padding
      block, both rasterisers, the glyph and palette tables, determinism, the `Cut` role and
      the atlas manifest.
- [x] A `WODI` stored vector image is an **input** as well as an output: one payload decoder
      (`GFX/LteImageDecode`, shared with the font atlas), the `readStoredVectorImage` /
      `writeStoredVectorImage` wrappers, `iconSdfFromStoredVectorImage` and
      `iconSdfFromStoredCharacter` into `IconSdfImage`, `iconSdfFunction` into an analytic
      `SdfFunction`, and `GuiAtlasEmblem` to chase one into a generated widget element. A
      vector asset authored by FontPacker therefore sits next to the stock glyphs and the
      procedural fields rather than replacing them (`[procedural][icon][wodi]`).
- [x] Icons can **wear a GUI theme**: `iconPaletteFromGuiAtlas()` samples a generated widget
      atlas (panel stone, button plate, checked-box gold, thumb ruby, parchment detail) into an
      `IconPalette`, and `Sandbox --icons <dir> <theme>` renders the catalogue a second time
      with it, plus the theme's CSS `border-width` as the carved bevel. The reference set stays
      untouched, so the port is still checked against the original look
      (`[procedural][icon][theme]`).
- [x] Icons can wear a GUI theme's **materials**, not only its colours: `IconFillMode::Material`
      fills a layer from a `SurfaceMaterial`, `iconSurfaceMaterial()` builds `IconMaterial`
      (`Stone`, `Steel`, `Gold`, `Gem`, `Parchment`) out of `LteGuiMaterials`' own recipes in an
      `IconPalette`, and `iconTexturedLayerStyle()` keeps a role's outline/rim/glow/chamfer
      while handing the gloss, metalness and micro-height to the material. The renderer collects
      the samples over the layer's bounds and tilts the surface normal by the slope of the
      micro-height, so the grain embosses instead of merely tinting; the palette reaches it
      through `materialTint`, which is what makes "themed palette", "textured" and "themed and
      textured" two independent switches rather than three code paths. `Sandbox --icons <dir>
      <theme>` writes `themed/` and `textured/` side by side
      (`[procedural][icon][theme]`).
- [x] What the icon pipeline still owes: the icon-set **JSON loader** lives in the Sandbox
      (`IconSetJson` / `Sandbox/IconSetJson.*`: parse/serialise `lotte.icon-set`, build
      renderable `IconDemoEntry` values; `[procedural][icon][json]`); the GPU port of the painter
      (`docs/PROCEDURAL.md` §8) remains open.
- [x] `QueryOcclusionGate` records the Kaldi query vocabulary (`createPool`, `resetRange`,
      `begin`, `end`, `readResults`) and resolves callback results into its table; a renderer
      still has to bracket candidates and submit the readback, while the hierarchical path is
      implemented and tested on the CPU (`docs/graphics/CULLING.md`).
- [x] `LinearFrameGraph` now schedules, derives barriers from every hazard, plans transient
      aliasing, assigns passes to the graphics/compute queue and culls passes that cannot reach an
      external output. Recording to `Kld::GfxOp` remains the renderer's translation step.
- [ ] There is no scene graph, and the culler does not assume one: `Elv::Util::cullByFrustum`
      takes a span of volumes and finds `classify` by ADL. `Elv::Util::SpatialHash`
      (`Elvavena/Util/Math/ElvSpatialHash.hpp`) is the uniform-grid broad-phase index over that
      span; a BSP/sector layer remains a future specialization, not a replacement for it.
- [ ] `MhPipeline`-style wrappers are intentionally absent: Kaldi's `Pipeline`, binding
      layouts and `OpBind*` opcodes already cover that level, and a second wrapper would
      duplicate the HAL.
- [x] Kaldi `Swapchain`/`RenderPass` RAII proxies now exist in `Kld::oop_detail` and are aliased
      from `LteKld.hpp`; the raw opcode vocabulary remains available, and `createSwapchainRaw`
      is the explicit opt-out.
- [ ] The GPU command sequences recorded by `MeshBuilder`, `GuiGeometryBatch` and
      `KaldiGuiRenderer` are only smoke-tested: the Sandbox renders a cursor every frame
      through the Vulkan backend, but nothing asserts the resulting pixels yet.
- [x] Text and geometry are covered by `testTextPipeline()` and `testGeometryBatches()` in
      `Sandbox`; the font and vector-image formats by `testFontParser()` and
      `testFontRoundTrip()`. `UnitTests/tests/text/FontRoundTripTests.cpp` additionally checks
      the version 1/2/3 advance encodings, the raw version 3 header offsets, the padded
      glyph quad and the `WODI` geometry helpers; `TextRenderingTests.cpp` covers the
      repository, atlas packing/upload recording, per-vertex colour/weight, decoration
      quads and multi-page draw runs. The CPU half of the cursor/texture code is covered
      by `CursorTests` and `WriteableTexture2DTests`; the renderer itself has no
      automated frame-level/pixel test.
- [ ] The CBOR map variants of the FontPacker specification are not implemented.
- [x] `KerningMap` and the glyph map stay `std::unordered_map`s in memory, but the
      exporter sorts both by code point, so exported font files are byte-deterministic
      and match FontPacker's `QMap` ordering.
- [x] Font/vector-image formats are read/written through `Elv::Io::DataStream`;
      `loadFontFace()` opens its bytes through `Elv::Io::System` or consumes an
      already-open `Elv::Io::Device`, and `readStoredVectorImage()` /
      `writeStoredVectorImage()` are the `WODI` wrappers. The `.wodf` font face still has no
      saver wrapper.

## Build notes

This is a qmake project. Makefiles are generated artifacts and are intentionally ignored
by the repository. Regenerate them from the existing shadow build directory, for example:

```sh
cd build/Desktop-Debug
/usr/bin/qmake6 ../../Project.pro
```

Do not edit source-tree Makefiles to fix Lotte build behavior; update the `.pro` or
`.pri` files and regenerate. Do not create Makefiles in this folder.

## Runtime, material and property additions

- `Gui/Core/LtePropertyModel.hpp` / `.cpp`: `PropertyType`, `PropertyValue`, `PropertyDescriptor`, `PropertyChange` and `PropertyModel` (validated typed getters/setters, category ordering, read-only enforcement).
- `Gui/Controls/LtePropertyGrid.hpp` / `.cpp`: `PropertyGrid`, a `ListBox` inspector over a model with Enter-to-edit, Space bool toggle, commit/cancel and `propertyChanged`; `[gui][property]`.
- `Gui/Core/LteLabelEdit.hpp` and view additions: `LabelEditState` plus ListView incremental search/label edit and TreeView label edit (`setLabelEditable`, `beginLabelEdit`, `commitLabelEdit`, `cancelLabelEdit`, `labelEdited`); `[gui][listview][label]`, `[gui][treeview][label]`.
- `Material/LteLegacyOracle.hpp` / `.cpp`: CPU oracle `legacyFogFactor`/`legacyFogColour`, `legacyVertexLight`, `sampleOracleTexture` and `rasterizeLegacyTriangle` (perspective-correct, nearest fetch, lightmap, `blendDetail`, fog); `[material][oracle]`.
- `.lss` legacy compatibility: `LegacySurfaceOptions` on `SurfaceScript`/`MaterialDescription`, parser + writer support for `autosprite2`, `projectionShadow`, `nomipmaps`, `nopicmip`, `clampTime`, `tesssize <n>` and `entityMergable`; `[surface][legacy]`.

## Editor, accessibility and renderer additions

- Accessibility roles for Menu/MenuBar/MenuItem, Tabber (`TabList`), Splitter, ScrollBar and catch-up on SpinBox/CheckedListBox/ScrollArea; `[gui][access][roles]`.
- Validation/AutoComplete: `AutoCompleteSource::{FileSystem,History}`, `AutoComplete::complete`/history/file lister, editable `ComboBox` free text, blinking `ErrorProvider`, `GridDecoration` storage/render/accessibility, `regexRule`, `ValidationRuleRegistry` + `scriptRule`; `[gui][validation][a2]`.
- Input contracts: `ClipboardBackend`/`MemoryClipboardBackend`/`clipboardFor`, `DragImage` + `DragDropManager::paintDragImage`, `RichTextDocument` with MML round-trip and `TextInput` rich clipboard; `[gui][richtext][a3]`.
- Dispatch: `UiDispatcher::invokeAsync` futures + `std::stop_source`/`TaskCancelled`, `TimerQueue`, `ApplicationContext` idle/exit/timers, `MessageFilterChain` global hooks; `[gui][async][timer][idle][hooks]`.
- Property/view polish: `PropertyTransaction` undo/redo/rollback, `PropertyGrid` category rows/custom caption-value paint/transactions, `LabelEditState` UTF-8 caret, double-click label edit, case-insensitive incremental search; `[gui][property][undo]`, `[gui][property][grid]`, `[gui][label][a5]`.
- Detail: `DetailQuality` switch, `MacroSettings`/`blendMacro`/`macroUv`, `TextureSlot::Macro`, `.lss` `macro` + detail quality round-trip, deferred detail resolve contract (`GFX/LteDeferredDetail.*`); `[detail][macro][deferred]`.
- `AssetPicker` filterable asset list; `[gui][assetpicker]`.
- `DecalMeshPass` `DecalDepthState` records `OpSetDepthStencilState` and restores the opaque state; `[decals][mesh][depth]`.
- Legacy `.lss` switches convert to pipeline state (`LegacyPipelineState`, `legacySampler`, `legacyAnimationTime`, `legacyTessellationLevel`, `TessellationPass::tessellationLevelFor`); `[surface][legacy][pipeline]`.

- Forward detail and macro uniforms: `MaterialSurfaceUniforms` carries detail quality (`detail.z`) and macro factors (`macro`), `MaterialTextureHandles::macro` binds slot 31 in `lambert.frag.hlsl`, and `proceduralDetailSettings`/`proceduralDetailSample`/`applyProceduralDetail` provide procedural detail generation; `[detail][forward]`, `[detail][procedural]`.
- SSR Hi-Z verification: `ReflectionFrame::hierarchy` enables Hi-Z verification of SSR candidate hits in `marchScreenSpaceReflection`; `[reflection][ssr][hiz]`.
- Query occlusion and occluder depth: `QueryOcclusionGate` result table (`reset`/`setQueryResult`/`clearResults`/`testQuery`), `OccluderDepthImage` + `buildOccluderDepthImage` + `readbackOccluderDepthImage`; `[occlusion][query][occluder]`.
- Portal consumer bindings: `bindPortalConsumers` resolves mirror/portal materials to child-view targets and colour handles; `[portal][consumer][forward]`.

- Portal consumer slot: `MaterialTextureHandles::portal` binds slot 32, `MaterialSurfaceUniforms::portal` carries enable/reciprocal-size, and `lambert.frag.hlsl` samples the portal target in screen space for mirror/portal materials; `[detail][forward]`.
- Occluder depth pass: `GFX/LteOccluderPass.*` (`OccluderDepthPass`, `occluder.vert.hlsl`/`occluder.frag.hlsl`) records depth-only occluder draws and `recordReadback` for the depth image; `[occlusion][occluder][pass]`.
- Text shaping: cross-run kerning, runtime ligature rules, width-based line wrapping and bidi resolution (`LteBidi`); `[text][layout]`, `[text][bidi]`.
- Pipeline/state cache: content-keyed `GraphicsPipelineCache` shared by `ForwardPass`/`ShadowPass`, and `RenderStateCache` coalescing dynamic material state; `[graphics][pipeline][cache]`.
- Height/parallax binding: `TextureSlot::HeightMap` reaches forward binding 33 with a black fallback, `MaterialSurfaceUniforms::surface.w` carries `heightScale`, and `lambert.frag.hlsl` samples the height field for the single-step offset; `[material][height]`.
- Sampler budget: the six point-shadow faces are one 3x2 atlas (`Gfx::PointShadowAtlasColumns`/`Rows`, `Gfx::pointShadowAtlasTile`, `ShadowPass::record` with a tile), so the forward fragment shader declares `ForwardPassSampledTextureSlotCount` = 29 sampled textures, inside the 32-sampler ceiling every GL profile imposes (`ForwardPassSampledTextureSlotLimit`; the layout carries a `static_assert`); `[forwardpass][atlas]`.
- Icon-set JSON loader: `Sandbox/IconSetJson.*` parses/serialises `lotte.icon-set` and builds renderable catalogue entries; `[procedural][icon][json]`.
- Query occlusion recording: `QueryOcclusionGate::createPool`/`resetRange`/`begin`/`end`/`readResults` and callback resolution; `[occlusion][query]`.
- Spatial broad phase: `Elv::Util::SpatialHash` uniform grid over `Aabb`s with deterministic candidate queries; `[elvavena][spatial]`.
- Surface detail references: `bumpNormal`/`bumpNormalFromHeights`, bounded `parallaxOcclusion` (POM with optional silhouette clipping/self-shadowing), `ShellSettings`/`shellOffset`/`shellOpacity`, `MeshPatch` topology in `MeshData` and `displaceBezierTopology`; `[material][detail][surface]`, `[bezier][tessellation][mesh]`.
- Lighting references: `shadeBlinnPhong`, `shadePunctual`, `shadeArea`, `LtcTable`/`areaLightLtc`; `[material][lighting][ltc]`.
- Shadow quality references: `visibilityPcss` and `visibilityVsm` on `DirectionalShadowMap`; `[shadow][pcss][vsm]`.
- SSAO variants: `computeSsaoVariant`, `computeHbaoOcclusion`, `computeSaoOcclusion`, `computeGtaoOcclusion`; `[screenspace][ssao]`.
- Post additions: `ToneMap::Lottes`, `quantizeVdr`, and `BloomSettings::physical`; `[postchain][grading][bloom]`.
- Instancing/batching: `InstanceBuffer`, `recordInstancedDraw`, and `batchSubmeshesByMaterial`; `[instancing][draw]`, `[mesh][batching]`.
