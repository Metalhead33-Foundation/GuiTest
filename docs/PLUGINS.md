# Plugins {#doc_plugins}

*Optional shared libraries under `Plugins/` — Lotte plugins and non-Lotte middleware*

Status: note - A plugin is an optional shared library under `Plugins/` that no core
library links. Seven plugins link `Lotte` and converge on its types (`Gltf`, `Assimp`,
`Procedural`, `Bsp`, `Jkl`, `Build`, `Daggerfall`); one (`Scripting`) is non-Lotte
middleware linking `Elvavena`, `Euphemy`, `WasmJIT/WasmBase` and optional QuickJS.

## 1. What a plugin is, and what it is not

| Rule | Why |
|---|---|
| Core libraries never link a plugin | One-way dependencies keep the graph acyclic and let `Elvavena`, `Euphemy` and `Lotte` build without any plugin |
| Each plugin owns its export macro (`MH_<NAME>_API`) and `*Lib.hpp` | Mirrors `LotteLib.hpp` for Windows symbol visibility |
| Lotte plugins reuse Lotte types (`Gfx::MeshData`, `Material::MaterialDescription`, `Scene`) | Plugins are loaders/recipes on the existing substrate, not second runtimes ([`ASSET_PIPELINE.md`](ASSET_PIPELINE.md) §3) |
| Lives under `Plugins/<Name>/`, included as `<Name>/...` | `Plugins/` is the include root, mirroring `Lib/` for engine libraries |
| Carries `README.md` with `\page mod_<lowercase>` | Registered in [`modules/index.md`](modules/index.md) and checked by `UnitTests "[docs]"` |

A plugin is **not** a `dlopen` runtime plug-in: no manifest or discovery scan loads it. It
is an ordinary shared library built in `Plugins/CMakeLists.txt` order — the word "plugin" means
*optional for core*, not *loaded dynamically*.

## 2. The eight plugins

| Plugin | Target | Dependencies | Role and consumers |
|---|---|---|---|
| \ref mod_gltf (`Plugins/Gltf`) | `LotteGltf` | `Lotte` (+ fastgltf/simdjson/simdutf) | glTF 2.0 / GLB importer (`LteGltfIO`, `LteGltfMesh`). Linked by `AssetConverter`, `Sandbox`, `UnitTests` |
| \ref mod_assimp (`Plugins/Assimp`) | `LotteAssimp` | `Lotte` (+ `-lassimp`) | Assimp `IOSystem`, material and mesh bridge. Linked by `AssetConverter`, `Sandbox`, `UnitTests` |
| \ref mod_procedural (`Plugins/Procedural`) | `LotteProcedural` | `Lotte` | World procedural-material recipes, CPU eval, `MaterialDescription` bridge, GPU pack pass. Linked by `Sandbox`, `UnitTests` |
| \ref mod_bsp (`Plugins/Bsp`) | `LotteBsp` | `Lotte` | Clean-room IBSP 46/47 level reader, Bezier patches, brush submodels and `BspCuller`. Linked by `Sandbox` (live level scenes) and `UnitTests` (`[bsp]`) |
| \ref mod_jkl (`Plugins/Jkl`) | `LotteJkl` | `Lotte` | Clean-room Sith `.gob`/`.cmp`/`.mat`/`.jkl` 3D sector-portal reader and `JklCuller`. Linked by `Sandbox` and `UnitTests` |
| \ref mod_build (`Plugins/Build`) | `LotteBuild` | `Lotte` | Clean-room Build Engine `.MAP` v7/`.ART`/`.GRP` 2.5D sector-portal reader and `BuildCuller`. Linked by `Sandbox` and `UnitTests` |
| \ref mod_daggerfall (`Plugins/Daggerfall`) | `LotteDaggerfall` | `Lotte` | Clean-room Daggerfall `WOODS.WLD`/`PAL.PAL`/`TEXTURE.XXX` streaming 2D cell-grid plugin. Linked by `Sandbox` and `UnitTests` |
| \ref mod_scripting (`Plugins/Scripting`) | `MhScripting` | `Elvavena`, `Euphemy`, `WasmJIT/WasmBase` (optional QuickJS) | Non-Lotte scripting middleware: direct-QuickJS runtime, `Binary` I/O and all WasmJIT embedder seams (`WasmItemModel.hpp` is header-only to keep `Lotte` out of `libMhScripting`). Linked by `Sandbox`, `UnitTests` |

