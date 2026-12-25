\page mod_assimp Assimp

# Assimp

*The Assimp bridge plugin: the material and mesh translation that used to be in Lotte*

**Status: Implemented.**

`Plugins/Assimp` is one of the first three plugins ([`docs/PLUGINS.md`](../../docs/PLUGINS.md)):
the Assimp bridge that used to be `Lib/Lotte/Asset`. Lotte links no Assimp any more - the
`-lassimp` on `Lotte.pro` is gone - while the converter
([`Tools/AssetConverter`](../../Tools/AssetConverter/README.md)) still converts in both
directions: it links this plugin (and Assimp directly for the export format).

The direction is [`docs/ASSET_PIPELINE.md`](../../docs/ASSET_PIPELINE.md) §3: tooling first,
with the importer kept as an optional plugin for iterations, editor previews and mods that
need to read a third-party file at run time. The plugin converges on Lotte's types
(`Gfx::MeshData`, `Material::MaterialDescription`), not a second model.

## Build and consumption

| Fact | Value |
|---|---|
| qmake target | `LotteAssimp` - `Plugins/Assimp/Assimp.pro`, shared library `libLotteAssimp` |
| Export macro | `MH_ASSIMP_API` (`AssimpLib.hpp`), defined by `MH_ASSIMP_EXPORT` in `Assimp.pro` |
| Links | Lotte (and through it Elvavena, Euphemy), `-lassimp` |
| Consumer hook | `include(Plugins/Assimp/Assimp.pri)` - puts `Plugins/` on the include path so `<Assimp/...>` resolves, adds `-lLotteAssimp`, pulls `Lotte.pri` |
| `Project.pro` subdir | `Assimp`, `.subdir = Plugins/Assimp`, `depends = Lotte` |

## Implemented

| File | What it holds |
|---|---|
| `AssimpLib.hpp` | The export macro (`MH_ASSIMP_API`) |
| `LteAssimpIO.hpp` / `.cpp` | An Assimp `IOSystem`/`IOStream` over Elvavena's `Elv::Io::Device`: Assimp reads through the tree's device abstraction instead of a C file handle |
| `LteAssimpMaterial.hpp` / `.cpp` | The material bridge: every documented `AI_MATKEY_*` property (legacy colours, reflectivity, shininess, blend flags, texture stacks) into `AssimpMaterialData`/`MaterialDescription` |
| `LteAssimpMesh.hpp` / `.cpp` | `aiMesh` to `Gfx::MeshData`: positions/normals/tangents/bitangents/UV sets/colour sets, per-bone weights, material index |

## TODOs and known gaps

- [ ] The tests are in `UnitTests` (`[assimp]`), not in the plugin: a plugin has no test binary
      of its own yet.
- [ ] Tooling-first stays the goal: once the converter covers the formats a game needs, the
      plugin is optional rather than linked by the harnesses (`ASSET_PIPELINE.md` §3).
