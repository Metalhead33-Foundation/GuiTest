\page mod_assetconverter AssetConverter

# AssetConverter

`AssetConverter` is the **offline asset converter**: glTF 2.0 (`.gltf`/`.glb`) and
Assimp-readable files in, canonical `.lmesh` and `.lss` out, and the same two formats back
to glTF 2.0 or through one of Assimp's export formats. It is the first tool of the asset
pipeline described in [`docs/ASSET_PIPELINE.md`](../../docs/ASSET_PIPELINE.md) §3.1, and
it is a console program in the shape of [`ShaderGen`](../ShaderGen/README.md): a first
failure stops the run with a non-zero exit, every file written and every lossy decision is
printed, and nothing it produces is a source-tree artefact.

**Status: Implemented (meshes and materials).** Skeletons, animations, morphs and skins are
not converted yet - there is no canonical file for them to land in
([`docs/ASSET_PIPELINE.md`](../../docs/ASSET_PIPELINE.md) §2.3) - and the conversion says
so in its report instead of dropping them silently.

## 1. What it owns

| File | Role |
|---|---|
| `AssetConverter.pro` | A console qmake project: `CONFIG += console c++2a link_pkgconfig`, `include(Lib/Lotte/Lotte.pri)`, `PKGCONFIG += nlohmann_json`, `LIBS += -lassimp` |
| `main.cpp` | The command line: `to-canonical`, `to-gltf`, `to-assimp`, `--version` |
| `AssetConvert.hpp` / `.cpp` | The conversion API, the material-script inverse (`surfaceScriptFromMaterial`) and the import direction (glTF and Assimp to `.lmesh`/`.lss`) |
| `GltfWrite.cpp` | The canonical-to-glTF writer: one binary buffer, accessors per attribute, one primitive per submesh, materials with the Khronos extensions the model supports |
| `AssimpExport.cpp` | The canonical-to-Assimp exporter: an `aiScene` built from the `.lmesh` files and the `.lss` table, written by `Assimp::Exporter` |

The library half is deliberately free of `main`, and `UnitTests` compiles the same three
translation units so the `[asset][converter]` checks run the code the tool ships.

## 2. Commands

```text
AssetConverter to-canonical <source> <output-directory>
AssetConverter to-gltf <output.gltf> <mesh.lmesh>... [--materials <file.lss>]
AssetConverter to-assimp <output> --format <id> <mesh.lmesh>... [--materials <file.lss>]
AssetConverter --version
```

`to-canonical` writes `<stem>.lss` and one `<stem>_<n>.lmesh` per primitive. `to-gltf`
writes `<output>.gltf` plus `<stem>.bin` beside it. `to-assimp` writes whatever format id
the caller names; `obj` is the default and the one the suite exercises.

## 3. The material table is the contract

A `.lmesh` submesh carries a material *index*. The `.lss` written beside it holds the table
in that order: submesh index `i` draws `.lss` surface `i`. glTF's `materials` array and
Assimp's `aiScene::mMaterials` already use that order, so neither direction has to renumber
anything. Into `.lss` the conversion goes through `surfaceScriptFromMaterial`, the inverse
of `Lotte::Material::toMaterial`: it copies every field one for one and writes back the
three `toMaterial` derives (the alpha mode from the alpha state, the cull mode from
`doubleSided`, the unlit switch from `SurfaceFlag::NoLighting`).

Texture bindings are remapped to script-local paths on the way in:

| Source binding | Path written into the `.lss` |
|---|---|
| glTF image with a file `uri` | The URI, verbatim |
| glTF image in a buffer view (embedded) | Extracted to `<stem>_image<n>.<ext>` next to the `.lss` |
| Assimp texture path | The path Assimp reports |
| A URI that names no file | Dropped, with a report line |

## 4. What is lossy, and what is reported

- **Not converted yet:** skeletons, skins, animations, morph targets (`to-canonical` prints
  one line per feature it saw and did not write). `to-gltf` and `to-assimp` print a line when
  a mesh carries the skinning channels.
- **glTF extensions:** the writer emits what `Lotte::Asset::importGltfFile` reads back -
  `KHR_materials_emissive_strength`, `..._unlit`, `..._ior`, `..._specular`, `..._clearcoat`,
  `..._sheen`, `..._transmission`, `..._volume`, `..._iridescence`, `..._anisotropy`,
  `..._dispersion` and the tree's own `KHR_materials_scatter`.
- **No glTF spelling:** a sampler's `maxAnisotropy`, LOD bias and `wrapR`, a UV transform,
  and the `.lss`-only surface slots (detail, macro, height map, legacy stacks). These are
  dropped with a report line; none is invented.
- **Assimp formats:** one `aiMesh` per `.lmesh` (so submeshes sharing a mesh use its first
  material), one `aiMaterial` per surface with the base properties and the base-colour
  texture only.

## 5. Build and licence

The tool links `Lib/Lotte` for the shared model types (`Gfx::MeshData`,
`Material::MaterialDescription`), the glTF importer and the Assimp bridges, and is built by
`Project.pro` (`AssetConverter.subdir = Tools/AssetConverter`, `AssetConverter.depends =
Lotte`). That is the permitted case of the licence policy in
[`docs/ASSET_PIPELINE.md`](../../docs/ASSET_PIPELINE.md) §3.2: a permissively licensed tool
may link the Apache-2.0 engine libraries. The **runtime** importers in
`Lib/Lotte/Asset/` are untouched by this tool - the pipeline is tooling-first, and the
runtime link stays until the plugin seam is ready (§3).

## 6. TODO

- **Skeletons, skins, animations and morph targets**, once the records of
  [`docs/ASSET_PIPELINE.md`](../../docs/ASSET_PIPELINE.md) §2.3 are frozen: the tool then
  converts them in both directions. The drafts of §2.3.6 (`.lskel`, `.lskin`, `.lmorph`,
  `.lanim`) are the shapes to test against; the joint-to-palette playback bridge of §2.3.5
  now exists (`Scene::SceneSkinNode`), so what blocks the stages is the missing frozen record,
  not playback.
- **Texture payloads:** a texture binding is a path today. Converting the image itself
  (PNG to canonical PNG, GPU surfaces to DDS) is the next row of the §3.1 roadmap table.
- **Material attribute requirements:** a material plus a mesh to a diagnostic (`.lss` slot
  use against the mesh's vertex channels) is a separate §3.1 row.
- **A GLB write mode:** `to-gltf` writes `.gltf` + `.bin`; a single-file `.glb` is a
  container wrapper away and is what a host that forbids sidecar files will want.
- **A manifest mode:** one conversion per call today. A manifest with a list of jobs, and
  a `--check` that converts nothing, is how the package row of §3.1 would drive it.

## References

- [`docs/ASSET_PIPELINE.md`](../../docs/ASSET_PIPELINE.md) — the pipeline, the conversion
  roadmap (§3.1) and the tooling licence policy (§3.2).
- [`docs/BINARY_FORMATS.md`](../../docs/BINARY_FORMATS.md) — `.lmesh` and the other byte
  formats.
- [`docs/graphics/MATERIALS.md`](../../docs/graphics/MATERIALS.md) — the material model,
  the `.lss` dialect and the glTF/Assimp field tables.
- [`Lib/Lotte/README.md`](../../Lib/Lotte/README.md) — the glTF importer, the Assimp bridges
  and `writeSurfaceScripts`, which this tool calls.
