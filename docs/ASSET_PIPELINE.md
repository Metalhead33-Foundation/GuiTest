# Asset transformation and file formats {#doc_asset_pipeline}

*Canonical formats, offline tooling, and the longer-term Wasm/QuickJS direction*

Status: canonical format & pipeline reference - Records how raw asset inputs become
MhLib's canonical runtime files, why glTF and Assimp runtime loaders are optional plugins,
and which longer-term tooling directions remain open. Revision history lives in git.

## 1. The pipeline in one page

The engine consumes its own versioned formats. External formats are authoring/interchange
inputs converted offline (or optionally through plugins under `Plugins/`):

```text
authoring / third-party inputs
  glTF, Assimp formats, TrueType/OpenType fonts, SVG, MP3/WAV/OGG, PNG/JPG/TGA/DDS/...
                  │
                  ▼
        offline asset tooling
        (AssetConverter, FontPacker, VoiceAnalyser, AssetPacker, ShaderGen)
                  │
                  ├──► .lmesh                          mesh payload (Lib/Lotte/GFX/LteMeshFormat.hpp)
                  ├──► .lss                            surface/material script (Lib/Lotte/Material/LteSurfaceScript.hpp)
                  ├──► .wodf                           font-face payload (Lib/Lotte/Text/LteFontFace.hpp)
                  ├──► .wodi                           vector-graphic payload (Lib/Lotte/VectorGraphic/LteStoredVectorImage.hpp)
                  ├──► .lskel/.lskin/.lmorph/.lanim    skeleton, skin, morph set, clip (§2.3)
                  ├──► .lvis/.lvmap                    viseme track and map (§2.4)
                  ├──► .lmodel                         transform-free model descriptor (§2.3)
                  ├──► .lprobe/.lfog/.lsky             renderer world payloads (§2.3)
                  ├──► .lgui                           binary/text GUI layout (§2)
                  └──► canonical texture payloads      DDS / PNG / KTX2 (§2.2)
                  │
                  ▼
        package / archive / manifest   (the .epak container, ASSET_STREAMING.md §4)
                  │
                  ▼
        Euphemy CPU asset runtime ──► Lotte GPU asset streamer ──► renderer
```

| Stage | Job | What belongs here |
|---|---|---|
| Import | Read a source format into a neutral, typed model | glTF/Assimp conversion, font/SVG parsing, image/audio decode, rig/clip extraction |
| Normalise | Make the result independent of the source dialect | channel/layout choice, material fields, units/conventions, stable ordering, canonical spelling |
| Validate | Reject broken sources before runtime | missing accessors, invalid topology, unresolved paths, counts/limits |
| Emit | Write engine-owned canonical files | binary payloads and textual scripts; compression/encryption stay device layers ([`BINARY_FORMATS.md`](BINARY_FORMATS.md) §5) |
| Package | Group files and dependencies for streaming | `.epak` archives (`ElvVersionedArchive` manifest, Zstd chunks, optional encryption) |

## 2. Canonical formats

Every shipped canonical format and policy rule lives in one registry:

