# 3D rendering and scene graph {#doc_tutorial_rendering_3d}

*Lotte 3D in practice: KaldiContext, meshes, materials, SceneGraph, culling, shadows, HDR post-processing, and RenderSurface*

Status: guide - Audience: developers moving beyond a single triangle (\ref doc_kaldi_tutorial) to
a full PBR HDR 3D scene modeled on `Sandbox/GltfSceneView` and the level scenes
(`BspScene`, `JklScene`, `BuildScene`, `DaggerfallScene`).

## 1. Document map

| Section | What you build |
|---|---|
| §2 | Loading a backend with `KaldiContext`, `ResourceFactory`, and `ClipSpaceConventions` |
| §3 | Building `VertexLayout`, `MeshData`, materials, offline embedded shaders, and custom shaders (`ShaderLibrary` and `.lss`) |
| §4 | Organizing worlds in `SceneGraph` (transforms, skins, animation, paging, physics seam) |
| §5 | Recording a complete HDR frame (culling, Hi-Z, CSM, IBL, forward/deferred, post-chain) |
| §6 | Presenting a 3D viewport inside GUI via `RenderSurface` and `TextureView` |
| §7 | References |

## 2. Booting `KaldiContext` and reading conventions

`Lotte::Gfx::KaldiContext` loads a Kaldi backend shared library (`libKaldiGL.so`,
`libKaldiGLES.so`, `libKaldiVK.so`, `libKaldiD3D11.so`, `libKaldiD3D12.so`) via `dlopen` using
the `Kld::SystemWindowInfo` produced by \ref mod_sepha, and exposes a `ResourceFactory` plus
the backend's `ClipSpaceConventions`:

```cpp
#include <Lotte/GFX/LteCamera.hpp>
#include <Lotte/GFX/LteKaldiContext.hpp>

// `nativeInfo` came from Sph::Window::nativeWindowInfo(); keep the window alive longer.
auto kaldi = Lotte::Gfx::KaldiContext::create(backendPath, nativeInfo, width, height);
Lotte::Gfx::ResourceFactory& factory = kaldi->resources();
const Lotte::Gfx::ClipSpaceConventions& conv = factory.conventions();

Lotte::Gfx::Camera camera(conv);
camera.lookAt(eye, eye + forward, up);
camera.setPerspective(fovY, aspect, nearPlane, farPlane);
```

Always derive projection matrices, front-face winding (`conv.frontFace(...)`), and screen-space
Y flips (`conv.yDown()`) from `ClipSpaceConventions` so the same rendering code runs identically
across Vulkan, OpenGL, OpenGL ES, Direct3D 11, and Direct3D 12 (\ref doc_backend_matrix).

## 3. Meshes, materials and offline shaders

Lotte carries **no run-time shader compiler**. Every shader in `Lib/Lotte/Shaders/` is compiled
offline by \ref mod_shadergen (`dxc` for HLSL, `naga` for WGSL) into SPIR-V 1.0 word arrays
linked into `libLotte` (\ref doc_shaders, \ref doc_offline_shaders):

```cpp
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteForwardPass.hpp>
#include <Lotte/GFX/LteVertexFormat.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>

// Keep attribute order aligned with the surface pass (`Tangent` must stay present).
const Lotte::Gfx::VertexLayout layout = Lotte::Gfx::VertexLayoutBuilder {}
    .with(Lotte::Gfx::VertexChannel::Position)
    .with(Lotte::Gfx::VertexChannel::Normal)
    .with(Lotte::Gfx::VertexChannel::Tangent)
    .with(Lotte::Gfx::VertexChannel::Colour0)
    .with(Lotte::Gfx::VertexChannel::TexCoord0)
    .with(Lotte::Gfx::VertexChannel::TexCoord1)
    .build();

const auto& vs = Lotte::Gfx::embeddedShader("lambert.vert");
const auto& fs = Lotte::Gfx::embeddedShader("lambert.frag");
const auto attrs = layout.attributes();
Lotte::Gfx::Pipeline pipeline(
    { Lotte::Gfx::ShaderBinary(vs.stage, vs.wordSpan()),
      Lotte::Gfx::ShaderBinary(fs.stage, fs.wordSpan()) },
    std::vector<Kld::AttributeDescriptor>(attrs.begin(), attrs.end()),
    layout.stride());

auto forwardPass = Lotte::Gfx::ForwardPass::create(factory, pipeline);
forwardPass.setMaterialSurface(
    Lotte::Gfx::materialSurfaceUniforms(Lotte::Material::MaterialDescription {}));
```

