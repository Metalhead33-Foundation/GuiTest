\page mod_assetconverter AssetConverter

# AssetConverter

`AssetConverter` is the **offline asset converter**: glTF 2.0 (`.gltf`/`.glb`) and
Assimp-readable files in, canonical `.lmesh` and `.lss` out, and the same two formats back
to glTF 2.0 or through one of Assimp's export formats. It is the first tool of the asset
pipeline described in [`docs/ASSET_PIPELINE.md`](../../docs/ASSET_PIPELINE.md) §3.1, and
it is a console program in the shape of [`ShaderGen`](../ShaderGen/README.md): a first
failure stops the run with a non-zero exit, every file written and every lossy decision is
printed, and nothing it produces is a source-tree artefact.

**Status: Implemented (meshes, materials and the four records).** Skins, skeletons, morph
targets and animations convert to and from `.lskel`/`.lskin`/`.lmorph`/`.lanim`
([`docs/ASSET_PIPELINE.md`](../../docs/ASSET_PIPELINE.md) §2.3.6); what a direction cannot
carry (a glTF `Visibility` track, an Assimp animation offset, Assimp morph targets on export)
is stated in the report instead of being dropped silently.

## 1. What it owns

| File | Role |
|---|---|
| `AssetConverter.pro` | A console qmake project: `CONFIG += console c++2a link_pkgconfig`, `include(Lib/Lotte/Lotte.pri)`, `PKGCONFIG += nlohmann_json`, `LIBS += -lassimp` |
| `main.cpp` | The command line: `to-canonical`, `to-gltf`, `to-assimp`, `expand-visemes`, `--version` |
| `AssetConvert.hpp` / `.cpp` | The conversion API, the material-script inverse (`surfaceScriptFromMaterial`) and the import direction (glTF and Assimp to `.lmesh`/`.lss`) |
| `GltfWrite.cpp` | The canonical-to-glTF writer: one binary buffer, accessors per attribute, one primitive per submesh, materials with the Khronos extensions the model supports |
| `AssimpExport.cpp` | The canonical-to-Assimp exporter: an `aiScene` built from the `.lmesh` files and the `.lss` table, written by `Assimp::Exporter` |
| `RecordConvert.cpp` | The four records (`.lskel`, `.lskin`, `.lmorph`, `.lanim`): file I/O through the runtime readers, glTF/Assimp extraction and the `expand-visemes` stage |

The library half is deliberately free of `main`, and `UnitTests` compiles the same four
translation units so the `[asset][converter]` checks run the code the tool ships.

## 2. Commands

```text
AssetConverter to-canonical <source> <output-directory>
AssetConverter to-gltf <output.gltf> <mesh.lmesh>... [--materials <file.lss>]
        [--skeleton <f.lskel>] [--skin <f.lskin>]... [--morph <f.lmorph>]... [--clip <f.lanim>]...
AssetConverter to-assimp <output> --format <id> <mesh.lmesh>... [--materials <file.lss>]
        [--skeleton <f.lskel>] [--skin <f.lskin>]... [--clip <f.lanim>]...
AssetConverter expand-visemes <out.lanim> --track <f.lvis> --map <f.lvmap> --morph <f.lmorph> [--name <clip>]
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

- **The four records:** `to-canonical` writes `<stem>.lskel`, `<stem>_skin<i>.lskin`,
  `<stem>_<n>.lmorph` (index-aligned with the `.lmesh` files) and `<stem>_clip<i>.lanim`.
  A glTF `CubicSpline` key is baked to a linear key (tangents dropped), a channel on a node
  outside the skeleton is dropped, and a morph target without `extras.targetNames` gets a
  deterministic `target_<n>` name - each reported.
- **Assimp sources:** bones become the skeleton and the skin, `aiAnimMesh` targets become
  `.lmorph` (absolute positions minus the base), node TRS channels become `.lanim`; morph
  animation channels have no track kind here and are reported.
- **Assimp export:** `aiBone`s, the node tree and node channels only; morph targets and
  weight/visibility tracks are reported as dropped. glTF carries all four.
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

- **Lip-sync:** `expand-visemes` turns a `.lvis` track (from `Tools/VoiceAnalyser`) and a
  `.lvmap` map into an ordinary `.lanim` weights clip against a `.lmorph`; a viseme the map
  does not name contributes zeros and is not an error, and a target name the morph set does
  not have is skipped silently. It is the cook-time route: the Sandbox lip-sync demo expands
  the same track at load time (`GltfSceneView::initializeVisemeClips`) and ships no `.lanim`.
- **A canonical scene binding:** which mesh uses which material, skin and morph record is still
  the host's (glTF's `node.skin`); `to-gltf` binds every skinned mesh to the first skin and
  says so in its report. §2.3.2 leaves that record open.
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