| Format | Extension / Magic | Authoritative owner / header | Status |
|---|---|---|---|
| Mesh payload | `.lmesh` (`LMSH`) | `Lib/Lotte/GFX/LteMeshFormat.hpp` (`Gfx::MeshData`) | **Shipped**; converted both ways by \ref mod_assetconverter |
| Surface/material script | `.lss` (text) | `Lib/Lotte/Material/LteSurfaceScript.hpp` | **Shipped**; canonical writer + `toMaterial()` inverse ([`graphics/MATERIALS.md`](graphics/MATERIALS.md)) |
| Font face | `.wodf` v1–5 | `Lib/Lotte/Text/LteFontFace.hpp` (written by `extern/FontPacker`) | **Shipped**; SDF/MSDF/MSDFA tiles + OpenType shaping tables (§3.1.2) |
| Vector graphic | `.wodi` v1 | `Lib/Lotte/VectorGraphic/LteStoredVectorImage.hpp` (written by `extern/FontPacker`) | **Shipped**; distance-field vector icon container (§3.1.2) |
| Master skeleton | `.lskel` (`LSKL`) | `Lib/Lotte/Asset/LteSkeletonFormat.hpp` (`major = 1, minor = 0`) | **Shipped**; round-tripped by \ref mod_assetconverter (`[record]`) |
| Skin | `.lskin` (`LSKN`) | `Lib/Lotte/Asset/LteSkinFormat.hpp` (`major = 1, minor = 0`) | **Shipped**; ordered master joint names + `f32[12]` inverse binds (`[record]`) |
| Morph set | `.lmorph` (`LMRF`) | `Lib/Lotte/Asset/LteMorphFormat.hpp` (`major = 1, minor = 0`) | **Shipped**; dense per-primitive deltas, per-target range, `morphBaseHash` (`[record]`) |
| Animation clip | `.lanim` (`LANM`) | `Lib/Lotte/Asset/LteClipFormat.hpp` (`major = 1, minor = 0`) | **Shipped**; `Step`/`Linear` tracks, interned target names, notifies (`[record]`) |
| Viseme track | `.lvis` (`LVIS`) | `Lib/Lotte/Asset/LteVisemeFormat.hpp` (`major = 1, minor = 0`) | **Shipped**; written by \ref mod_voiceanalyser, expanded by `expandVisemeTrack` / `AssetConverter expand-visemes` |
| Viseme map | `.lvmap` (text) | `Lib/Lotte/Asset/LteVisemeMap.hpp` | **Shipped**; hand-edited viseme → named morph-target weights |
| Model descriptor | `.lmodel` (`LMDL`) | `Lib/Lotte/Asset/LteModelFormat.hpp` (`major = 1, minor = 0`) | **Shipped**; transform-free LOD/material/rig/clip/viseme bindings |
| Renderer world payloads | `.lprobe` (`LPRB`), `.lfog` (`LFOG`), `.lsky` (`LSKY`) | `Lib/Lotte/GFX/LteWorldDataFormat.hpp` (`major = 1, minor = 0`) | **Shipped**; codecs + GPU upload helpers (`[batch8d]`) |
| GUI layout | `.lgui` (`LGUI` or text) | `Lib/Lotte/Gui/Core/LteGuiLayoutFormat.hpp` (`major = 1, minor = 0`) | **Shipped**; binary & text codecs + `instantiateGuiLayout` (`[gui][batch8]`) |
| Package archive | `.epak` (`EPAK`/`KAPE`) | `Lib/Euphemy/Io/EuphPackageArchive.hpp` (`major = 1`, encrypted `major = 2`) | **Shipped**; Zstd chunks, dedupe, PhysFS archiver, \ref mod_assetpacker ([`ASSET_STREAMING.md`](ASSET_STREAMING.md) §4) |
| Shaders | HLSL/WGSL → SPIR-V | `Tools/ShaderGen` (\ref mod_shadergen) | **Shipped**; embedded in `libLotte`, no runtime compiler |
| Textures | DDS + PNG (KTX2 candidate) | `EuphDDS.hpp`, `EuphPNG.hpp`, `EuphKTX2.hpp` | **Shipped** runtime decode; KTX2 has Basis `ETC1S`/`UASTC` inspection + `BasisTranscoder` seam (§2.2, §3.1.1) |

### 2.1 Format split

Binary payloads hold bulk runtime data; textual files (`.lss`, `.lvmap`, text `.lgui`) stay
editable and diffable. Every new binary format follows [`BINARY_FORMATS.md`](BINARY_FORMATS.md)
(device I/O, explicit big-endian `Elv::Io::DataStream`, four-byte magic, `major`+`minor`
append-only framing via `Asset/LteRecordFormat.hpp`, zero reserved `flags`, no embedded
compression/encryption flags).

### 2.2 Texture policy

Euphemy decodes PNG, JPEG, TGA, DDS, WebP, GIF and KTX 2.0 for runtime compatibility. For
cooked assets:

- **DDS** carries GPU-ready block-compressed surfaces (BC1–BC7 / DX10 headers). Euphemy is
  decode-only; host encoders produce DDS and `DDS::inspect` validates (§3.1.1).
- **PNG** keeps CPU-visible alpha for clickable UI items, masks and colour LUT atlases.
- **KTX2** supports direct/Zstd/ZLIB levels plus Basis Universal (`ETC1S`/`UASTC`) container
  inspection and a pluggable `BasisTranscoder` callback seam (`EuphKTX2.hpp`, `[ktx2][basis]`),
  but ships no built-in Basis transcoder or KTX2 encoder yet.

### 2.3 Rig, morph, clip and model records (settled & shipped)

All record formats below are **frozen at `major = 1, minor = 0`**, share the header/status/limit
framing of `Lib/Lotte/Asset/LteRecordFormat.hpp` (append-only minors per
[`BINARY_FORMATS.md`](BINARY_FORMATS.md) §6), and are converted in both directions by
\ref mod_assetconverter (`RecordConvert.cpp`, `UnitTests '[record]'`). **The headers listed in
§2 are the authoritative wire definitions** — this section records only the settled design
decisions and runtime seams.