Geometry arrives through canonical `.lmesh` files (`LteMeshFormat.hpp`), \ref mod_gltf,
\ref mod_assimp, or one of the level plugins. Surface shaders map uniformly onto
`MaterialDescription` (or `.lss` scripts — see \ref doc_materials for the full nine-surface
walkthrough).

### 3.1 Custom precompiled shaders (`ShaderLibrary` and `.lss`)

Games and mods often need non-PBR effects (magic portals, energy blades, laser bolts, smoke,
stylized toon shading) or specialized PBR variants without rebuilding `libLotte`. Lotte keeps
compilation strictly offline via \ref mod_shadergen (`dxc`/`naga` -> Vulkan 1.0 SPIR-V) with two
delivery options:

- **Loose or archived `.spv` files** (`ShaderGen manifest out/ --spv-only`), loaded at run time
  through `Elv::Io::System` (for example `PhysFS::System` or an `.epak` archive).
- **Game-embedded C++ tables** (`ShaderGen manifest out/ --output-stem GameShaders --namespace Game::Shaders --symbol-prefix kGameShader`),
  compiled into your game binary and exposing an inline `embeddedShaders()` span helper.

`Lotte::Gfx::ShaderLibrary` unifies both behind one thread-safe registry with a strict 4-level
lookup priority (1. in-memory `registerShader()`, 2. game-embedded `registerEmbeddedTable()` in
reverse registration order, 3. mounted `Elv::Io::System` roots, 4. built-in `embeddedShaders()`
fallback):

```cpp
#include <Lotte/GFX/LteShaderLibrary.hpp>
#include <Lotte/Scene/LteSceneRender.hpp>

Lotte::Gfx::ShaderLibrary shaderLib;
shaderLib.addFileSystem(physfs, "shaders", ".spv");         // 3. PhysFS / .epak
shaderLib.registerEmbeddedTable(Game::Shaders::embeddedShaders()); // 2. game binary
// Optional runtime override (e.g., mod or debug variant):
// shaderLib.registerShader("portal.frag", Kld::ShaderStage::Fragment, customWords); // 1.

// Wire into SceneGraph rendering so materials with custom shaders switch automatically.
Lotte::Scene::SceneRenderCache renderCache;
renderCache.setShaderLibrary(&shaderLib);
```

Reference custom SPIR-V modules directly from `.lss` surface scripts (at surface level or per
`stage`) using `shadingModel custom`:

```lss
materials/fx/portal
{
    shadingModel custom
    shaderProgram portal_prog
    vertexShader "shaders/portal.vert.spv"
    fragmentShader "shaders/portal.frag.spv"
    shaderParam 0 0.2 0.7 1.0 1.5
    blend add
    depthWrite off
    queue transparent
}
```

The same `ShaderLibrary` / `CustomShaderSpec` / override structs work across every 3D pass:

- **`SceneRenderCache` / `SceneRenderAdapter`**: `setShaderLibrary(&shaderLib)` automatically
  builds and caches custom pipelines for any `MaterialDescription` where
  `customShader.hasCustomStages()` is true inside `recordForward()`.
- **`ForwardPass`**: `ForwardPass::createFromShaders(factory, shaderLib, spec, attrs, stride)`
  or `pass.setCustomPipeline(&pipeline, materialCache, state, frontFace)`.
- **`DeferredPass`**: `DeferredPass::create(factory, w, h, shaderLib, spec)` or the
  `DeferredShaderOverrides` overload.
- **`WboitPass`**: `WboitPass::create(factory, w, h, WboitShaderOverrides)` and
  `wboit.setEmitPipelineFromShaders(shaderLib, spec, attrs, stride)`.
- **`ParticlesPass`**: `ParticlesPass::create(factory, maxParticles, ParticleShaderOverrides)`.

## 4. Populating `SceneGraph`

`Lotte::Scene::SceneGraph` is backend-neutral and uses double-precision transforms paired with
`FloatingOrigin` so large worlds never suffer float jitter:

- **Hierarchy and rendering:** `SceneTransform`, `SceneStaticMesh`, `SceneLight`,
  `SceneCamera`, `SceneLodNode`, `SceneSwitchNode`, `SceneParticles`, `SceneTerrain`.
