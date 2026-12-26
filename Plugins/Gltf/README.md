\page mod_gltf Gltf

# Gltf

*The glTF 2.0 import plugin: the runtime scene loader, out of Lotte and into a plugin*

**Status: Implemented.**

`Plugins/Gltf` is one of the first three plugins ([`docs/PLUGINS.md`](../../docs/PLUGINS.md)):
the glTF 2.0 importer that used to be `Lib/Lotte/Asset`. Lotte links **no** glTF library any
more - not fastgltf, not simdjson, not simdutf - while the runtime behaviour is unchanged:
`Sandbox` links this plugin, so importing a glTF or GLB scene at run time still works. The
converter ([`Tools/AssetConverter`](../../Tools/AssetConverter/README.md)) links it too.

The types are still Lotte's vocabulary: the plugin converges on `Gfx::MeshData`,
`Material::MaterialDescription` and the `Scene` types, which is the contract
[`docs/ASSET_PIPELINE.md`](../../docs/ASSET_PIPELINE.md) §3 names for a runtime importer.

## Build and consumption

| Fact | Value |
|---|---|
| qmake target | `LotteGltf` - `Plugins/Gltf/Gltf.pro`, shared library `libLotteGltf` |
| Export macro | `MH_GLTF_API` (`GltfLib.hpp`), defined by `MH_GLTF_EXPORT` in `Gltf.pro` |
| Links | Lotte (and through it Elvavena, Euphemy), fastgltf (static), simdjson + simdutf (pkg-config) |
| Consumer hook | `include(Plugins/Gltf/Gltf.pri)` - puts `Plugins/` on the include path so `<Gltf/...>` resolves, adds `-lLotteGltf`, pulls `Lotte.pri` |
| `Project.pro` subdir | `Gltf`, `.subdir = Plugins/Gltf`, `depends = Lotte` |

## Implemented

| File | What it holds |
|---|---|
| `GltfLib.hpp` | The export macro (`MH_GLTF_API`) |
| `LteGltfIO.hpp` / `.cpp` | glTF 2.0 import (JSON or GLB) into Lotte's model: materials, samplers, textures, images by reference, geometry metadata, cameras, skins, animation channel metadata, scenes and node children; `GltfAsset` is the result, `importGltf`/`importGltfFile`/`importGltfText` the entry points and `detectGltfVersion` the version probe; glTF 1.0 is detected and rejected by name |
| `LteGltfMesh.hpp` / `.cpp` | The accessor half: `GltfAsset` to `Gfx::MeshData` - attribute semantics to channels, `GltfMeshOptions` per-channel formats, morph targets, skinning streams, per-primitive meshes |

fastgltf is private to `LteGltfIO.cpp`: no fastgltf type appears in a header, so replacing the
parser changes one translation unit. Nothing downstream sees JSON.

## TODOs and known gaps

- [ ] **glTF 1.0 is rejected, not up-converted.** `GltfImportStatus::UnsupportedVersion` names
      it; the up-conversion table is [`docs/graphics/MATERIALS.md`](../../docs/graphics/MATERIALS.md) §6.
- [ ] Skin data is read hard-skin only; the plan for the rest is [`docs/graphics/MATERIALS.md`](../../docs/graphics/MATERIALS.md) §7.
- [ ] No Basis Universal decoding for `KHR_texture_basisu` (detected and rejected when required or without a core PNG/JPEG fallback; `EuphKTX2` now exposes a pluggable transcoder seam) ([`docs/graphics/TEXTURE_COMPRESSION.md`](../../docs/graphics/TEXTURE_COMPRESSION.md)).
- [ ] The tests are in `UnitTests` (`[gltf]`), not in the plugin: a plugin has no test binary of
      its own yet.