**Existing runtime seams reused (no parallel models):**

| Seam | Header | Contract |
|---|---|---|
| Per-vertex skinning | `GFX/LteVertexFormat.hpp`, `GFX/LteForwardPass.hpp`, `GFX/LteShadowMap.hpp`, `GFX/LteOutlinePass.hpp` | `U8x4` joints / `UN8x4` weights (4 influences, ≤ 256 joints per skin). **Shipped:** canonical 8-channel PBR skinned layout (UV0, UV1, cofactor normal & tangent) across forward, morph-skinned, instanced-skinned, shadow and outline shaders |
| Joint palette | `GFX/LteSkinPalette.hpp`, `Scene/LteSceneSkin.hpp` | `jointWorld * inverseBind` as matrix or dual-quaternion, SSBO or `RGBA32F` texture fallback; `SceneSkinNode` also tracks `previousPalette()` for dynamic motion vectors |
| Morph targets | `GFX/LteMorphTarget.hpp`, `GFX/LteMorphUpload.hpp` | Dense per-vertex deltas, per-target `[minWeight, maxWeight]` clamping, GPU upload at `b5`/slot 6; `Plugins/Gltf/LteGltfIO` extracts `extras.targetNames` (fallback `target_<n>`) |
| Playback & pose modifiers | `Scene/LteSceneAnimation.hpp`, `Scene/LteScenePose.hpp` | `Step`/`Linear` tracks for `Translation`, `Rotation`, `Scale`, `Visibility`, `MorphWeights`; `ScenePose` adds bone masks, additive/slerp blending, crossfades, root-motion extraction, 2-bone IK and look-at |
| Notifies & anchors | `Asset/LteAnimationMetadata.hpp` | `AnimationNotify` (normalised time, half-open intervals) and `MeshTag` (`name`, `position`, `forward`, `up`) |

**Settled architectural decisions:**

- **Master skeleton vs. per-mesh skin (`.lskel` vs. `.lskin`):** Following glTF (`skins` +
  `node.skin`), USD (`UsdSkel`) and Unreal (`Skeleton` + `SkeletalMesh`), `.lskel` owns the
  shared topologically ordered joint hierarchy (parents before children), rest TRS (metres,
  right-handed, Y-up) and named anchors (`MeshTag` shape). `.lskin` owns one draw's ordered
  list of **master joint names** (position = `JOINTS_0` index, max 256 with `U8x4`) and
  parallel `f32[12]` affine 3×4 inverse-bind matrices (0 count = all identity). Meshes keep
  only `JOINTS_0`/`WEIGHTS_0`; naming joints lets a master skeleton grow or reorder bones
  without breaking skins. Characters with >256 total bones split meshes into separate skins.
- **Dense per-primitive morphs (`.lmorph`):** One `.lmorph` record per primitive matching
  `Gfx::MorphTargetSet`, storing `name`, `meshName`, `baseVertexCount`, `baseHash`
  (`morphBaseHash`: FNV-1a 32 over big-endian IEEE-754 `f32` base positions), per-target
  `(name, defaultWeight, minWeight, maxWeight, channels bitmask)`, and dense
  `f32[baseVertexCount * 3]` deltas in `position, normal, tangent` order. Hosts keep
  multi-primitive face weights synchronized by target name.
- **Baked linear clips (`.lanim`):** `CubicSpline` tangents are baked to linear keys at
  conversion time; `.lanim` stores `Step`/`Linear` only, `f32` duration/times in seconds,
  interned target names (namespace selected by `path`: joint TRS, morph-set `Weights`, mesh
  `Visibility`), and normalised-time `AnimationNotify` records. Loop, speed, blend trees, IK
  and physics (Bullet behind `Scene::ScenePhysics`) stay outside content records.
- **Transform-free model binding (`.lmodel`):** Pairs optional `.lskel`/`.lskin`/`.lmorph`,
  multi-LOD `.lmesh` chains (`LteLod.hpp`), submesh `.lss` material bindings, default `.lanim`
  clips and optional `.lvis`/`.lvmap` — with **no transform or parent link**, keeping it out of
  scene/world serialization ([`ASSET_STREAMING.md`](ASSET_STREAMING.md) §2).