- **Animation and skinning:** `SceneSkinNode` drives joint palettes from `SceneAnimation` clips
  and `ScenePose` blending/crossfades/IK.
- **Large worlds:** `ScenePager` + `StreamingScenePageProvider` evict and stream distance-keyed
  cells via Euphemy's scheduler and `GpuAssetStreamer`.
- **Physics seam:** `LteScenePhysics.hpp` exposes callback hooks so *your game* plugs in its
  own physics engine; Lotte intentionally links none.
- **Picking and gizmos:** `LteScenePicking.hpp` performs CPU ray queries (`Elv::Util::Ray`),
  and `LteSceneManipulator.hpp` provides interactive transform gizmos with undo/redo.

## 5. Recording a complete HDR frame

Every `Sandbox` 3D scene follows the same disciplined frame order:

1. **Shadows:** Split the camera frustum with `Lotte::Gfx::computeCascades()` into three
   texel-snapped cascades, render opaque casters (skipping translucent water and `polygonOffset`
   decals) into `CascadeShadowAtlas` via `ShadowPass`, and bind the atlas handles into
   `FrameUniforms`.
2. **Clear and skybox:** Begin the `HdrChain::sceneTarget()` pass with `clearColor = true` and
   `clearDepth = true`, then draw the cubemap sky with `SkyboxPass` (using precomputed
   irradiance, GGX-prefiltered specular, and BRDF LUT from `IblPrefilterPass`).
3. **Update and cull:** Call `Lotte::Scene::updateScene(graph, ctx)` and
   `Lotte::Scene::cullScene(graph, camera, cullSettings)`. Wire `HiZOcclusionConsumer` verdicts
   (and `ClusterPass` for many punctual lights — \ref doc_clustered_lights) into culling
   (\ref doc_culling).
4. **Surface pass (3 queues):**
   - **Opaque and alpha-cutout** (`SurfaceConstants::AlphaTestFlag`, cutoff in
     `surfaceParameters.w`, depth write on, blend off).
   - **Coplanar `polygonOffset` decals** (`depthBiasEnabled = true` with negative constant/slope
     factors pulling decals toward the camera; set `UnlitFlag` for multiplicative stain/scorch
     decals so they darken walls using raw linear albedo instead of HDR-lit radiance).
   - **Translucent** (`depthWriteEnabled = false`, alpha blending or `WboitPass` — see
     `GltfSceneView` and `JklScene`).
5. **Depth hierarchy and occlusion:** Call `hdr->recordDepthHierarchy(...)` and
   `hiZConsumer->recordHierarchy(...)` to feed next frame's occlusion verdicts.
6. **Reset fixed-function state and resolve HDR:** Explicitly clear `depthBiasEnabled = false`,
   disable depth test/write, disable blending, and call `hdr->resolve(grade, target, ...)` to
   run SSAO/HBAO/SAO/GTAO, bloom, auto-exposure, color grading/CLUT, FXAA/SMAA/TAA, and
   dithering into your presentation target.

For complex multi-pass graphs with automatic transient aliasing and barriers, schedule passes
through `LinearFrameGraph` and `FrameGraphExecutor` (\ref doc_frame_graph).

## 6. Presenting a 3D scene inside a GUI

Do not open a nested render pass while a GUI pass is active. Expose your 3D view through
`Lotte::Gfx::RenderSurface` (returning its resolved colour image handle and a monotonic
`revision()`), attach it to a `Lotte::Gui::TextureView`, and call `surface->render()` **before**
opening the GUI pass (\ref doc_gui_render_surfaces).

## 7. References

- \ref doc_kaldi_tutorial — low-level `GfxOp` and OOP proxy facade fundamentals.
- \ref doc_materials — glTF, Assimp, and the nine-surface `.lss` material tutorial.
- \ref doc_shaders, \ref doc_offline_shaders, \ref doc_shader_cache, \ref doc_shader_provenance.
- \ref doc_culling, \ref doc_clustered_lights, \ref doc_frame_graph, \ref doc_mirrors.
- \ref doc_backend_matrix, \ref doc_direct3d_native, \ref doc_rendering_roadmap.
- \ref doc_gui_render_surfaces — the 3D-inside-GUI prepass contract.
- \ref mod_lotte, \ref mod_kaldi, \ref mod_gltf, \ref mod_assimp, \ref mod_procedural,
  \ref mod_shadergen.