Notice the naming convention: Lotte plugins are targeted as **`Lotte<Name>`**, while
non-Lotte middleware uses **`Mh<Name>`** (`MhScripting`).

What **stayed** in `Lotte` for procedural graphics: atlas helpers (`LteRectPacking`,
`LteShelfPack`, `LteAtlasAllocator`, `LteGuiAtlas`), SDF/surface canvas (`LteSdf`,
`LteSurfaceCanvas`), GUI palette (`LteGuiMaterials`), icon pipeline, and the packed GPU
block with its passes (`LteMaterialGpu`).

## 3. Build wiring

`Plugins/CMakeLists.txt` builds each plugin (gated by `MHLIB_PLUGIN_<NAME>`) after its dependencies:

```cmake
add_library(LotteGltf SHARED LteGltfIO.cpp LteGltfMesh.cpp)
add_library(MhLib::Gltf ALIAS LotteGltf)
target_include_directories(LotteGltf PUBLIC "${CMAKE_SOURCE_DIR}/Plugins")
target_link_libraries(LotteGltf PUBLIC MhLib::Lotte ...)
```

CMake consumers link `MhLib::<Name>` directly (propagating `Plugins/` includes and transitive
dependencies plus `BUILD_RPATH` with zero `LD_LIBRARY_PATH`). The standalone QMake `Sandbox`
receives every plugin through the generated `mhlib-consumer.pri`.

## 4. The shader question, recorded

A plugin does **not** get its own shader table today: `Tools/ShaderGen` writes a fixed
`LotteShaders.cpp` and `Lotte::Gfx::embeddedShader()` looks names up in it. The procedural
plugin's shaders therefore stay in `Lib/Lotte/Shaders/shaders.manifest`; `procedural_noise.hlsl`
and `procedural_material_eval.hlsl` are shared with `terrain_material.comp.hlsl`, which is
Lotte's anyway. Giving a plugin its own manifest means parameterising `ShaderGen`'s output
name and table symbol ([`graphics/OFFLINE_SHADERS.md`](graphics/OFFLINE_SHADERS.md)).

## 5. Adding a plugin

1. Create `Plugins/<Name>/` with `<Name>Lib.hpp` (`MH_<NAME>_API`), sources, and `CMakeLists.txt`
   defining `Lotte<Name>` (or `Mh<Name>` for non-Lotte middleware) with alias `MhLib::<Name>`.
2. Add an `MHLIB_PLUGIN_<NAME>` option in `cmake/MhOptions.cmake` and `add_subdirectory(<Name>)`
   in `Plugins/CMakeLists.txt`.
3. Write `README.md` following [`DOCUMENTATION.md`](DOCUMENTATION.md) §3 (`\page mod_<name>`,
   Status, build facts, Implemented, TODOs).
4. Add one row in [`modules/index.md`](modules/index.md) (`UnitTests "[docs]"` enforces it).
5. Add the library to `cmake/mhlib-consumer.pri.in` if standalone QMake `Sandbox` consumes it.

## References

- [`ASSET_PIPELINE.md`](ASSET_PIPELINE.md) §3 — tooling first and runtime importers as plugins.
- [`LEVEL_FORMATS.md`](LEVEL_FORMATS.md) — post-mortem across the four clean-room level plugins.
- [`SCRIPTING.md`](SCRIPTING.md) — QuickJS, `Tools/ScriptingGen` and `Plugins/Scripting`.
- [`DOCUMENTATION.md`](DOCUMENTATION.md) §3 and §11 — module-page shape and checks.
- [`PROCEDURAL.md`](PROCEDURAL.md) — design of the procedural-material library.
- [`modules/index.md`](modules/index.md) — all module pages, including the eight plugins.
- `CMakeLists.txt`, `Plugins/CMakeLists.txt`, `Lib/Lotte/CMakeLists.txt` — build order and what Lotte links.