- **Renderer world payloads (`.lprobe`/`.lfog`/`.lsky`):** `GFX/LteWorldDataFormat.hpp`
  serializes `Material::IrradianceProbeGrid`, `FogVolumeScene` and `SkyShellRecord` plus GPU
  upload helpers; none implies a level or gameplay world schema.

### 2.4 Lip-sync and speech tracks (`.lvis` / `.lvmap`)

Speech animation ships as two lightweight records expanded onto the existing `MorphWeights`
sampler (no new engine sampler or audio payload):

| Stage | Where | Role |
|---|---|---|
| `.lvis` (`LVIS`, v1.0) | `Lib/Lotte/Asset/LteVisemeFormat.hpp` | `VisemeTrack`/`VisemeKey` (audio asset name, duration in seconds, viseme vocabulary, monotonic `(time, visemeIndex, amount)` keys) + `expandVisemeTrack` |
| `.lvmap` (text) | `Lib/Lotte/Asset/LteVisemeMap.hpp` | Hand-edited per-mesh map from viseme name to named morph-target weights (`#` comments, line-numbered `Material::ScriptDiagnostic`) |
| Analyser | \ref mod_voiceanalyser (`Tools/VoiceAnalyser`) | Decodes MP3/WAV/OGG via libsndfile; four 40 ms-grid modes: `spectral` (default, in-tree `Elv::Util::fft1D`), `lpc` (all-pole formants), `amplitude` (RMS bands), and `rhubarb` (external subprocess per §3.2) |
| Expansion | `AssetConverter expand-visemes` or runtime `GltfSceneView::initializeVisemeClips` | Cook-time expansion emits a `.lanim` `Weights` clip; runtime expansion feeds `SceneAnimationManager` directly |

Provenance (transcript, tool version, language) stays outside `.lvis` to preserve payload
determinism ([`BINARY_FORMATS.md`](BINARY_FORMATS.md) §6). Sandbox demonstrates both paths in
`Sandbox/headless/head_doll.json` and `head_lipsync.json`. Remaining tool gaps: forced-alignment
timings and configurable `--chart` formant thresholds per voice.

## 3. Tooling first, runtime plugins second

glTF and Assimp importers live as optional plugins (\ref mod_gltf, \ref mod_assimp;
[`PLUGINS.md`](PLUGINS.md)); `libLotte` links neither. Offline conversion is preferred so a
shipped game consumes canonical files only; runtime plugins remain available for fast
iteration, previews and modding, converging on the same `Gfx::MeshData`,
`Material::MaterialDescription` and `Scene` types.

### 3.1 The conversion tools

Every offline tool follows `ShaderGen`'s pattern: console executable, host tools invoked from
`PATH` with override flags, version line on stdout, non-zero exit on first failure,
deterministic outputs under `build/`.

| Stage | Input → output | Tool / API | Status |
|---|---|---|---|
| Tool skeleton | args/paths → exit code | \ref mod_assetconverter (`to-canonical`, `to-gltf`, `to-assimp`, `expand-visemes`, `--version`) | **Implemented** (manifest mode still TODO) |
| Mesh | glTF/Assimp ↔ `.lmesh` | `Asset::buildMeshes`, `Gfx::writeMesh` / `readMesh` | **Implemented** both ways |
| Material | glTF/Assimp ↔ `.lss` | `writeSurfaceScripts` / `parseSurfaceScripts` ([`graphics/MATERIALS.md`](graphics/MATERIALS.md)) | **Implemented**; reports lossy properties |
| Rig/morph/clip records | glTF/Assimp ↔ `.lskel`/`.lskin`/`.lmorph`/`.lanim` | `RecordConvert.cpp`, `Asset/Lte*Format.hpp` | **Implemented** both ways (`[record]`) |
| Lip-sync / speech | voice audio → `.lvis` → `.lanim` | \ref mod_voiceanalyser + `AssetConverter expand-visemes` | **Implemented** (4 analyser modes) |
| Package | dir/`.zip`/zip64/`.tar`/`.tar.gz`/`.tar.zst` → `.epak` | \ref mod_assetpacker (`PackageArchiveWriter`, optional encryption) | **Implemented** (`[epak]`) |
| Font face | TrueType/OpenType/bitmap → `.wodf` v5 | `extern/FontPacker` (§3.1.2) | **Available** (out-of-tree tool) |
| Vector graphic | SVG → `.wodi` v1 | `extern/FontPacker` (§3.1.2) | **Available** (out-of-tree tool) |
| Texture, CPU alpha | PNG/JPEG/TGA → PNG | `EuphPNG.hpp` | Available now |
| Texture, GPU surface | PNG/TGA → DDS | External encoder + `DDS::inspect` (§3.1.1) | Host-tool path |
| Material attribute check | `.lss` + `.lmesh` → diagnostic | `MaterialFeature`/`TextureSlot` vs `VertexLayout` | Direction |
| Detail-normal bake | height/normal → RNM pair | Converter offline pass | Direction (awaits slot) |

