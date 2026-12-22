# Asset transformation and file formats {#doc_asset_pipeline}

*Canonical formats, offline tooling, and the longer-term Wasm/QuickJS direction*

Status: direction study (revision 1 — 2026-12-22). This note records how raw asset inputs are
intended to become the engine's canonical runtime files, why the glTF and Assimp loaders are
transitional, and which longer-term tooling ideas are being kept in view. It opens no
implementation by itself. The speculative items in §4 are **to be interpreted in spirit, rather
than latter**; the current contracts stay in the headers and the module pages.

## 1. The pipeline in one page

The engine should consume its own, well-defined formats. External formats are inputs to a
conversion step, not the shape of the runtime.

```text
authoring / third-party inputs
  glTF, Assimp formats, PNG/JPG/TGA/DDS/... sources
                  │
                  ▼
        offline asset tooling
        (convert, validate, pack, report)
                  │
                  ├──► .lmesh      mesh payload (Lotte/GFX/LteMeshFormat)
                  ├──► .lss        surface/material script (Lotte/Material/LteSurfaceScript)
                  ├──► future engine formats for animations, morphs, skeletons, ...
                  └──► canonical texture payloads (DDS / PNG / ...)
                  │
                  ▼
        package / archive / manifest
                  │
                  ▼
        Euphemy CPU asset runtime ──► Lotte GPU asset streamer ──► renderer
```

The tooling half is deliberately outside the engine's runtime contract. A game or a
third-party tool can produce the same files without linking Lotte's renderer, and a runtime
plugin can still accept an external format when that is the useful workflow.

### What the transformation step is for

| Stage | Job | What belongs here |
|---|---|---|
| Import | Read a source format into a neutral, typed model | glTF/Assimp conversion, image decoding, animation/morph/skeleton extraction, diagnostics |
| Normalise | Make the result independent of the source dialect | channel/layout choice, material fields, units/conventions, stable ordering, canonical spelling |
| Validate | Reject a broken source before it reaches runtime | missing accessors, invalid topology, unsupported extensions, unresolved texture paths, limits |
| Emit | Write the engine-facing files | `.lmesh`, `.lss`, canonical textures, future engine payloads; compression and encryption stay device layers |
| Package | Group files and dependencies for runtime streaming | existing `VersionedArchive`/package manifest substrate, not a new world format |

The runtime side then only has to read formats it owns, resolve package dependencies through
the existing asset runtime, and upload the resulting CPU payloads through
`GpuAssetStreamer`. See [`ASSET_STREAMING.md`](ASSET_STREAMING.md) for the separate world-data
boundary and the generic CPU/GPU streaming inventory.

## 2. Canonical formats

| Kind | Current position | Why |
|---|---|---|
| Mesh | **`.lmesh`** is the canonical mesh payload (`Lotte/GFX/LteMeshFormat`) | Its channel list travels with the bytes, so one `Gfx::MeshData` model serves every producer and consumer; compression and encryption are device wrappers rather than format flags |
| Surface/material | **`.lss`** is the canonical surface script (`Lotte/Material/LteSurfaceScript`) | It is the engine's normalised Quake-style surface dialect; `writeSurfaceScripts()` provides the canonical writer and `toMaterial()` feeds the unified material model. The grammar and examples are in [`graphics/MATERIALS.md`](graphics/MATERIALS.md) |
| Animations, morphs, skeletons | **Not frozen yet** | The engine seams exist (`SceneAnimation`, `MorphTargetSet`/`UploadedMorphTargets`, `SkinPalette`), but a file format should follow a concrete tooling path and asset need rather than invent an extension in advance |
| Textures | **DDS + PNG is the current preference; KTX2 remains a candidate** | DDS carries GPU-ready block-compressed surfaces (the DXT1/DXT2/DXT3/DXT4/DXT5/BCn family), while PNG keeps CPU-visible alpha for clickable items, masks and similar data. KTX2 has a broader container and supercompression story, but its Basis Universal path is not complete in Euphemy; see [`graphics/TEXTURE_COMPRESSION.md`](graphics/TEXTURE_COMPRESSION.md) |

### 2.1 Why `.lmesh` and `.lss` are the anchor

They already demonstrate the intended split:

- **Binary payloads** hold geometry and other bulk runtime data.
- **Textual surface scripts** stay editable, diffable and readable for materials.
- Both travel through the existing asset substrate; neither defines a world, a cell or a
  gameplay schema.

Future animation, morph and skeleton files should follow the same rule: one engine-owned
payload per concept, a versioned header, no implicit world semantics, and a byte/device
composition for compression or encryption where that is useful. They do not need to copy the
`.lmesh` layout; they should reuse its discipline.

### 2.2 Texture policy

Euphemy continues to support the input and legacy texture formats through its codecs: PNG,
JPEG, TGA, DDS, WebP, GIF decode and the existing KTX 2.0 container reader. That is a
**runtime compatibility** policy, not a requirement that the canonical cooked asset be one of
those formats.

The current preference is:

- **DDS** for shipping block-compressed surfaces, because the GPU consumes BC/DXT blocks
  directly and the format is widely supported by authoring tools.
- **PNG** where the alpha channel must remain CPU-visible (for example clickable UI items or
  masks), because reading alpha from a GPU-compressed texture would require a decode path that
  already has a lossless source available.
- **KTX2** as a serious alternative when its container features (mip/array/cubemap metadata,
  supercompression, future Basis/UASTC workflows) earn their keep. It is not selected as the
  sole canonical container yet; Euphemy's KTX2 support is a container reader without the Basis
  transcoder, and DDS remains decode-only in Euphemy, so DDS writing is a tooling concern.

## 3. Tooling first, runtime plugins second

The tree currently links glTF and Assimp importers for runtime loading. Those dependencies
are temporary in the intended architecture:

1. **Tooling conversion is the preferred path.** Like the offline shader pipeline described in
   [`graphics/SHADERS.md`](graphics/SHADERS.md) and
   [`graphics/OFFLINE_SHADERS.md`](graphics/OFFLINE_SHADERS.md), conversion should happen before
   the engine binary runs. The runtime then reads `.lmesh`, `.lss` and the future canonical
   payloads rather than parsing third-party formats.
2. **The runtime importers may remain as optional plugins.** This is not mutually exclusive
   with tooling conversion: a plugin can serve quick iteration, editor previews, mod workflows
   or games that need to load a third-party file at runtime. A plugin is still a loader on the
   existing asset substrate, not a second streaming runtime or a second mesh/material model.
3. **The shared model is the contract.** glTF and Assimp currently converge on
   `Gfx::MeshData`, `Material::MaterialDescription` and `Scene` types. A tooling converter and a
   runtime plugin should converge on the same types; the difference is when conversion runs,
   not what the result means.

This is why `Lotte/README.md` records the Assimp decision as revisitable rather than settled:
the path is tooling-first, while the runtime link stays until the tool path and the plugin seam
are ready.


## 4. Longer-term ecosystem direction

> **Caveat.** The items below are directional and explicitly speculative. They are **to be
> interpreted in spirit, rather than latter**; none is an API, a schedule or a promise in this
> revision.

| Item | Intended direction | Current status |
|---|---|---|
| WasmJIT | Integrate WasmJIT into the project; Lotte and Euphemy are already dependencies of WasmJIT, so the relationship is convergence rather than a new runtime stack | Imported as the top-level `WasmJIT/` module (backend-neutral core, GNU LibJIT/SLJIT/AsmJit backends, managed tools and test harness); it is not yet wired into the Sandbox runtime |
| Sandbox scripting | Use QuickJS as the Sandbox JavaScript runtime, with WasmJIT as the longer-term WebAssembly host | The former SpiderMonkey embedding has been replaced by QuickJS; the current TypeScript/native-ES-module sandbox is documented in [`SCRIPTING.md`](SCRIPTING.md) and `Sandbox/README.md`. WasmJIT is present as a module, and a Wasm/WasmJIT host swap is still future work |
| Asset tooling | Build the conversion tooling described in §3; it is the preferred home for glTF/Assimp and similar source formats | Direction only; no new tooling binary in this tree |
| GUI editor | A Qt-based layout editor in the spirit of Visual Basic 6's form designer: arrange controls, place elements and compose new controls without writing every layout by hand | Speculative; the existing theme/layout/control model is the foundation |
| GUI scene/control data | A non-programmatic representation (JSON, XML or another suitable format) for where controls are placed and how they are composed, coupled to program code | Not designed; `docs/gui/DELEGATION.md` and the theme/CSS machinery are the current seams |
| WebAssembly/JavaScript as the managed layer | Extend `docs/gui/DELEGATION.md` toward JavaScript and WebAssembly; WebAssembly and/or JavaScript could become the canonical "managed assembly" equivalent for Lotte, possibly via a Binaryen-backed WebAssembly target inspired by classical Visual Basic | Very speculative; the bounded version is first to document the delegation bridge for JS and Wasm and to find an editable control-data format |

The last row is where the idea gets ahead of itself: XML-like layout data plus JavaScript,
CSS and WebAssembly starts to resemble a browser engine. Keep that comparison as a caution,
not a product requirement. The bounded next step is to document how the existing delegation
seam maps to JS and WebAssembly and to design a small, game-maker-friendly control-data format
that can be edited without forcing the C++ widget model to change.

The GUI editor direction depends on the scripting change: a form designer is useful once the
editor can emit a stable data file and preview it with a JS/Wasm control implementation. Until
then, the existing `Theme`/`Widget`/`Delegate` seams remain the contract. See
[`gui/DELEGATION.md`](gui/DELEGATION.md) for the current bridge and its stated
Wasm-compatible shape.


## 5. File formats are the common thread

The asset pipeline, the scripting direction and the scene boundary all meet in file formats.
The tree already has a clear split between binary payloads, textual authoring/surface data and
the offline build artefacts:

| Format family | Examples in or around this tree | Owner / disposition |
|---|---|---|
| Engine mesh payload | `.lmesh` | Lotte `Gfx/LteMeshFormat`; binary, versioned, channel-described |
| Engine surface/material | `.lss` | Lotte `Material/LteSurfaceScript`; textual, canonical writer |
| Shaders | HLSL/WGSL sources → SPIR-V modules | `ShaderGen` offline toolchain; embedded in `libLotte.so`; no runtime compiler |
| Textures | PNG, JPEG, TGA, DDS, WebP, GIF decode, KTX2 container | Euphemy codecs and runtime compatibility; canonical cooked preference DDS + PNG, KTX2 candidate |
| Future engine payloads | Animations, morphs, skeletons and other engine concepts | Model seams exist; file formats deliberately not frozen yet |
| Scripting and UI data | TypeScript/JavaScript, JSON/XML/theme data, future Wasm | Sandbox/`Lotte::Gui` direction; no new schema in this note |
| World/scene data | Game-owned world data, renderer runtime payloads, scene graph | No core `WorldData` format; scene graph serialization deliberately deferred in [`ASSET_STREAMING.md`](ASSET_STREAMING.md) |

The arc words are **File Formats**: each new format needs an owner, a version, a conversion
path and a concrete consumer. There is no single universal container for all of them. The
existing archive/package and device-composition layers are the common substrate; a new format
should add a payload definition, not a second runtime.

## 6. Open questions

| Question | Current state |
|---|---|
| What are the canonical file formats for animations, morphs and skeletons? | Not named or frozen; wait for a concrete tooling path and asset need, then define them on the existing engine seams |
| DDS + PNG or KTX2 as the canonical texture pair? | DDS + PNG preferred for now; KTX2 is a candidate, with Euphemy's KTX2 container reader already present and its Basis transcoder still absent |
| When do glTF and Assimp leave the runtime, and do plugins keep them? | Tooling-first path is preferred; runtime plugins remain a valid optional seam; no removal schedule is frozen |
| Should a scene graph be serialisable? | Deliberately deferred; see `ASSET_STREAMING.md` and the scene-graph boundary there |
| How far does `DELEGATION.md` extend to JavaScript/Wasm, and what control-data format accompanies a Qt editor? | Documented as a direction only; the bounded version is the JS/Wasm delegation mapping plus an editable control-data format, while the VB-like Wasm target remains speculative |
| Where does tooling live relative to the engine? | Outside the runtime libraries; it should emit the canonical files and reuse engine data definitions/validators without becoming a runtime dependency |


## 7. Deliberately not decided here

- No new file extensions or serialized schemas for animations, morphs, skeletons or scenes.
- No replacement of Euphemy's image codecs; PNG/JPEG/TGA/DDS/WebP/GIF/KTX2 compatibility stays.
- No Sandbox Wasm/WasmJIT host integration, no Qt editor implementation in this note, and no
  change to the now-current QuickJS embedding; the `WasmJIT/` module itself is imported
  separately.
- No world format, cell partition, gameplay entity or save-game format; those remain game-owned
  per [`ASSET_STREAMING.md`](ASSET_STREAMING.md).
- No new streaming runtime, GPU upload queue or universal asset container beside the existing
  `EuphAssetRuntime`, `GpuAssetStreamer` and archive/package layers.

## 8. References

- [`index.md`](index.md) — the documentation root this note belongs to.
- [`ASSET_STREAMING.md`](ASSET_STREAMING.md) — the world/asset boundary, the scene-graph
  serialization deferral, and the existing streaming inventory.
- [`../WasmJIT/README.md`](../WasmJIT/README.md) — the imported WebAssembly runtime/JIT
  module and its own note tree.
- [`graphics/MATERIALS.md`](graphics/MATERIALS.md) — the unified material/mesh pipeline,
  `.lmesh`, `.lss` grammar and examples.
- [`graphics/TEXTURE_COMPRESSION.md`](graphics/TEXTURE_COMPRESSION.md) — DDS/KTX2 containers,
  BCn/DXT formats and the per-backend coverage table.
- [`graphics/SHADERS.md`](graphics/SHADERS.md),
  [`graphics/OFFLINE_SHADERS.md`](graphics/OFFLINE_SHADERS.md) — the offline-compilation
  precedent for tooling-first transformation.
- [`SCRIPTING.md`](SCRIPTING.md) — the current Sandbox TypeScript/native-ES-module runtime and its
  QuickJS embedding.
- [`gui/DELEGATION.md`](gui/DELEGATION.md) — the control/model delegation seam and its
  Wasm/QuickJS direction.
- `Lotte/GFX/LteMeshFormat.hpp`, `Lotte/Material/LteSurfaceScript.hpp` — the existing canonical
  mesh and surface-script model.
- `Euphemy/Media/Image/EuphDDS.hpp`, `EuphKTX2.hpp`, `EuphPNG.hpp` — the texture containers and
  codecs the canonical texture choices must fit.

