\page mod_procedural Procedural

# Procedural

*The procedural-material recipe library: the world materials, out of Lotte and into a plugin*

**Status: Implemented.**

`Plugins/Procedural` is one of the first three plugins ([`docs/PLUGINS.md`](../../docs/PLUGINS.md)):
the natural-material recipe library that used to live in `Lib/Lotte/Procedural` and
`Lib/Lotte/Material`, together with its CPU evaluation of the packed compute block and its GPU
pack pass. The design reasoning stays in [`docs/PROCEDURAL.md`](../../docs/PROCEDURAL.md).

**What stayed in Lotte, and why.** The split follows one rule: what is shared with the rest of
the engine stays, the recipe library moves.

| Stays in `Lib/Lotte` | Why |
|---|---|
| `Procedural/LteRectPacking.*`, `LteShelfPack.*`, `LteAtlasAllocator.*`, `LteGuiAtlas.*`, `LteGuiAtlasParts.hpp` | the atlas helpers - every GUI theme and icon set packs with them |
| `Procedural/LteSdf.hpp`, `LteSurfaceCanvas.*` | the SDF primitives and the shading canvas every procedural painter shares |
| `Procedural/LteGuiMaterials.*` | the stone/gold/gem/parchment palette `LteGuiAtlas` paints the theme with |
| `Procedural/LteIcon*` | the icon pipeline (SDF rasteriser, glyph set, GPU renderer) |
| `Procedural/LteMaterialGpu.*` | the 144-byte `ProceduralMaterialParams` block the compute shaders read, `ProceduralRecipe`, and the passes that upload it (`ProceduralMaterialPass`, `TerrainMaterialPass`) - `Scene::SceneTerrainNode` records the terrain pass |
| the shader sources (in `Lib/Lotte/Shaders`, manifest entries included) | `procedural_noise.hlsl` and `procedural_material_eval.hlsl` are shared with `terrain_material.comp.hlsl` (still Lotte), and one embedded table serves both |

## Build and consumption

| Fact | Value |
|---|---|
| qmake target | `LotteProcedural` - `Plugins/Procedural/Procedural.pro`, shared library `libLotteProcedural` |
| Export macro | `MH_PROCEDURAL_API` (`ProceduralLib.hpp`), defined by `MH_PROCEDURAL_EXPORT` in `Procedural.pro` |
| Links | Lotte (and through it Elvavena, Euphemy, Kaldi headers) |
| Consumer hook | `include(Plugins/Procedural/Procedural.pri)` - puts `Plugins/` on the include path so `<Procedural/...>` resolves, adds `-lLotteProcedural`, pulls `Lotte.pri` |
| `Project.pro` subdir | `Procedural`, `.subdir = Plugins/Procedural`, `depends = Lotte` |

## Implemented

| File | What it holds |
|---|---|
| `ProceduralLib.hpp` | The export macro (`MH_PROCEDURAL_API`) |
| `LteMaterialLibrary.hpp` / `.cpp` | The world-material recipes: wood (five species), marble and granite (four families each), brushed metal with edge corrosion, running-bond brick, sand, snow, dirt, water, clouds, galaxy; `SurfaceMaterial` per recipe, `MaterialSample` without light |
| `LteProceduralMaterialEval.hpp` / `.cpp` | The recipe half of the packed block: `proceduralParams` per style, `withExtent`, `makeProceduralMaterial`, `evaluateProceduralMaterial`, `packProceduralSample`/`unpackProceduralSample`, `generateProceduralSamples`, `bakeSurfaceMaterial`, `evaluateTerrainPixel`/`generateTerrainSamples` |
| `LteProceduralMaterial.hpp` / `.cpp` | The 2D-to-3D bridge: `glossToRoughness`, `applyProceduralSample`, `materialDescriptionFromProcedural`, `proceduralDetailSettings` |
| `LteProceduralMaterialTextures.hpp` / `.cpp` | `ProceduralMaterialTextures` and `ProceduralMaterialCache`: packs the compute sample buffer through `procedural_material_pack.comp.hlsl` into five `RGBA16F` storage images (cached by key) and hands them to `MaterialTextureHandles` |

The compute dispatch itself (`ProceduralMaterialPass`, `procedural_material.comp`) is Lotte's:
the pass uploads the block, the recipe is this plugin's. The shaders are looked up through
Lotte's embedded table (`Gfx::embeddedShader("procedural_material.comp")`).

## TODOs and known gaps

- [ ] The shader sources and their manifest entries are still in `Lib/Lotte/Shaders`, because
      `terrain_material.comp.hlsl` includes them and one embedded table serves both. Moving
      them would need a per-plugin manifest and table (`Tools/ShaderGen` writes a fixed
      `LotteShaders.cpp` today).
- [ ] The tests are in `UnitTests` (`[procedural][materials]`), not in the plugin: a plugin has no
      test binary of its own yet.
- [ ] Compute-side material evaluation and packing (`procedural_material.comp.hlsl` and
      `procedural_material_pack.comp.hlsl`) are implemented via `ProceduralMaterialPass` and
      `ProceduralMaterialTextures`; keeping GPU results in sync with the CPU reference remains
      covered by `[procedural][materials]` tests.