#### 3.1.1 DDS: Euphemy reads, tools write

Euphemy intentionally ships no BCn/ASTC encoder ([`graphics/TEXTURE_COMPRESSION.md`](graphics/TEXTURE_COMPRESSION.md) §5).
External host encoders produce DDS and `DDS::inspect` validates every emitted file:

| Tool | Observed capability | Verdict |
|---|---|---|
| `nvcompress` (NVTT) | `-bc1` to `-bc7`, `-dds10`, `-srgb`, `-normal`, `-nomips` | Preferred shipping path (DX10 headers for BC6H/BC7/sRGB) |
| `magick` (ImageMagick 7) | Legacy `DXT1` DDS only | Quick convenience, not shipping (no BC5/BC6H/BC7/sRGB) |
| `s2tc_compress` | `DXT1`/`DXT3`/`DXT5` from TGA | Portable candidate if an in-process BC1–3 encoder is ever needed |

Invoke via `PATH` with an override flag, never vendor or link the encoder, and validate output
dimensions, format, mips and payload size through `DDS::inspect`.

#### 3.1.2 FontPacker: canonical font and vector tool

`extern/FontPacker` (MIT, built out-of-tree under `build/fontpacker/`, never linked by
`Project.pro`) is the sole canonical producer of `.wodf` v5 (`--infont ... --outbin ...`) and
`.wodi` v1 (`--insvg ... --outvectorbin ...`). Output is deterministic (ascending code points
and table tags). `Lib/Lotte/Text/LteFontFace.hpp` and
`Lib/Lotte/VectorGraphic/LteStoredVectorImage.hpp` are the runtime readers.

### 3.2 Tooling licences: Apache-2.0 engine, any-licence tools

The root `LICENSE` is **Apache-2.0**, covering all shipped engine libraries (`Elvavena`,
`Euphemy`, `Haruka`, `Kaldi` and backends, `Lotte`, `Sepha`) plus `Sandbox`, `UnitTests` and
`ShaderGen`. Every library linked into the runtime must be Apache-2.0 compatible (MIT, BSD,
ISC, zlib, Boost, public domain — **never GPL, AGPL or LGPL**).

Process-separated offline tools may carry any licence and link copyleft libraries such as
FFTW (`GPL-2.0-or-later`), provided they are never linked into or shipped with the runtime:

| Component | Licence | May link GPL? | Boundary |
|---|---|---|---|
| Engine libraries & runtime | Apache-2.0 | **No** | Runtime link line |
| `UnitTests`, `Sandbox`, `ShaderGen` | Apache-2.0 | **No** | Link engine libraries |
| `extern/FontPacker` | MIT | Not needed | Out-of-tree tool emitting `.wodf`/`.wodi` |
| `extern/rhubarb-lip-sync` | MIT (+ permissive deps) | Not needed | Out-of-tree subprocess for `VoiceAnalyser --mode rhubarb` |
| Separate offline tool / analyser | Its own `LICENSE` | **Yes** (e.g. FFTW) | Process boundary via canonical file formats |
| External binaries (`dxc`, `naga`, `nvcompress`, `magick`, `s2tc_compress`) | Their own | N/A | Subprocess only |

## 4. Longer-term ecosystem direction

> **Caveat.** Items below are directional and speculative — not schedules or API promises.

| Item | Direction | Current status |
|---|---|---|
| WasmJIT | First-class WebAssembly runtime integrated into MhLib (`WasmJIT` depends on `Elvavena` and `Euphemy`, **not** `Lotte`) | Integrated in root build and wired into \ref mod_scripting (`Plugins/Scripting/Wasm/`); portability beyond x86-64 Linux remains open |
| Sandbox scripting | QuickJS for TypeScript/ES modules + WasmJIT for sandboxed compiled modules | **Implemented** ([`SCRIPTING.md`](SCRIPTING.md)); direct-QuickJS `JsBindingRuntime`, `Tools/ScriptingGen`, `Binary` module and WasmJIT seams live |
| GUI layout data | Declarative control layouts decoupled from C++ code | `.lgui` binary/text format + `instantiateGuiLayout` **shipped** (`LteGuiLayoutFormat.hpp`) |
| GUI form editor | Visual Qt-based designer inspired by VB6 emitting `.lgui` | Speculative; foundation (`.lgui`, themes, delegates) now exists |
| Managed JS/Wasm delegation | Extend [`gui/DELEGATION.md`](gui/DELEGATION.md) across JS and Wasm | `JsDelegate.hpp`, `WasmDelegate.hpp` and header-only `WasmItemModel.hpp` shipped; higher-level authoring workflows remain speculative |

