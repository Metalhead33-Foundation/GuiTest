# Plugins {#doc_plugins}

*Optional modules that plug into Lotte's types through the shared headers - the layout, the build wiring and the first four*

Status: note (revision 1 — 2026-12-25). A plugin is a shared library under `Plugins/` that
Lotte does **not** link: it links Lotte, converges on Lotte's own types and is linked by
whoever wants it (a harness, a tool, a game). The first four are the glTF importer, the
Assimp bridge, the procedural-material recipe library and the BSP level reader. The first three
moved out of `Lib/Lotte` to make the library leaner; the fourth was a Sandbox demonstration that
became a plugin because it is a format the engine deliberately does not own.

## 1. What a plugin is, and what it is not

| Rule | Why |
|---|---|
| A plugin links Lotte; Lotte never links a plugin | one direction keeps the dependency graph acyclic and lets Lotte build without any plugin present |
| A plugin keeps its own export macro (`MH_<NAME>_API`) and its own `*Lib.hpp` | `LotteLib.hpp` guards Lotte's symbols; a plugin's symbols need the same treatment for a Windows build |
| A plugin's types are Lotte's types (`Gfx::MeshData`, `Material::MaterialDescription`, the `Scene` types) | a plugin is a loader on the existing asset substrate, not a second streaming runtime or a second mesh/material model ([`ASSET_PIPELINE.md`](ASSET_PIPELINE.md) §3) |
| The plugin lives under `Plugins/<Name>/`, headers as `<Name>/...` | `Plugins/` is the include root, the same way `Lib/` is for the engine libraries |
| A plugin has a `README.md` with `\page mod_<lowercase>` | module pages are registered in [`modules/index.md`](modules/index.md) and checked by `UnitTests "[docs]"` |

A plugin is **not** a dynamic loader plug-in: nothing `dlopen`s it, nothing discovers it at
run time, and no manifest names it. It is a shared library with a small, documented surface
and a build order in `Project.pro`, exactly like `Haruka` or `Sepha` - the word "plugin" says
*optional for Lotte*, not *loaded at run time*.

## 2. The first four

| Plugin | Library | Was | Linked by |
|---|---|---|---|
| [`Plugins/Gltf`](../Plugins/Gltf/README.md) (`mod_gltf`) | `LotteGltf` | `Lib/Lotte/Asset/LteGltfIO.*`, `LteGltfMesh.*`; the fastgltf/simdjson/simdutf link on `Lotte.pro` | `Sandbox` (runtime import), `Tools/AssetConverter`, `UnitTests` |
| [`Plugins/Assimp`](../Plugins/Assimp/README.md) (`mod_assimp`) | `LotteAssimp` | `Lib/Lotte/Asset/LteAssimpIO.*`, `LteAssimpMaterial.*`, `LteAssimpMesh.*`; `-lassimp` on `Lotte.pro` | `Tools/AssetConverter`, `UnitTests`, `Sandbox` |
| [`Plugins/Procedural`](../Plugins/Procedural/README.md) (`mod_procedural`) | `LotteProcedural` | `Lib/Lotte/Procedural/LteMaterialLibrary.*`, `Material/LteProceduralMaterial.*`, `GFX/LteProceduralMaterialTextures.*`, and the recipe half of `Procedural/LteMaterialGpu.cpp` | `Sandbox`, `UnitTests` |
| [`Plugins/Bsp`](../Plugins/Bsp/README.md) (`mod_bsp`) | `LotteBsp` | the demonstration reader that lived in `Sandbox/BspLevel.*`; no library was ever linked for it | `UnitTests` (`[bsp]`); `Sandbox` links it for the level archive it will mount |

What **stayed** in Lotte is what the engine shares: the atlas helpers (`LteRectPacking`,
`LteShelfPack`, `LteAtlasAllocator`, `LteGuiAtlas`), the SDF and the surface canvas
(`LteSdf`, `LteSurfaceCanvas`), the GUI theme palette (`LteGuiMaterials`), the icon pipeline,
and the packed GPU block with its passes (`LteMaterialGpu`: `ProceduralMaterialParams`,
`ProceduralMaterialPass`, `TerrainMaterialPass`). The procedural plugin's README has the
reason per row.

## 3. Build wiring

`Project.pro` builds a plugin as an ordinary subdir, after Lotte:

```qmake
SUBDIRS = ... Lotte Gltf Assimp Procedural ...
Gltf.subdir = Plugins/Gltf
Gltf.depends = Lotte
```

A consumer opts in with the plugin's `.pri`, which does three things: puts `Plugins/` on the
include path (so `<Gltf/LteGltfIO.hpp>` resolves), adds `-L<build dir> -lLotteGltf`, and
includes `Lotte.pri` so Lotte and its dependencies come with it:

```qmake
include($$PWD/../Plugins/Gltf/Gltf.pri)
```

Because no binary carries an rpath in this tree, a harness that links a plugin needs the
plugin's build directory on `LD_LIBRARY_PATH` as well - the root `README.md` lists the full
lines.

## 4. The shader question, recorded

A plugin does **not** get its own shader table today: `Tools/ShaderGen` writes a fixed
`LotteShaders.cpp` and `Lotte::Gfx::embeddedShader()` looks names up in it. The procedural
plugin's shaders therefore stay in `Lib/Lotte/Shaders/shaders.manifest`; `procedural_noise.hlsl`
and `procedural_material_eval.hlsl` are shared with `terrain_material.comp.hlsl`, which is
Lotte's anyway. Giving a plugin its own manifest means parameterising `ShaderGen`'s output
name and table symbol - a small, separate change to [`graphics/OFFLINE_SHADERS.md`](graphics/OFFLINE_SHADERS.md)'s
tool, not a plugin-layout question.

## 5. Adding a plugin

1. `Plugins/<Name>/` with `<Name>Lib.hpp` (`MH_<NAME>_API`), the sources, and `<Name>.pro`
   (`TEMPLATE = lib`, `TARGET = Lotte<Name>`, `DEFINES += MH_<NAME>_EXPORT`, `include` of
   `Lotte.pri`).
2. `<Name>.pri` - the consumer hook of §3.
3. `README.md` in the shape [`DOCUMENTATION.md`](DOCUMENTATION.md) §3 gives: the `\page
   mod_<name>` line, the Status line, build facts, the Implemented table, the TODOs.
4. One row in [`modules/index.md`](modules/index.md) (the `[docs]` test fails until it exists).
5. `Project.pro`: `.subdir`, `.depends`, and the consumer's `.depends` if a harness or tool
   links it.

## References

- [`ASSET_PIPELINE.md`](ASSET_PIPELINE.md) §3 - tooling first and the runtime importers as
  plugins: the direction the glTF and Assimp plugins follow.
- [`DOCUMENTATION.md`](DOCUMENTATION.md) §3 and §11 - the module-page shape and the checks.
- [`PROCEDURAL.md`](PROCEDURAL.md) - the design of the procedural-material library.
- [`modules/index.md`](modules/index.md) - the module pages, including the four plugins.
- `Project.pro`, `Lib/Lotte/Lotte.pro` - the build order and what Lotte links (no glTF, no
  Assimp, no recipe library).