## 5. Open questions

| Question | Current state |
|---|---|
| When do runtime glTF and Assimp plugins leave the runtime? | Tooling-first is preferred; optional plugins stay valid with no removal schedule |
| Should a scene graph be serialisable? | Deliberately deferred ([`ASSET_STREAMING.md`](ASSET_STREAMING.md) §2) |
| Will Euphemy add an in-process DDS encoder or built-in Basis Universal transcoder? | Not yet; external encoders + `DDS::inspect` cover DDS, and `EuphKTX2` exposes a pluggable `BasisTranscoder` seam |
| How far does a Qt form editor / visual tooling suite go? | Directional only; `.lgui` and `JsDelegate`/`WasmDelegate` provide the underlying seams |

## 6. Deliberately not decided here

- No world format, cell partition, gameplay entity format or save-game schema ([`ASSET_STREAMING.md`](ASSET_STREAMING.md)).
- No core scene-graph serialization format or API.
- No second CPU streaming runtime, GPU upload queue or universal container beside `EuphAssetRuntime`, `GpuAssetStreamer` and `.epak`.
- No runtime parser for raw font files or SVG (FontPacker emits `.wodf`/`.wodi`).
- No GPL/AGPL/LGPL dependency linked into any engine library (§3.2).
- No in-tree BCn/ASTC encoder or KTX2 writer today (§3.1.1).

## 7. References

- [`index.md`](index.md) — documentation root.
- [`ASSET_STREAMING.md`](ASSET_STREAMING.md) — world/asset boundary, scene serialization deferral and `.epak`.
- [`BINARY_FORMATS.md`](BINARY_FORMATS.md) — binary payload framing, endianness, versioning and device rules.
- [`PLUGINS.md`](PLUGINS.md) — optional plugin layout and build wiring.
- [`SCRIPTING.md`](SCRIPTING.md), \ref mod_scripting, \ref mod_scriptinggen and \ref mod_wasmjit — QuickJS + WasmJIT stack (`WasmJIT` depends on `Elvavena`/`Euphemy`).
- [`graphics/MATERIALS.md`](graphics/MATERIALS.md), [`graphics/TEXTURE_COMPRESSION.md`](graphics/TEXTURE_COMPRESSION.md), [`graphics/SHADERS.md`](graphics/SHADERS.md), [`graphics/OFFLINE_SHADERS.md`](graphics/OFFLINE_SHADERS.md) — materials, textures and offline shaders.
- [`gui/DELEGATION.md`](gui/DELEGATION.md) — control/model delegation seam.
- \ref mod_assetconverter, \ref mod_assetpacker, \ref mod_voiceanalyser, \ref mod_shadergen, \ref mod_gltf, \ref mod_assimp — module pages for the tools and importer plugins.
- Authoritative format headers: `Lib/Lotte/GFX/LteMeshFormat.hpp`, `Lib/Lotte/Material/LteSurfaceScript.hpp`, `Lib/Lotte/Asset/LteRecordFormat.hpp`, `LteSkeletonFormat.hpp`, `LteSkinFormat.hpp`, `LteMorphFormat.hpp`, `LteClipFormat.hpp`, `LteVisemeFormat.hpp`, `LteVisemeMap.hpp`, `LteModelFormat.hpp`, `Lib/Lotte/GFX/LteWorldDataFormat.hpp`, `Lib/Lotte/Gui/Core/LteGuiLayoutFormat.hpp`, `Lib/Lotte/Text/LteFontFace.hpp`, `Lib/Lotte/VectorGraphic/LteStoredVectorImage.hpp`, `Lib/Euphemy/Io/EuphPackageArchive.hpp`.
- `LICENSE` — Apache-2.0 engine licence; GNU/Apache licence compatibility: <https://www.gnu.org/licenses/license-list.html#Apache2>, <https://www.apache.org/licenses/LICENSE-2.0>.
- Standards: glTF 2.0 (§3.7.3 Skins), Pixar `UsdSkel`, Unreal `Skeleton`, Blender Armature Modifier.
