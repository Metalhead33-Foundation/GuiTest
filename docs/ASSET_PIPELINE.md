# Asset transformation and file formats {#doc_asset_pipeline}

*Canonical formats, offline tooling, and the longer-term Wasm/QuickJS direction*

Status: direction study (revision 25 — 2026-12-24). This note records how raw asset inputs are
intended to become the engine's canonical runtime files, why the glTF and Assimp loaders are
transitional, and which longer-term tooling ideas are being kept in view. The locked canonical
pairs are **`.wodf`** (font faces, written from font files) and **`.wodi`** (standalone vector
graphics, written from SVG) through **FontPacker** (§2, §3.1.2), and the shipped mesh/material
pair `.lmesh`/`.lss` through `Tools/AssetConverter` (\ref mod_assetconverter, §3.1).

Revision 25 completes `.epak`: optional ChaCha20-Poly1305 encryption as major 2 (per chunk and the
TOC, the manifest left clear, key from `setPackageArchiveKeyProvider` or `AssetPacker
--password`/`--key`), chunk sharing for identical files, zip64 and `.tar.gz`/`.tar.zst` inputs in
`Tools/AssetPacker`, and the `[epak]` tests that pin each of them plus the byte order. The shape
table of [`ASSET_STREAMING.md`](ASSET_STREAMING.md) §4 carries the rules.

Revision 24 lands revision 22's container. `.epak` is implemented: `Lib/Euphemy/Io/EuphPackageArchive.hpp/.cpp`
(`PackageArchiveWriter`/`Reader`, `PackageArchiveEntryDevice`, the chunk table, the embedded
manifest), `EuphPackageArchivePhysFs.hpp/.cpp` (`registerPackageArchiveArchiver()`, read-only,
one duplicated `PHYSFS_Io` per handle), and `Tools/AssetPacker` (
ef mod_assetpacker) - a
directory, `.zip` or `.tar` in, one container out, defaulting to the maximum Zstd level, with
`--verify`. `UnitTests '[epak]'` covers the round trip, the raw-chunk fallback, determinism, the
entry device, the refusal statuses and a PhysicsFS mount; a directory, its tar and its zip pack
to byte-identical containers.

Revision 23 makes the viseme expansion a **runtime** step, as §2.4 anticipated with "at cook or
first use". The Sandbox's MetaHuman Lip-Sync Demo no longer loads a baked `.lanim`: its scene
declares the `.lvis` track and the two `.lvmap` maps, and `GltfSceneView::initializeVisemeClips`
reads them beside the document, calls `expandVisemeTrack` against each mesh's own
`MorphTargetSet` and hands the `MorphWeights` keys to `SceneAnimationManager` - the same
playback the glTF channel branch uses, no new engine type. A capped capture of the demo before
and after the switch is pixel-identical, so the baked and the runtime expansion agree exactly.
`AssetConverter expand-visemes` stays as the cook-time route for a pipeline that wants a
`.lanim` instead; a game with a hundred thousand voiced lines ships one `.lvis` and one map per
rig rather than one clip per line per rig.

Revision 22 names the container the pipeline's last stage ships in. **`.epak`** is a read-only
archive: a header, Zstd chunks of 64 KiB uncompressed bytes (or stored raw), a chunk-length
table, an embedded `ElvVersionedArchive` manifest - package name, version, dependencies,
unchanged - a compressed TOC with a UTF-8 path pool and a 52-byte footer. A `PHYSFS_Archiver`
mounts it, so a mod is one file, and its manifest is readable without touching the data. The
shape is [`ASSET_STREAMING.md`](ASSET_STREAMING.md) §4, landed in revision 24. Two things it
settles for this note: a canonical payload stays codec-agnostic inside it (the container is the
one place a codec may be named), and a voice line's `.lvis` track plus its `.lvmap` map ship
**once** rather than as one `.lanim` per face rig - whether that expansion runs in the packer or
at first use stays the open point §2.4 already states.

Revision 21 gives the punch back: revision 20's smoothing turned out too muted (a quiet-phrase
mumble). The cue amount now uses `0.55 + 0.45 * sqrt(level)` instead of `0.35 + 0.65 * level`,
so ordinary speech sits near full strength and only trailing syllables dip, and the weight
shoulder changed from a symmetric `[0.25, 0.5, 0.25]` blur to `[0.15, 0.70, 0.15]` applied only
where it *raises* a key: a local maximum keeps its own height (a one-key vowel is no longer
halved) and a lip closure is reached by 15 % of its neighbours instead of 25 %. Rebuilt Dorn
clips (measured on the baked weights): `jawOpen` max 0.738, mean 0.189 (was 0.700 / 0.151) and
812 keys above 0.2 (was 691); the per-key step is mean 0.048 / p95 0.24 / max 0.62 - peaks
reach full height again, which is the point.

Revision 20 smooths the Rhubarb path, which read as held 2D poses that cut from shape to shape.
Three things: **the cue amount now follows the voice** - `analyseRhubarbCues` takes the audio
and scales each key's amount by the same attack/release-smoothed voice-band level the formant
paths use (`0.35 + 0.65 * level`, 0 for `X`), instead of a flat 1 for the whole cue;
**`expandVisemeTrack` blurs the weights** across three keys (`[0.25, 0.5, 0.25]`, zero outside
the clip) so a shape reaches a quarter into the key before and after it rather than cutting in
and out in one 40 ms hop - that applies to every track, spectral and LPC included; and the
male head's Rhubarb **`B` binding is relaxed** (`jawOpen 0.14`, `mouthStretch* 0.06` instead of
0.15) because rhubarb puts most consonants there. `--dialog <txt>` passes the line's words to
rhubarb as `-d` for a sharper PocketSphinx alignment. The rebuilt Dorn clips: `jawOpen` max
0.70, mean 0.15, no key at exactly 1.0, per-key step mean 0.037 / p95 0.13 / max 0.29 (it was a
0.75 cut).

Revision 19 puts the Rhubarb clips into the demo itself. The MetaHuman Lip-Sync Demo's two
`Weights` clips are now `dorn_line_rhubarb.lvis` (analysed from the scene's mp3 with `--mode
rhubarb --name dorn_line`) expanded through `head_rhubarb.lvmap` and `teeth_rhubarb.lvmap`:
`A 183 B 1016 C 382 D 79 E 257 F 190 G 46 H 74 X 244` over 2471 keys, head weights `jawOpen`
0.75 on the `D`/`C`/`B` keys, `mouthShrugLower` 0.35 on the 183 `A` keys, `mouthPucker` 0.6 on
`F`, `mouthFunnel` 0.5 on `E`/`F`. The six-viseme track and maps stay beside them; either pair
expands into the same clip names. One pipeline fix came with it: rhubarb is **non-deterministic
when it runs one worker per core** (two runs on the same line differed), and a `.lvis` is a
canonical file, so `runRhubarb` now passes `--threads 1` - 105 s for the 99 s line instead of
32 s, for a byte-identical record.

Revision 18 vendors Rhubarb Lip Sync: `extern/rhubarb-lip-sync` is a git submodule (MIT, like
`extern/FontPacker`; its PocketSphinx, sphinxbase and flite come bundled in its own tree, so no
system speech library is needed), built out-of-tree into `build/rhubarb` with
`cmake -S extern/rhubarb-lip-sync/rhubarb -B build/rhubarb && make -C build/rhubarb rhubarb` -
about a minute, Boost headers and CMake 3.24+ only - and passed to the analyser with
`--rhubarb build/rhubarb/rhubarb`. Rhubarb 1.14.0 built and ran here: the Dorn line came out
as `A 190 B 969 C 419 D 89 E 238 F 201 G 46 H 77 X 242` over 2471 keys, and both clips
expanded through the new `head_rhubarb.lvmap`/`teeth_rhubarb.lvmap` (2471 keys, 51 weights).
Section 3.2's table now carries the row the policy already allowed: a permissive tool, a
subprocess, never linked into an engine library.

Revision 17 does the two analyser steps it listed. **LPC formants** (`--mode lpc`): the signal is
resampled to twice the formant ceiling (10 kHz at the default 5000 Hz), pre-emphasised at
+6 dB/oct from 50 Hz, a Gaussian 25 ms frame is autocorrelated and solved with Levinson-Durbin
at order `2 x 7`, and `F1`/`F2` are the first two local maxima of `1 / abs(A)^2` - the same key
grid, gate, vowel chart and hysteresis as the spectral path, a different reading: on the Dorn
line `F1` comes out around 480 Hz where the spectral picker reads 670 Hz (the picker is biased
up), so the same chart puts more keys in `O` and fewer in `AA`. A frame with no local maximum in
250..1000 Hz has no `F1` to read and keeps the held vowel. **Rhubarb Lip Sync** (`--mode
rhubarb`): called from `PATH` as `rhubarb -q -f json -o <temp.json> <temp.wav>` (a 16-bit mono
WAVE `writeWav` writes for it from whatever libsndfile decoded; `--rhubarb-json` reads an export
without running the tool), its `mouthCues` resampled onto the 40 ms grid, vocabulary `A`..`H` and
`X`. Rhubarb is not linked into any engine library (§3.2); the tool's only new
dependency is `nlohmann_json` for the export - revision 18 vendors Rhubarb as a submodule.

Revision 16 writes the follow-on work into the tree rather than only into the working notes:
this section records what the two head demos leave unused (the eye shapes and head motion, and
that they need no new machinery), the analyser page lists its two remaining polish steps -
LPC formant extraction and Rhubarb Lip Sync as an external tool under §3.2 - and the modules
index marks `Tools/VoiceAnalyser` implemented on both paths.

Revision 15 fixes the second half of the Assimp orientation fix. Baking a node's world transform
into the mesh's vertices left the **morph target deltas** in the source's frame, so on the Z-up
MetaHuman FBX `jawOpen` pulled the chin backwards (`-Z`) instead of down (`-Y`) - the mouth
receded at every vowel while the upper lip only pushed forward. The deltas now take the same
rotation (`transformMorphTarget`), verified on the baked file (`jawOpen` moves the lower lip
-3.4 units in Y, `mouthUpperUpRight` +1.0, `eyeBlinkRight` -0.75). Two facts the rebuilt asset
also showed: this FBX's `mouthClose` target is a duplicate of `jawOpen` (on the teeth mesh the
two delta sets are identical), so the male head's `.lvmap`s no longer bind it - the closed
viseme raises the lower lip through `mouthShrugLower`/`mouthRollLower` - and `mouthLowerDown*`
and `mouthPress*` move under a unit, so the upper lip opens through `mouthUpperUp*`.

Revision 14 fixes the vowel chart the demos exposed. `F1` leads the chart (`F1 >= 580 Hz` is
`AA`, then the mid and low bands pick `E` or `O` by `F2`) because it is the jaw: testing `F2`
first read a baritone's open vowels as `E` - a wide, tight-lipped pull instead of a dropped jaw.
The clip's long-term average has a floor (2 % of its mean) and the log of the frame/average
ratio is smoothed over 75 Hz before the peaks are read, so a noise spike where the voice has
little energy cannot win the peak search; a vowel replaces the held one only after two
consecutive frames, and a lip closure keeps the held vowel for five frames so a syllable's
onset cannot latch a transitional reading. The male head's `.lvmap`s give `AA` a full `jawOpen`
and `E` no smile.

Revision 13 adds the **spectral path** to `Tools/VoiceAnalyser` (now the default): per-key FFT,
the power spectrum smoothed over 150 Hz, each frame's envelope divided by the clip's long-term
average so the voice's fixed tilt drops out, then `F1`/`F2` peak picking against a vowel chart -
six visemes (`sil`, `M`, `AA`, `E`, `O`, `U`) and the level measured in the voice band
(350..5000 Hz), so a bass-heavy music bed under a pause stays closed. The male head's `.lvmap`s
gained the three new visemes. Revision 12 puts two speaking heads in the Sandbox
(\ref mod_sandbox): **Doll Head Demo** (the female document with its own 17.5 s weights clip)
and **MetaHuman Lip-Sync Demo** (the male head whose mouth the `.lanim` clips `expand-visemes`
wrote, with the Dorn voice line playing beside it); the converted assets live under
`/home/legacy/blenda/converted` and the Sandbox mounts `/home/legacy/voices/SavedVoices` at
`/voices`. It also fixed the two things the demos showed: an Assimp mesh now has its node's
world transform baked in (a Z-up MetaHuman FBX arrived lying down), and a demo can ask for
non-looping clips (`SceneDescription::loopAnimations`) so a voice line's lip-sync plays once.

Revision 11 implemented the lip-sync pair and tested it on real heads and voice lines: `.lvis`
is frozen at `major = 1` and written by `Tools/VoiceAnalyser` (the amplitude path, libsndfile
decode through `Euph::Media::Audio::SoundFile`), `.lvmap` is parsed and written by
`Asset/LteVisemeMap.hpp`, `expandVisemeTrack` turns track + map into a `Weights` clip and
`AssetConverter expand-visemes` writes it as `.lanim`. Three things the real assets found: the
record payload ceiling had to rise to 512 MiB (a 96k-vertex, 52-target head record is 117 MB),
Assimp shape-key names arrive as `<key>.<object>` and are normalised to `<key>` (and an Assimp
anim mesh carries no rest-pose weight, so targets are exported at 0), and `SoundFile`'s
virtual-IO seek tested `Device::seek` the wrong way round, which made every MP3 fail to decode.
Revision 10 drafted the lip-sync pair in code: `Asset/LteVisemeFormat.hpp` and
`Asset/LteVisemeMap.hpp` hold the `.lvis`/`.lvmap` record types, their magics and the expansion
seam `expandVisemeTrack`.

Revision 9 recorded that all four records are frozen **and written**:
`Asset/LteSkeletonFormat.hpp`, `Asset/LteSkinFormat.hpp`, `Asset/LteMorphFormat.hpp` and
`Asset/LteClipFormat.hpp` carry the readers and writers, `Tools/AssetConverter` converts them in
both directions (glTF and Assimp), and the `.lmorph` questions of revision 8 are answered -
dense, per primitive, a per-target weight range and an FNV-1a base hash. Revision 8 recorded the
freeze state of §2.3.5: `.lskel`, `.lskin` and `.lanim` are frozen at `major = 1` (append-only
minors) and `.lmorph` waited on two layout choices and the weight-range clamp. Revision 7
recorded the palette's last two pieces - the `RGBA32F` texture-fallback vertex modules and the
dual-quaternion payload - beside the joint-to-palette bridge `Scene::SceneSkinNode`
(`Lib/Lotte/Scene/LteSceneSkin.hpp`) that lets a rigged glTF model animate in the Sandbox.

§2.3.1 and §2.3.5 read differently for it, while §2.3.6's names, magics and layouts stay drafts
- no extension here is read by code. Three independent reviews of the §2.3 and §2.4 studies are
compared in §2.3.6; §2.4's provenance row follows [`BINARY_FORMATS.md`](BINARY_FORMATS.md) §6.
It opens no implementation by itself: the current contracts stay in the headers and the module
pages, and the speculative items in §4 are **to be interpreted in spirit, rather than letter**.

## 1. The pipeline in one page

The engine should consume its own, well-defined formats. External formats are inputs to a
conversion step, not the shape of the runtime.

```text
authoring / third-party inputs
  glTF, Assimp formats, TrueType/OpenType fonts, SVG, PNG/JPG/TGA/DDS/... sources
                  │
                  ▼
        offline asset tooling
        (convert, validate, pack, report; FontPacker for fonts/SVG)
                  │
                  ├──► .lmesh      mesh payload (Lib/Lotte/GFX/LteMeshFormat)
                  ├──► .lss        surface/material script (Lib/Lotte/Material/LteSurfaceScript)
                  ├──► .wodf       font-face payload (Lib/Lotte/Text/LteFontFace)
                  ├──► .wodi       vector-graphic payload (Lib/Lotte/VectorGraphic/LteStoredVectorImage)
                  ├──► draft engine formats for animations, morphs, skeletons (§2.3.6)
                  └──► canonical texture payloads (DDS / PNG / ...)
                  │
                  ▼
        package / archive / manifest   (the .epak container, ASSET_STREAMING.md §4)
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
| Import | Read a source format into a neutral, typed model | glTF/Assimp conversion, font parsing and SVG parsing, image decoding, animation/morph/skeleton extraction, diagnostics |
| Normalise | Make the result independent of the source dialect | channel/layout choice, material fields, units/conventions, stable ordering, canonical spelling |
| Validate | Reject a broken source before it reaches runtime | missing accessors, invalid topology, unsupported extensions, unresolved texture paths, limits |
| Emit | Write the engine-facing files | `.lmesh`, `.lss`, `.wodf`, `.wodi`, canonical textures, future engine payloads; compression and encryption stay device layers |
| Package | Group files and dependencies for runtime streaming | existing `VersionedArchive`/package manifest substrate, not a new world format |

The runtime side then only has to read formats it owns, resolve package dependencies through
the existing asset runtime, and upload the resulting CPU payloads through
`GpuAssetStreamer`. See [`ASSET_STREAMING.md`](ASSET_STREAMING.md) for the separate world-data
boundary and the generic CPU/GPU streaming inventory.

## 2. Canonical formats

| Kind | Current position | Why |
|---|---|---|
| Mesh | **`.lmesh`** is the canonical mesh payload (`Lib/Lotte/GFX/LteMeshFormat`) | Its channel list travels with the bytes, so one `Gfx::MeshData` model serves every producer and consumer; compression and encryption are device wrappers rather than format flags |
| Surface/material | **`.lss`** is the canonical surface script (`Lib/Lotte/Material/LteSurfaceScript`) | It is the engine's normalised Quake-style surface dialect; `writeSurfaceScripts()` provides the canonical writer and `toMaterial()` feeds the unified material model. The grammar and examples are in [`graphics/MATERIALS.md`](graphics/MATERIALS.md) |
| Font face | **`.wodf`** is the canonical font-face container (`Lib/Lotte/Text/LteFontFace`, written by `extern/FontPacker`) | The canonical input is a font file (TrueType/OpenType and other FreeType-readable formats, bitmap fonts through the raster path). FontPacker writes version 5 with SDF/MSDF/MSDFA tiles, layout metrics, kerning, the raw OpenType shaping tables and the glyph-index mappings; Lotte reads the same container back for layout, shaping and atlases, so no runtime path parses a font file directly |
| Vector graphic | **`.wodi`** is the canonical standalone vector-graphic container (`Lib/Lotte/VectorGraphic/LteStoredVectorImage`, written by `extern/FontPacker`) | The canonical input is SVG. FontPacker writes version 1: one encoded distance-field graphic plus its optional mip chain and the source/logical rectangle; the icon pipeline and `Procedural::iconSdfFromStoredVectorImage` read it back, so no runtime path parses SVG directly |
| Animations, morphs, skeletons | **Drafts only: field lists in §2.3.2, three reviews' names and layouts in §2.3.6** (`.lskel` `LSKL`, `.lskin` `LSKN`, `.lmorph` `LMRF`, `.lanim` `LANM`) | The engine seams exist (`SceneAnimation`, `MorphTargetSet`/`UploadedMorphTargets`, `SkinPalette`), but the joint-to-palette playback bridge does not, and no code reads a draft suffix. A format is frozen only when a concrete tooling path and asset need back it (§2.3.5) |
| Lip-sync / speech tracks | **Drafts only: records studied in §2.4, draft pair `.lvis` (binary) and `.lvmap` (text) in §2.3.6; the record types and entry points are in the tree as drafts (`Asset/LteVisemeFormat.hpp`, `Asset/LteVisemeMap.hpp`) and report `RecordStatus::NotImplemented`** | The result of analysing a voice clip is a timed viseme track plus a viseme map per face rig; the analyser is a tool and the runtime form is the existing `MorphWeights` track, so no engine type or sampler is new. Freeze waits for the first voice line |
| Renderer payloads (probe grid, fog, sky) | **No engine codec; `IrradianceProbeGrid` is the first candidate** (`.lprobe` is a proposed name only) | [`ASSET_STREAMING.md`](ASSET_STREAMING.md) §7 names the probe grid as the first renderer payload worth a versioned codec; fog, sky, portal and occluder payloads follow only when a game ships them |
| Textures | **DDS + PNG is the current preference; KTX2 remains a candidate** | DDS carries GPU-ready block-compressed surfaces (the DXT1/DXT2/DXT3/DXT4/DXT5/BCn family), while PNG keeps CPU-visible alpha for clickable items, masks and similar data. KTX2 has a broader container and supercompression story, but its Basis Universal path is not complete in Euphemy; see [`graphics/TEXTURE_COMPRESSION.md`](graphics/TEXTURE_COMPRESSION.md) and §3.1 for the encoder findings |

### 2.1 Why `.lmesh`, `.lss`, `.wodf` and `.wodi` are the anchor

They already demonstrate the intended split:

- **Binary payloads** hold geometry, fonts, vector graphics and other bulk runtime data.
- **Textual surface scripts** stay editable, diffable and readable for materials.
- Both travel through the existing asset substrate; neither defines a world, a cell or a
  gameplay schema.

Fonts and vector graphics follow the same discipline: `.wodf` (font faces) and `.wodi`
(standalone vector graphics) are the **only** canonical containers for those concepts. They
are written by FontPacker and read by Lotte; a font file or an SVG is an authoring input to
the tool, not a runtime format.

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

### 2.3 Animations, morphs and skeletons: what the file must carry

The open question is not "which extension" — it is what a canonical record for a skeleton, a
morph set and an animation clip must contain, and whether that content is stable enough to
freeze. This section answers at the level of **records and fields**; the byte-level rules are in
[`BINARY_FORMATS.md`](BINARY_FORMATS.md), to be applied when the field list below is backed by a
working playback path. §2.3.6 records the names, magics and draft layouts three reviews proposed
for these records — drafts to test against; §2.3.5's freeze state holds three of them at
`major = 1` and leaves `.lmorph` waiting on two layout choices.

#### 2.3.1 What the engine already has

The seams are real and tested; the inventory is the reuse check `REUSE.md` requires before a
file format is added. What the right-hand column names is not "missing from the engine" — it is
what a file would have to carry, and which of those pieces do not exist yet to derive it from.

| Seam | Header | What it holds | What is still missing |
|---|---|---|---|
| Skin and skeleton import | `Asset/LteGltfIO.hpp` (`GltfSkin`: name, joint node indices in palette order, skeleton root, inverse-bind accessor), `GltfNode` hierarchy, `GltfNode::skin` | Joint order, root, bind matrices; joint names exist as `GltfNode::name` | Nothing ties a name to a joint index in a record a tool can write; anchors are mesh-local (`MeshTag`), not joint-bound |
| Per-vertex skinning | `GFX/LteVertexFormat.hpp` (`Joints0..`, `Weights0..`), `Asset/LteGltfMesh.hpp` (`U8x4` joints, `UN8x4` weights, four influences, normalised at import), `Shaders/lambert_skinned.vert.hlsl`, `Shaders/shadow_skinned.vert.hlsl` | Hard skinning, four influences, one `u8` joint index per influence | A skin with more than 256 joints needs a wider channel and a pipeline variant; soft skinning is refused on purpose |
| Joint palette | `GFX/LteSkinPalette.hpp` (`SkinPalette`, `UploadedSkinPalette`, `UploadedSkinPaletteTexture`, `DualQuaternion`) | `jointWorld * inverseBind` per joint as a matrix or a dual quaternion; an SSBO; an `RGBA32F` fallback image (four texels a matrix, two a dual quaternion) | Both payload forms and both bindings exist and have their vertex modules (`lambert_skinned[_dq][_tex].vert`, `shadow_skinned[_dq][_tex].vert`); the dual-quaternion path is the opt-in form, the SSBO the default binding for both |
| Morph | `GFX/LteMorphTarget.hpp` (`MorphTarget`, `MorphTargetSet`), `GFX/LteMorphUpload.hpp` (`UploadedMorphTargets`, `MorphUniforms` at `b5`, slot 6), `Asset/LteGltfMesh.hpp` (`buildMorphTargetSet`), `GltfMorphTarget`/`GltfMesh::weights` | Position/normal/tangent deltas per vertex, weights, the GPU buffer, weight-only update | `setWeight` clamps to `[0, 1]`; each set owns its weights, so a multi-primitive face needs the host to keep several sets in step; glTF target *names* (`extras.targetNames`) are not extracted |
| Clip import | `Asset/LteGltfIO.hpp` (`GltfAnimationClip`, `GltfAnimationChannel`: target node, path, interpolation, input/output accessors) | A channel table; the keyframe bytes stay in `GltfAsset::buffers` | No baked sampler table; `SceneAnimation` has no `CubicSpline` (the Sandbox plays the key value and drops tangents); `Weights` channels are resolved per primitive |
| Playback | `Scene/LteSceneAnimation.hpp` (`SceneAnimation`, `SceneAnimationTrack`, `SceneAnimationManager`) | Track sampling (Step/Linear) for `Translation`, `Rotation`, `Scale`, `Visibility` and `MorphWeights`; duration/speed/loop; notifies | **Joint playback is bridged, not drawn on the GPU**: `Scene/LteSceneSkin.hpp` (`SceneSkinNode`) composes `jointWorld * inverseBind` per joint whenever an animated joint moved, and the Sandbox bakes skinned vertices through that palette, so glTF rigs animate there (`RiggedFigure`, `Fox`, `RecursiveSkeletons`). What is missing is the skinned GPU draw for the full material path: the skinned vertex modules carry no UV/tangent. The palette itself is complete - matrix or dual-quaternion payload, SSBO or `RGBA32F` texture |
| Notifies | `Asset/LteAnimationMetadata.hpp` (`AnimationNotify`, `AnimationClipMetadata`, `advanceAnimationNotifies`) | Named events at normalised time, half-open intervals, loop wrap | The clip's loop policy is playback state (`SceneAnimation::loop`), not metadata |
| Anchors | `Asset/LteAnimationMetadata.hpp` (`MeshTag`: name, position, forward, up; `findMeshTag`, `meshTagTransform`) | Named attachment frames on a mesh | Not on a joint; no name lookup that spans a skeleton and a mesh |

Two facts set the scale. `docs/graphics/MATERIALS.md` §7 records a real rigged asset that goes
through the importer today: **73 nodes, one skin, 66 joints**, an inverse-bind accessor,
`JOINTS_0`/`WEIGHTS_0` streams and no animation — the 7 nodes outside the joint list are
whatever the document puts there (helpers, proxies, scene nodes), and that difference between
"nodes" and "joints" is exactly what a skeleton record has to keep straight. And the default
`U8x4` joint channel indexes a joint with one `u8` per influence, i.e. **at most 256 joints per
skin** — the size of that skin's `SkinPalette` and of the SSBO or texture that carries it. Both
numbers are per *skin*, not per character: a master skeleton and a mesh's skeleton are two
different things, and the next section keeps them apart.

#### 2.3.2 What the records must contain

Four records cover the whole area — a master skeleton, a skin per joint-index space, a morph set
per shape-keyed mesh and a clip — and none of them is sized here: the field lists are what the
engine already needs, derived from the headers above, and the draft names and layouts are in
§2.3.6. Who owns which of them is in the paragraph below.

**Master skeleton and skin — two records, not one.** A character is not one mesh. A body, a
head, hair, armour pieces, a weapon are separate meshes, each with its own `JOINTS_0` stream and
its own palette; and a master skeleton shared by all of them can hold several hundred bones
(XPMSSE-sized rigs, or a game's common humanoid) while no `u8` index can address more than 256
of them in one draw. There is no contradiction, because the two are separate records:

- the **master skeleton** is the shared naming hierarchy: every joint, its parent, its rest
  pose, its anchors, and the names that meshes, clips and mods refer to;
- a **skin** is the subset attached to one mesh (one draw): an ordered list of master-joint
  references and the inverse bind matrix for each, and nothing else. `JOINTS_0` indexes this
  list, `SkinPalette` is sized to it, and `GltfSkin::joints` is literally this list of node
  indices. The importer already separates the two (`GltfAsset::nodes` is the shared tree,
  `GltfSkin` is the slice); what is missing is a record that writes them down. The skin is its
  own record, shared by name: several meshes that index the same joint order (glTF's usual one
  skin per character) name the same skin.

A skin references the master by joint **name** and keeps its own local order; the two skins
that share a spine each list it at their own local index. A master joint that no mesh's skin
lists — an IK helper, a facial driver bone, an anchor — costs nothing in a draw. A clip targets
the master skeleton, and resolving a master joint to a skin's local index is the playback
bridge's job (§2.3.5). The 256 limit therefore bounds one skin, and the established answer to a
mesh whose skin would exceed it is to **split the mesh** (body, head and armour already are
separate meshes), not to widen the index. For this project's target, a human-scale character is
comfortably under 256 joints per skin — the 66-joint asset is the representative figure — so
the split is a serialisation rule rather than a forced workflow; it still has to be modelled,
because a 700-800-bone master skeleton is a normal content shape and one character is several
meshes.

**Who owns the skin.** The two records divide ownership along the line every industry format
draws:

- the **master skeleton owns the names** — the joint namespace, the hierarchy, the rest pose
  and the anchors. It does **not** own a list of skins: a skeleton does not know which meshes
  will bind to it;
- the **skin owns the local index space and the inverse bind matrices**. Its ordered joint list
  *is* the meaning of the `u8` values in `JOINTS_0`/`WEIGHTS_0`; the palette is sized to it;
- the **mesh owns only the per-vertex indices and weights**. `.lmesh` already carries
  `JOINTS_0`/`WEIGHTS_0` and nothing else: no joint names, no skeleton reference;
- the **draw or model owns the pairing**: which mesh is drawn with which skin against which
  master skeleton. That is the glTF `node.skin` slot; in this tree it is scene or game data,
  not a payload record (scene serialisation is deferred, [`ASSET_STREAMING.md`](ASSET_STREAMING.md)
  §2). A review proposes a named *model binding* — which mesh uses which material, skin and
  morph set — as tagged fields in the existing package/archive layer, with no transforms, so it
  does not turn into a scene format. That is open: it edges into the boundary
  [`ASSET_STREAMING.md`](ASSET_STREAMING.md) §2 draws.

The standards agree on that split and differ mainly in where the binding lives:

| Format or engine | The skeleton owns | The mesh-side binding owns | Where the link lives |
|---|---|---|---|
| **glTF 2.0** | the node tree; a joint is a node and its name is the node's name | `skin.joints` — "Indices of the joint nodes", ordered and unique; `inverseBindMatrices` — "When undefined, all inverse bind matrices are identity"; `JOINTS_0` indexes `skin.joints` | `skins` are root-level objects; `node.skin` — "The index of the skin to use for instantiating a mesh" — pairs a skin with that node's mesh, and `skin` requires `mesh` |
| **USD (UsdSkel)** | `Skeleton`: `joints` ("the set of joints that make up the skeleton, and their order", as path tokens, i.e. names), `jointNames`, `bindTransforms`, `restTransforms` | the mesh's `primvars:skel:jointIndices`/`jointWeights`, and the optional `skel:joints` — "the list of joints to which jointIndices apply. If not defined, jointIndices applies to the ordered list of joints defined in the bound Skeleton's joints attribute" | `SkelBindingAPI` on the mesh prim: the `skel:skeleton` relationship, plus `skel:joints` when a mesh uses its own ordered subset |
| **Unreal Engine** | the `Skeleton` asset: the shared bone hierarchy and names; it also stores the animation data (notifies, curves, slots, retarget sources) | the `SkeletalMesh` asset: its own reference skeleton and skin weights; the Skeleton Tree explicitly lists bones that "don't influence vertices on the Skeletal Mesh" | the Skeletal Mesh references the Skeleton; "a single Skeleton Asset can be used by multiple Skeletal Meshes, so long as the Skeletal Meshes use the same general rig hierarchy … the names and hierarchical order of your Bones must be consistent" |
| **Blender** | the armature object and its bone names | vertex groups, matched by name: "a bone named 'forearm' will only affect the vertices in the 'forearm' vertex group" — the mesh carries no bone index | the Armature modifier on the mesh plus the name match |
| **FBX, Collada, Assimp** | the scene node graph and its names | a skin/deformer on the geometry whose clusters or bones refer to the joints by name (Assimp: `aiBone::mName`, inverted into channels by `LteAssimpMesh`) | the skin travels with the mesh |

Nothing in that table puts a list of skins inside the skeleton, and nothing puts joint names
into the vertex data. The tempting alternatives are the ones the standards avoid:

| Tempting shape | Why not |
|---|---|
| the master skeleton carries a "canonical set of sub-skins" | the skeleton would need an edit whenever a mesh is added (two mods adding meshes would merge the same file); a mesh could not be rebound to another compatible skeleton; the skeleton turns into a character asset instead of a namespace. A *group* of skins is a package/manifest concern, not a field of the skeleton |
| the skin inside `.lmesh` (names and bind matrices in the mesh blob) | `.lmesh` stops being geometry only: one mesh could no longer be drawn with two skins or used statically without paying for skin data, and the inverse bind matrices — which are per *skin* — would freeze a bind pose into the geometry |
| a `std::map<uint8_t, std::string>` or `std::map<std::string, uint8_t>` in the record | a map adds an ordering and a second key space that has to be kept consistent with the list; the list is an array whose **position is the index**. Store the array; build the reverse lookup (name to local index) once at load |
| a `std::array<std::string, 256>` | it writes 256 into the format and pads a 60-joint skin with 196 empty strings; 256 is the present `U8x4` channel limit, not a fact about the skin. A variable-length ordered array says the same thing and survives a wider channel |

**What the skin record stores, then.** An ordered array of **master joint names** — index `j`
equals the value in `JOINTS_0`, names unique, every name resolving in the referenced master
skeleton — plus the parallel inverse bind matrices; the record also names the master skeleton
it was authored against. Joint names rather than master indices is what keeps a skin valid when
the master skeleton grows or is reordered: Unreal's skeleton merge *appends* bones and still
shares the skeleton, and XPMSSE is exactly a skeleton with extra named bones. The
name-to-master-index lookup is derived at load; validation is "resolve every name".

**Master skeleton record.**

| Field | Why it is required |
|---|---|
| Skeleton name and identity | The clips, the skins and the anchors reference one master; a name is what a mod or a game looks up |
| Node list: per joint or node a **name**, a parent index (or "root") and a rest-pose local transform | The shared hierarchy and the naming space. A flat list of `(name, parent, TRS)` is sufficient for the palette and the animation sampler; the general node tree remains an importer concern. Rest pose is translation, rotation (xyzw) and scale — the pose the skeleton is authored in, and what an animated joint node replaces. Parents precede children (topological order) and a parent index at or past a joint's own position is a layout error, which lets a pose compose in one pass; the reviews of §2.3.6 agree on both. A transform on a node above the root — an armature's 0.01 scale is the usual one — or on an intermediate non-joint node is baked or kept by the converter, never silently dropped |
| Skeleton root | `GltfSkin::skeleton`; the root motion convention reads it |
| Named anchors: name, and either a joint reference or a local frame | The XPMSSE lesson (§2.3.3): weapon, shield, quiver, camera and body-shaping nodes are addressed by name; `MeshTag`'s `(name, position, forward, up)` is already the frame shape. On the master, every mesh and every clip of the character finds the same anchor name |
| Units and handedness | Metres, right-handed, Y-up — the glTF convention [`ASSET_STREAMING.md`](ASSET_STREAMING.md) §5 fixes; no per-file scale rule |

**Skin record (one per joint-index space; shared by any mesh that indexes it).**

| Field | Why it is required |
|---|---|
| Skin name and the master skeleton it was authored against | The draw references the skin by name; the master name lets a load validate that every joint name resolves and that the bind pose matches. The mesh is not a field of the skin: the pairing is the draw's (glTF's `node.skin`) |
| Ordered joint list: **master joint names**, position = local index | This order is the contract: index `j` is the value a `JOINTS_0` component holds and the row `SkinPalette` composes — `GltfSkin::joints` today. Names are unique and every one resolves in the master; two skins may overlap, each with its own order. Names, not master indices, so a master skeleton can gain or reorder bones without invalidating the skin |
| Per joint: inverse bind matrix | `SkinPalette` composes `jointWorld * inverseBind`; read from the skin's accessor. glTF's absent array means identities; `buildSkinPalette` follows the same convention. The matrices are per skin, so a skin carries its own bind pose rather than inheriting the master's rest pose |
| Joint count | One skin is bounded by the joint channel: 256 with `U8x4`, and the palette's SSBO/texture is sized to the skin. A skin over the limit is a split mesh or a wider channel (`GltfMeshOptions::jointsFormat`) plus a shader variant |

**Morph set.** A morph is per-vertex deltas against a base vertex list, in that list's order
(`MorphTarget` / `MorphTargetSet`), never a second mesh.

| Field | Why it is required |
|---|---|
| Base vertex count (and which mesh/primitive it belongs to) | Every non-empty delta array has exactly `vertexCount()` entries; the order is the base mesh's order |
| A hash of the base vertex order | Re-cooking a mesh can reorder its vertices while keeping the count; the hash is `morphBaseHash` (`Asset/LteMorphFormat.hpp`): FNV-1a 32 over the base positions as big-endian IEEE-754 f32 bits, x, y, z per vertex, so no vertex format can change it |
| Target count and order | The weight vector's order; `MorphUniforms::info` carries the count to the shader |
| Per target: name | The face-slider vocabulary (a jaw, an eye, a smile). glTF carries it in `extras.targetNames`; the importer does not extract it today, so a tool has to read it or the name is lost |
| Per target: position, normal and tangent deltas | `MorphTarget`'s three arrays; an empty array means "this target does not move that channel". The reviews of §2.3.6 write either a dense array (one delta per base vertex, which is exactly `MorphTarget`'s shape) or sparse `(vertexIndex, delta)` pairs expanded at load |
| Default weights | glTF `mesh.weights`, with per-node weights overriding them |
| Weight range | `MorphTarget::minWeight`/`maxWeight` carry a per-target range and `MorphTargetSet::setWeight` clamps to it - glTF puts no range on a weight and a negative corrective shape is legitimate, so the record and the runtime agree on the target's range rather than `[0, 1]`. `buildMorphTargetSet` derives the range from the default weight, so an imported weight is never clamped away |
| Shared-weight scope | glTF's weights are per mesh, while `buildMorphTargetSet` is per primitive and each `MorphTargetSet` owns its own vector. A multi-primitive face needs one shared weight list or a host that keeps the sets in step. The reviews split on where that list lives: one record per face owning the vector, or one record per primitive with the host keying the shared vector by target name (§2.3.6) |

**Animation clip.** A clip is a set of channels sampled over time; `SceneAnimation` is the
runtime shape (`keys`, `time` in seconds, `duration`, `loop`).

| Field | Why it is required |
|---|---|
| Clip name and duration | `SceneAnimation::name`/`duration`; `AnimationClipMetadata::clipName`/`durationSeconds`; time in seconds (f32 or f64, pick one), not frames and not normalised — only notifies are normalised |
| Per channel: target | A **master-skeleton** joint or node, addressed **by name** (interned in the record's string table). USD's `SkelAnimation.joints` is the same shape — "The order of the joints as listed here may vary from the order of joints on the Skeleton itself" — and names are what keep a clip valid when the master gains or reorders bones. Not a skin-local index; a master index is a resolved lookup, not the identity. A clip is authored against the master; each skin maps the subset it carries to its own palette order. **The `path` picks the namespace** — a gap the reviews close: `Translation`, `Rotation` and `Scale` address a master joint, `Weights` addresses a morph set and `Visibility` a mesh, because neither a joint nor a node can carry a weight vector |
| Per channel: path | `Translation`, `Rotation`, `Scale`, `Weights`; `Visibility` is an engine extension (glTF has no such channel, `SceneAnimationPath` does) |
| Per channel: interpolation | `Step`, `Linear`, `CubicSpline`; the runtime samples `Step`/`Linear` today. The record must either carry tangents and the sampler grow Hermite support, or the cook bakes — the Sandbox currently keeps the key value and drops the tangents, which is a lossy placeholder, not a decision. The reviews of §2.3.6 lean to baking: `CubicSpline` becomes linear keys in the converter within an error tolerance, and the runtime sampler stays `Step`/`Linear` |
| Keyframe times and values | Monotonic times; values per path; a weights channel is `keyCount` × target count scalars (× 3 for cubic) — `SceneAnimationKey::weights` already holds the full vector for more than four targets. A weights channel refers to its morph set's target list **by name**, not to a positional order the clip does not repeat: adding or reordering targets would otherwise remap a clip silently |
| Per clip: notifies | `AnimationNotify` (name, normalised time) and `advanceAnimationNotifies`'s half-open interval and loop-wrap rules |
| Loop, speed, blend weights | **Not in the record.** `SceneAnimation::loop`/`speed` and any blend tree are playback state or game policy |
| IK, constraints, retargeting, additive layers, root motion | **Not in the record.** Bake at the tool, solve at runtime or in Bullet (the `Scene::ScenePhysics` seam); root motion is the root joint's translation track, and whether to extract it is game policy |

The rule behind the "not in the record" rows is the one §7 of
[`graphics/MATERIALS.md`](graphics/MATERIALS.md) states: **keyframes are baked**. A runtime
that ships a rig solver in a content file has frozen one DCC's constraint model into the
engine; a game that needs IK applies it at runtime and one that needs a blend tree owns one.

#### 2.3.3 A comparable mod skeleton: what 73.6 KB is made of

The Skyrim mod "XP32 Maximum Skeleton Special Extended" ships a `skeleton.nif` of about 73.6 KB.
It is the right comparison because it does everything a player expects a skeleton file to do,
and it is a different kind of file from what this engine needs.

A NIF is Gamebryo/NetImmerse's scene-graph archive. Its body is a block table of `NiNode`s: each
carries a **name string**, a local transform, node flags, an editor id, and links to extra data
and controllers. In a character skeleton, the named nodes are the bone list the rest of the
game addresses:

| What the nodes are | Role |
|---|---|
| Deforming joints | The spine, neck and head, clavicle, arm, hand, thigh, calf and foot chain: the nodes a mesh's vertex weights name |
| Named anchors | Weapon draw and holster, shield, bow and quiver, first- and third-person camera, animation-object nodes: things the game or another mod finds *by name* |
| Body-shaping helpers | XPMSSE's extra nodes that a body mod uses to drive proportions; installers and scripts address them by name |
| Node metadata | Node flags, editor ids, extra data and controller links: the game's scene graph needs them, a renderer does not |

Two numbers deflate the file. A joint is a name, a 3×4 transform and a parent link, i.e. tens of
bytes; a hundred of them plus the name table is a few KiB. What takes the rest is the NIF
container itself (block table, string table, per-node metadata, extra-data and controller
blocks), and the skeleton is paired with Havok `.hkx` files — behaviour graphs and the Havok
ragdoll/collision skeleton — that carry the physics. The meshes that bind to it (body and
armour NIFs) weight-paint their vertices to those bone *names*; the animations target those
node *names*; the game looks anchors up by name. The same file serves every body and armour
piece of the player: each mesh binds a subset of its bones as its own skin.

The lessons this engine takes, and the ones it refuses:

| Lesson | How it lands here |
|---|---|
| The **name** is the interface, not the transform | The skeleton record carries a name per joint and per anchor, and a name-to-index lookup; `GltfNode::name` exists, and joining it to `GltfSkin::joints` is what the importer has to keep |
| One master skeleton, many skinned meshes | The game ships one common skeleton for the body and every armour piece; each mesh binds a subset of its bones as its own skin. The master is the shared naming space, a skin is the per-mesh subset (§2.3.2) |
| Joints are a subset of nodes, in a fixed order | 73 nodes and 66 joints in the real asset of §2.3.1; the record keeps the joint order separate from the general node tree |
| Anchors are named frames | `MeshTag` already is `(name, position, forward, up)`; a skeleton anchor is the same shape, attached to a joint |
| The scene graph, node flags, editor ids and extra data are the *game's* concern | Not carried: the engine's scene graph is `Lib/Lotte/Scene`, its tags are `MeshTag`, and neither is a content file's shape |
| Havok is a game concern | Not carried: physics is the `Scene::ScenePhysics` seam (`ScenePhysicsBinding`), and the intended backend is Bullet. A skeleton record carries no body, no ragdoll, no joint constraint and no collision shape |

#### 2.3.4 How much of a moving target is this?

Separate the layers; they move at very different speeds.

| Layer | What it is | Volatility | Why |
|---|---|---|---|
| The runtime contract | Four influences per vertex, one `u8` joint index per influence (256 joints per skin), a `mat4` palette (or four `RGBA32F` texels), per-vertex morph deltas plus a weight vector, a clip sampled at a time in seconds, named notifies, named anchors, a master skeleton shared by per-mesh skins | **Low** | It is the industry-default hard-skin and blend-shape morphology, exercised by glTF 2.0 and by the shaders already in the tree. The master/skin split is not a new idea either: glTF's `skin.joints` is the per-mesh subset of a shared node tree. A dual-quaternion gather changes the shader and not the fields; a fifth influence is a channel change, not a redesign |
| The serialised schema | The records of §2.3.2: the master skeleton and per-skin records, index spaces, name tables, per-primitive vs per-mesh morph scope, keyframe packing | **Medium, and currently unexercised** | The joint-to-palette bridge now exists (`Scene::SceneSkinNode`), but no file is written or read as one of these records and the baked sampler table is not written; until they exist, the packing of a clip and the scope of a weight vector are guesses |
| Authoring and content features | IK, constraints, retargeting, blend masks, additive layers, facial drivers, cloth and physics-driven bones | **High** | Each is a DCC or a game feature; shipping one in the file freezes one tool's model. The answer is bake at the tool, solve at runtime |
| Conventions carried as data | Bone names, anchor names, rest-pose conventions, source units | **High, but data** | XPMSSE's node list changes with the mod, not with the file format; a name table is designed for exactly this |

The verdict is that the target is **mostly small**. The engine-side payload is a handful of
arrays that has not changed shape in twenty years of hard skinning, and the churn in a skeleton
file is authoring features that a baked pipeline drops at the tool boundary. Three things could
still force a schema change, and all three are variant decisions rather than redesigns: a
single skin over the 256-joint budget (split the mesh — which is what the master/skin split
already models — or, as a variant, a wider channel plus a shader variant), cubic-spline
tangents kept in the clip (Hermite sampling — the reviews of §2.3.6 bake them instead, so that
variant narrows to a converter tolerance), and shared morph weights across a mesh's primitives.

What is settled is what the bytes encode: the field list of a master skeleton, a skin and a clip,
and the freeze state of §2.3.5. The bridge that consumes them - an animated joint transform per
frame composing a `SkinPalette` - exists (`Scene::SceneSkinNode`, §2.3.1), so the reason the bytes
wait is the missing writer and reader, not the missing playback.

#### 2.3.5 Verdict and the prerequisites for freezing bytes

**For hard skinning:** the seams are production-ready as data. The vertex channels, the four
influences, `SkinPalette`/`UploadedSkinPalette` and the skinned forward and shadow shaders carry
a rigged character end to end, and the real 66-joint asset already goes through the importer and
a `.lmesh` round trip. The 256-joint ceiling is per skin, not per character: a master skeleton
of several hundred bones is fine as long as each mesh's skin stays under the channel's budget
(§2.3.2), and for a human-scale target it already is. The **playback bridge** is written at the
scene seam: `Scene::SceneSkinNode` (`Lib/Lotte/Scene/LteSceneSkin.hpp`) composes
`jointWorld * inverseBind` per joint whenever an animated joint moved, and the Sandbox bakes
skinned vertices through that palette. The palette itself is complete: matrix and dual-quaternion
payloads, each as an SSBO or as the `RGBA32F` texture fallback, with a vertex module per pair and a
matching shadow caster. What is still open is the *draw* side: the skinned vertex modules carry no
UV or tangent, so a GPU skinned draw serves an untextured material only.

**For faces:** the morph path is complete as data and as a shader path (deltas, `MorphUniforms`,
the morph pipeline variants, `SceneMorphNode`, `MorphWeights` tracks). The gaps are the weight
range (`[0, 1]` clamp against glTF's unbounded weights — the reviews of §2.3.6 answer it), the
shared weight vector across primitives (still open), and target *names*, which the importer does
not extract.

**So: freeze the field list, and the bytes of three records with it.** The order of work was:

1. Playback bridge: animated joint transform to `SkinPalette` to a skinned draw, with the texture
   fallback variant decided (not merely noted). **Landed 2026-12-24 at the scene seam**:
   `Scene::SceneSkinNode` composes the palette and the Sandbox bakes through it, so the three
   reviews' drafts of §2.3.6 can now be tested against a real rig. The palette's texture-fallback
   and dual-quaternion variants landed with it (2026-12-24); what is still open is the GPU skinned
   draw for a textured material (UV/tangent).
2. Master/skin record ownership — settled in §2.3.2 and unchanged by the reviews: the master
   skeleton owns names, hierarchy, rest pose and anchors; a skin is its own record owning the
   ordered local joint list (an array of master joint names, position = index) and the per-joint
   inverse binds; the mesh keeps only `JOINTS_0`/`WEIGHTS_0`; the draw pairs mesh and skin. A
   clip names master joints by name, each skin resolves them to its local order, and a mesh that
   would exceed the channel's joint budget is split rather than widened.
3. Cubic tangents vs baked linear keys — the reviews answer **bake** (§2.3.6); the shared
   morph-weight question beside it stays open.
4. Weight range — the reviews answer **a per-target `min`/`max` in the record, with the
   `[0, 1]` clamp relaxed**; the second half is a header change and has not been made.
5. Capture the names: joint names beside the indices (master and skin), and glTF
   `extras.targetNames` for morph targets — unchanged, and a prerequisite of every draft.
6. Anchors — the reviews answer **a named frame on a joint, with an animated node being a
   joint** (possibly in no skin); `MeshTag`'s `(name, position, forward, up)` is the shared
   shape (§2.3.6).
7. Only then write the records of §2.3.2 to the rules of
   [`BINARY_FORMATS.md`](BINARY_FORMATS.md), with the tool roadmap of §3.1 as the conversion
   path — and with the drafts of §2.3.6 as the shapes to test against first.

Steps 1, 3 (the baking half), 4 and 6 are answered or landed; the shared-weight shape of step 3
and the target names of step 5 are the only open points left, and both bear on `.lmorph` alone.

**Freeze state (2026-12-24).** Three of the four records can be written to `major = 1, minor = 0`
under [`BINARY_FORMATS.md`](BINARY_FORMATS.md) §6's fourth shape - append-only fields, and a
reader that stops at its own last field - without guessing:

| Record | Freeze? | What is settled, and what still moves |
|---|---|---|
| `.lskel` | **Frozen** | The field list of §2.3.6 is closed and every field already exists: `GltfNode`'s `name`, parent links and TRS, `GltfSkin::skeleton`, and `MeshTag`'s `(name, position, forward, up)` anchor shape. What is left is converter rules, not fields: an absent or duplicate node name fails or is minted deterministically, joints are a subset of nodes (73 nodes, 66 joints), and a transform above the root joint is baked or kept, never dropped |
| `.lskin` | **Frozen**, inverse binds as `f32[12]` (3x4 affine rows) | The index space (`GltfSkin::joints`; position = the `JOINTS_0` value), the per-joint inverse binds, 'absent means identity' (`inverseBindCount == 0`, `readInverseBindMatrices`' rule) and the 256-joint **validation** bound are pinned by code. Twelve floats are exact for an affine bind matrix and the palette expands to `mat4` at load; `f32[16]` is the other layout, not another meaning. The record names master joints, so a reordered master does not invalidate a skin |
| `.lanim` | **Frozen**, `Step` and `Linear` only | The runtime sampler is already exactly this pair: `SceneAnimationTrack::sample` holds for `Step`, lerps `Translation`/`Scale`, slerps `Rotation`, and `sampleWeights` interpolates the full vector. So the record carries no tangents: `CubicSpline` is baked at the converter, and anything but `0 = Step`, `1 = Linear` is `BadLayout`. Time is `f32` seconds; a `path` selects the namespace (`Translation`/`Rotation`/`Scale` a master joint, `Weights` a morph set, `Visibility` a mesh); notifies are `AnimationNotify`'s shape in normalised time |
| `.lmorph` | **Frozen**, dense and per primitive | The two open choices are decided the way the runtime already works: one record per primitive (what `buildMorphTargetSet` builds) and dense deltas (`(target * vertexCount + vertex) * 3`, what `UploadedMorphTargets` uploads). `MorphTarget::minWeight`/`maxWeight` carry the range and `MorphTargetSet::setWeight` clamps to it, so a negative corrective shape survives; `buildMorphTargetSet` derives the range from the default weight. `baseHash` is `morphBaseHash`: FNV-1a 32 over the base positions as big-endian f32 bits, x, y, z per vertex. Target names come from `extras.targetNames` (the glTF importer collects them with the parser extras callback); a source that omits them gets deterministic `target_<n>` names |

No record stores a palette, a payload form or a binding. `.lskin` writes inverse bind matrices;
the matrix-or-dual-quaternion and SSBO-or-texture choices are the runtime's
(`GFX/LteSkinPalette.hpp`), so a dual-quaternion palette or the `RGBA32F` fallback never bumps a
version. Neither does a wider joint channel: 256 is a validation bound of the vertex format, not
a field of the skin.

#### 2.3.6 Drafts: the names, magics and layouts three reviews proposed

Three independent reviews — Claude, Gemini and Grok — of this note,
[`BINARY_FORMATS.md`](BINARY_FORMATS.md) and [`ASSET_STREAMING.md`](ASSET_STREAMING.md) were
written on 2026-12-24 and are compared here. They agree on the shape of the answer: one record
per concept; a flat, topologically ordered joint list; **names**, not indices, as the interface;
a master skeleton and a per-mesh skin as two files; morphs as per-vertex deltas against a base
vertex order; a clip that targets the master by name; lip-sync expanded to an ordinary
`MorphWeights` clip with no new sampler. They disagree on three points, which stay open below.

What follows is the **draft** they converge on: drafts to test against, not a schema. §2.3.5's
preconditions stand, the readers and writers live next to the owners (`Asset/LteSkeletonFormat.hpp`,
`Asset/LteSkinFormat.hpp`, `Asset/LteMorphFormat.hpp`, `Asset/LteClipFormat.hpp`), and the byte frame is
[`BINARY_FORMATS.md`](BINARY_FORMATS.md) §2 and §6 (the `major` + `minor` shape its §6 now spells
out was written for exactly this kind of positional record).

**Draft names and magics.** Every magic is four non-palindromic ASCII bytes; `.lvmap` is text,
because a person hand-tunes it ([`BINARY_FORMATS.md`](BINARY_FORMATS.md) §1, `.lss`'s precedent).

| Record | Extension | Magic | Runtime owner | Could freeze |
|---|---|---|---|---|
| Morph set | `.lmorph` | `LMRF` | `MorphTargetSet` / `UploadedMorphTargets` (§2.3.1) | **First** — the morph playback path already exists |
| Master skeleton | `.lskel` | `LSKL` | a new CPU skeleton record under `Lib/Lotte/Asset`; feeds the playback bridge | The bridge now exists (`Scene::SceneSkinNode`); it blocks on a writer and a reader, not on playback |
| Skin | `.lskin` | `LSKN` | `SkinPalette` / `UploadedSkinPalette` | Together with `.lskel` |
| Animation clip | `.lanim` | `LANM` | `SceneAnimation` (`Lib/Lotte/Scene/LteSceneAnimation.hpp`) | After `.lskel`/`.lskin`: a clip names master joints |
| Viseme track | `.lvis` | `LVIS` | the expansion into a `Weights` `ClipRecord` (§2.4) | **Frozen**, `major = 1`: `Asset/LteVisemeFormat.hpp/.cpp`, written by `Tools/VoiceAnalyser` and expanded by `AssetConverter expand-visemes` |
| Viseme map | `.lvmap` | text | the expansion of §2.4 | **Frozen**: `Asset/LteVisemeMap.hpp/.cpp` (`parseVisemeMap`/`writeVisemeMap`, one `Material::ScriptDiagnostic` per error with its line) |

`.lanim` and `.lvmap` are the majority spellings: one review proposed `.lclip` (`LCLP`) and
`.lspk` (`LSPK`), and one proposed `.lvismap` for the map. The naming rule is `.lmesh`'s — a
short "l" prefix and a distinct non-palindromic magic — and these keep it.

**Draft layouts.** One synthesis of the three drafts, in [`BINARY_FORMATS.md`](BINARY_FORMATS.md)
§2's header order. The field order inside a record is the proposal's, not a decision; strings are
the stream's counted-with-null form.

```text
.lskel   u32 'LSKL', u16 major = 1, u16 minor = 0, u16 flags = 0, str name
         i32 rootJoint                       // -1 when there is no single root
         u32 jointCount
           each: str name, i32 parent        // -1 = root; a parent precedes its children
                 f32 restT[3], f32 restR[4] (xyzw), f32 restS[3]
         u32 anchorCount
           each: str name, i32 joint, f32 position[3], f32 forward[3], f32 up[3]

.lskin   u32 'LSKN', u16 major = 1, u16 minor = 0, u16 flags = 0, str name, str skeleton
         u32 jointCount
           each: str masterJointName         // position = the value a JOINTS_0 field holds
         u32 inverseBindCount                // 0 = every inverse bind matrix is identity
           each: f32 affine[12]              // 3x4 row order; one review writes f32[16]

.lmorph  u32 'LMRF', u16 major = 1, u16 minor = 0, u16 flags = 0, str name
         u32 targetCount
           each: str name, f32 defaultWeight, f32 minWeight, f32 maxWeight, u8 channels
                 // channels: 1 position, 2 normal, 4 tangent; any other bit is BadLayout
         u32 partCount                       // one part per primitive the set is shared by
           each: str meshName, u32 vertexCount, u32 baseHash
             per target: u8 channels, u32 deltaCount
               u32 vertexIndex[deltaCount]   // ascending; the dense variant omits the array
               per channel set, per delta: f32 position[3], normal[3] or tangent[3]

.lanim   u32 'LANM', u16 major = 1, u16 minor = 0, u16 flags = 0, str name, f32 duration
         u32 targetNameCount, str targetName[]   // interned; a track names one by index
         u32 trackCount
           each: u32 target, u8 path, u8 interpolation, u32 componentsPerKey, u32 keyCount
                 f32 time[keyCount], f32 value[keyCount * componentsPerKey]
         u32 notifyCount
           each: str name, f32 normalisedTime

.lvis    u32 'LVIS', u16 major = 1, u16 minor = 0, u16 flags = 0, str trackName, str audioAsset
         f32 duration, u32 visemeCount, str viseme[]   // the vocabulary; index = visemeIndex
         u32 keyCount
           each: f32 time, u16 visemeIndex, f32 amount // times monotonic

.lvmap   text, hand-edited, one block per viseme:
         viseme "AA" { jawOpen 0.8; mouthStretch 0.2; }
```

**What the `path` decides.** In `.lanim` the `path` selects the namespace its `target` name
lives in: `Translation`, `Rotation` and `Scale` address a master joint; `Weights` addresses a
morph set, whose target order *is* the weight vector's order; `Visibility` addresses a mesh.
`componentsPerKey` is 3, 4, 1 or the morph set's target count, which is why it is stored per
track.

**Where the reviews differ.** These three are open; the first decides whether a `part` list exists
at all, and each of the three changes how the record is read, so they change the layout above.

| Point | One draft | Another draft | State |
|---|---|---|---|
| Morph set per face or per primitive | one `.lmorph` per face: one target list and one weight vector, with a `part` per primitive sharing it (its own vertex count and base hash) | one `.lmorph` per primitive, exactly `buildMorphTargetSet`'s shape; the shared weight vector is host state keyed by target name | **Open**, deciding `.lmorph`'s shape: two of three wrote per-primitive, which is what `buildMorphTargetSet` does today; the per-face shape puts the vector in the file and needs the part list. §2.3.5's freeze state takes per-primitive for major 1 so the record can freeze |
| Sparse or dense deltas | `(vertexIndex, delta)` pairs — a face target moves few vertices, and the reader expands them into the dense `MorphTargetSet` | one delta per base vertex per channel — exactly `MorphTarget`'s arrays, no expansion rule to get wrong | **Open**, deciding `.lmorph`'s shape: two of three wrote dense; sparse is smaller and pins more rules. §2.3.5's freeze state takes dense - it is `MorphTarget`'s array and `UploadedMorphTargets`' texel order |
| Inverse bind matrix width | `f32[12]`, affine 3x4 row order, 48 bytes a joint | `f32[16]`, 4x4, 64 bytes | **Closed** by §2.3.5's freeze state: `f32[12]`, affine 3x4 row order, expanded to the palette's `mat4` at load |

**What the reviews close.** Against §2.3.5's list:

| §2.3.5 question | The reviews' answer | Where it stands |
|---|---|---|
| Cubic tangents kept or baked | Bake `CubicSpline` to linear keys in the converter within an error tolerance; the runtime sampler stays `Step`/`Linear`; no ×3 tangent payload | **Closed** — the Hermite variant of §2.3.4 is dropped, the tolerance is a converter setting (§3.1) |
| Weight range | A per-target `min`/`max` in the record, clamped to those; relax `MorphTargetSet::setWeight`'s `[0, 1]` instead of normalising at cook | **Landed**: `MorphTarget::minWeight`/`maxWeight` + `setWeight` clamp to the target's range, `buildMorphTargetSet` derives it from the default weight |
| Anchors | Anything that animates is a joint (possibly in no skin); an anchor is a fixed frame — name, parent joint, `position`/`forward`/`up`, the `MeshTag` shape | **Closed** |
| Parent order | Parents before children, and a parent index at or past a joint's own position is a layout error, so a pose composes in one linear pass | **Closed** (all three agree) |
| Clip targets on meshes | The `path` picks the namespace, above | **Closed**; §2.3.2's clip table is corrected |
| Morph tracks by position | A weights channel names its morph set and its targets, never an implicit index into an unnamed vector | **Closed**; §2.3.2's clip table is corrected |
| Stale morphs after a re-cook | A `baseHash` beside `vertexCount`: re-cooking a mesh can reorder vertices while keeping the count | **Landed**: `morphBaseHash` (FNV-1a 32 over the base positions) is the function |
| glTF names missing or duplicated | glTF node names are neither required nor unique; the converter fails, or mints deterministic names, and never writes an empty or duplicate name into a joint table | **Proposed** for `Tools/AssetConverter` |
| Transform above the root joint | An armature's transform (a 0.01 armature scale is the usual case) and any intermediate non-joint node is baked or kept; dropping one silently is a converter bug | **Proposed** for the same stage |
| Which mesh uses which material, skin and morph set | A model binding as tagged fields in the existing package/archive layer, with no transforms | **Open** — it touches [`ASSET_STREAMING.md`](ASSET_STREAMING.md)'s scene boundary |

**Other names the reviews floated, and nothing more.** `.lprobe` (`LPRB`) is where the reviews would put an
`IrradianceProbeGrid` codec — [`ASSET_STREAMING.md`](ASSET_STREAMING.md) §7 names that payload
first — with `.lfog`/`.lsky` as deferred siblings once a game ships baked fog or sky data; and a
textual `.lgui` is floated for the GUI control data of §4. None of the three is drafted here and
none should be read as a decision; they are recorded so the next study does not start from
nothing.

**All four records are frozen at a major and written.** §2.3.5's freeze state declares
`.lskel`, `.lskin` (inverse binds as `f32[12]`), `.lmorph` (dense, per primitive, per-target
weight range) and `.lanim` (`Step`/`Linear` only) at `major = 1, minor = 0`; only
`.lvis`/`.lvmap` wait for the first voice line. The layouts above are the ones the readers and
writers implement (`Asset/LteSkeletonFormat.hpp`, `Asset/LteSkinFormat.hpp`,
`Asset/LteMorphFormat.hpp`, `Asset/LteClipFormat.hpp`), each with the shared header/version/limit
frame of `Asset/LteRecordFormat.hpp`; `Tools/AssetConverter` writes them from glTF and Assimp
and reads them back into both. Every new record still enters
[`BINARY_FORMATS.md`](BINARY_FORMATS.md) §8's checklist — starting with §1's four preconditions —
and the §2 table of this note only with a writer, a reader and a test.

### 2.4 Lip-sync and speech tracks: the analysis result as an asset

A voice line needs a face that moves with it. The result of analysing a voice clip is not
audio and not a new shader: it is a **timed sequence of visemes** — the visible mouth shapes.
A phoneme is the smallest unit of speech that is *heard* (about forty-four for English); a
viseme is the smallest unit that is *seen* (a dozen or so archetypes suffice). Several
phonemes share one viseme, and a timing error is more noticeable than a misclassified phoneme,
so the asset records visemes and times, not a phoneme transcript.

Two small records, plus the audio asset that already exists:

**Speech (viseme) track record.**

| Field | Why it is required |
|---|---|
| Track name and identity | A voice line pairs with one track; the game starts both together |
| The audio asset it was analysed from, by name | Playback drives the face from the track and the sound from Haruka; the record never carries samples, and the reference lets a tool re-analyse or a game check the pairing |
| Duration, and the time base in seconds from the start of the audio clip | The same convention as `SceneAnimation`'s `time` and `AnimationClipMetadata::durationSeconds`; only notifies are normalised elsewhere |
| Keyframes: time, **viseme name**, amount in `[0, 1]`; times monotonic | The amount is a blend weight, including the closed-mouth zero; the name is a viseme, not a morph-target index, so the same track plays on different faces and in different languages |
| The viseme vocabulary used (string table) | Names are the shared vocabulary between the track and a face's viseme map; the track does not own a face's morph indices |
| Optional provenance: source text or phoneme list, analyser version, language | For regeneration and diagnostics, and **not in the cooked file**: [`BINARY_FORMATS.md`](BINARY_FORMATS.md) §6 forbids tool versions and other non-deterministic metadata in a payload, so provenance lives in the analyser's console report or a sidecar beside the track |

**Viseme map record (one per face rig).**

| Field | Why it is required |
|---|---|
| The morph set it binds (mesh or primitive name) | The map translates a viseme into weights on one `MorphTargetSet`; one face rig is one map |
| Per viseme: sparse target weights (**target name** + weight) | A face rig's morph targets are named (jaw, lips, ...) and a viseme is usually a small blend rather than one target; `MorphTargetSet` holds arbitrary target counts. Names, not indices: a target's name is its identity, and a map that stored an index would break when the set is re-cooked (the same concern as §2.3.6's `baseHash`) |
| Unknown or missing viseme | Resolves to zero and never fails the clip; a face without a mouth still loads the track |

**How it runs: no new sampler.** At cook or first use, expand the track against one viseme map
into an ordinary `MorphWeights` clip (the Sandbox demo takes the "first use" half: see the
expansion row of the table below): each key becomes a `SceneAnimationKey` whose `weights`
vector is the amount times the viseme's map vector, on a `SceneAnimationTrack` with
`SceneAnimationPath::MorphWeights`. `SceneAnimation` already interpolates full weight vectors
between keys and `SceneAnimationKey::weights` already carries more than four targets, so a
crossfade from one viseme to the next is simply two adjacent keys; `SceneMorphNode` already
binds the `MorphTargetSet`, and `SceneAnimationManager` already plays it beside blink, look-at
and emotion tracks (the same idea as one animation channel per concurrent facial motion). The
work is the analyser and the expansion, not an engine type.

**Not in the records**: audio samples (`Euphemy` decodes with `SoundFile`, `Haruka` plays);
morph deltas (`MorphTargetSet`); phoneme-level timing (provenance only); emotion, blinking and
eye movement (ordinary parallel tracks); the analyser's parameters; a face's morph-target
indices (the viseme map owns them).

**The analyser is a tool, not the engine.** It runs offline, like the shader compiler and the
future converter (§3.1):

- **Amplitude path** — average absolute amplitude in short windows, normalised against a
  fraction of the peak, a few amplitude bands mapped to mouth-openness visemes. Cheap, no FFT,
  and good enough to move the mouth in time; it does not distinguish phonemes. This is the
  right first analyser.
- **Spectral path** — a short-time Fourier transform per frame and a frequency-band
  classification of phonemes, collapsed to visemes; CPU-heavy, hence offline. The tree already
  has a radix-2 FFT (`Elv::Util::fft1D`/`fft2D` in `Lib/Elvavena/Util/Math/ElvFft.hpp`) that the
  tool can use for power-of-two frames; an external FFT library such as FFTW
  (GPL-2.0-or-later, with a commercial alternative) is a tool dependency under §3.2, never
  linked into the engine.
- **Text or phoneme timing** from a speech synthesiser or forced alignment is a third input to
  the same records; the manual path (write the phonemes, read the timings) costs the most and
  gives the best result per line.

**Status: implemented (four paths), frozen at `major = 1`.** With a first voice line and
three ARKit heads in hand, the pair is no longer a field study:

| Stage | Where | What it does |
|---|---|---|
| `.lvis` record | `Lib/Lotte/Asset/LteVisemeFormat.hpp/.cpp` | `VisemeTrack`/`VisemeKey`, `LVIS` magic, frozen layout, `readVisemeTrack`/`writeVisemeTrack`, and `expandVisemeTrack` |
| `.lvmap` record | `Lib/Lotte/Asset/LteVisemeMap.hpp/.cpp` | `VisemeMap`/`VisemeBinding`/`VisemeWeight`, `parseVisemeMap`/`writeVisemeMap` (text, `#` comments, `Material::ScriptDiagnostic` with a line) |
| Analyser | `Tools/VoiceAnalyser` | four paths on one 40 ms key grid: **spectral** (default) - per-key FFT, the envelope smoothed over 150 Hz and divided by the clip's long-term average, `F1`/`F2` peaks against a vowel chart (`F1` leads) -> `sil`, `M`, `AA`, `E`, `O`, `U`, with the level measured in the voice band (350..5000 Hz); **lpc** - the same chart and gates on `F1`/`F2` taken from the resonances of an LPC all-pole model (resampled to 2x the ceiling, +6 dB/oct pre-emphasis, Levinson-Durbin); **amplitude** - RMS against the peak -> `sil`, `M`, `AA`; **rhubarb** - Rhubarb Lip Sync as an external tool (§3.2), its mouth cues resampled onto the grid -> `A`..`H`, `X`. libsndfile decodes MP3/WAV/OGG |
| Expansion (runtime) | `GltfSceneView::initializeVisemeClips` (`Sandbox`) | the demo's scene names a `.lvis` track and one `.lvmap` per mesh (`SceneDescription::visemes`); the expansion runs at load time against each mesh's own `MorphTargetSet` and the `MorphWeights` keys go straight to `SceneAnimationManager` - no `.lanim`, no `.lmorph` at runtime |
| Expansion (cook time) | `AssetConverter expand-visemes` | track + map + `.lmorph` -> a `Weights` `ClipRecord` written as `.lanim` (`ClipPath::Weights`, the path `SceneAnimationPath::MorphWeights` samples), for a pipeline that bakes the clip instead |

The two demos are in the Sandbox (`Doll Head Demo` and `MetaHuman Lip-Sync Demo`; captures
in `Sandbox/headless/head_doll.json` and `head_lipsync.json`), with the converted assets in
`/home/legacy/blenda/converted` and the voice started by `SceneDescription::voice` on the
scene's first playing frame. All four analyser paths are in (revision 17); what is *not* done is
speech-synthesis or forced-alignment timings, which would write the same `.lvis` record with
exact visemes, and a `--chart` for a voice whose `F1` does not sit where a male one's does -
the six-viseme thresholds are one male-voiced chart, and `lpc`'s `F1` is a resonance while the
spectral picker's is biased high, so the two put the same line in different proportions of
`AA` and `O`. The `.lvmap` binds one morph set (`face`), so a multi-mesh head has one map per
mesh (a head, its teeth, its eyes) and the runtime expands the one track against each - one
`MorphWeights` track per mesh, one clip. What the two demos do not
use yet is the rest of the rig: the head's `eyeBlink*` shapes and the eye meshes' `eyeLook*`
are idle, and the head node carries no motion - an idle face would be more `Weights` clips on
the same meshes and a `Rotation` track on the node, the same records and the same sampler,
nothing new to build.

## 3. Tooling first, runtime plugins second

The tree currently links glTF and Assimp importers for runtime loading. Those dependencies
are temporary in the intended architecture:

1. **Tooling conversion is the preferred path.** Like the offline shader pipeline described in
   [`graphics/SHADERS.md`](graphics/SHADERS.md) and
   [`graphics/OFFLINE_SHADERS.md`](graphics/OFFLINE_SHADERS.md), conversion should happen before
   the engine binary runs. The runtime then reads `.lmesh`, `.lss`, `.wodf`, `.wodi` and the
   future canonical payloads rather than parsing third-party formats.
2. **The runtime importers may remain as optional plugins.** This is not mutually exclusive
   with tooling conversion: a plugin can serve quick iteration, editor previews, mod workflows
   or games that need to load a third-party file at runtime. A plugin is still a loader on the
   existing asset substrate, not a second streaming runtime or a second mesh/material model.
3. **The shared model is the contract.** glTF and Assimp currently converge on
   `Gfx::MeshData`, `Material::MaterialDescription` and `Scene` types. A tooling converter and a
   runtime plugin should converge on the same types; the difference is when conversion runs,
   not what the result means.

This is why `Lib/Lotte/README.md` records the Assimp decision as revisitable rather than settled:
the path is tooling-first, while the runtime link stays until the tool path and the plugin seam
are ready.


### 3.1 The conversion tool: a roadmap

The precedent is `ShaderGen`: a host C++ tool, a manifest of inputs, external compilers invoked
from PATH (with `--dxc`/`--naga` path overrides), a version report on the console, a non-zero
exit on the first failure, and outputs only under the build tree. The asset converter copies
that shape. It differs in one way: its outputs are the durable canonical files, so a
byte-for-byte deterministic result matters ([`BINARY_FORMATS.md`](BINARY_FORMATS.md) §6).

| Stage | Input to output | What the tool calls | What already exists to reuse | Status |
|---|---|---|---|---|
| Tool skeleton | manifest and output directory to an exit code | `Elv::Io::Device`, `EuphFile` | `Tools/ShaderGen/ShaderGen.cpp` as the pattern (manifest, `shellQuote`, version line, first failure stops) | Implemented: `Tools/AssetConverter` (`to-canonical`, `to-gltf`, `to-assimp`, `--version`); a manifest mode is still a TODO of that tool page |
| Mesh | glTF/Assimp to `.lmesh` | `Asset::buildMeshes` / `buildPrimitive`, `Gfx::writeMesh` | The glTF and Assimp importers; the 66-joint asset already round-trips through `.lmesh` | Implemented in both directions: `to-canonical` reads glTF/GLB or an Assimp format into `.lmesh`, `to-gltf` and `to-assimp` write canonical meshes back |
| Material | glTF/Assimp material to `.lss` | the `LteGltfIO` material model, `writeSurfaceScripts`, `parseSurfaceScripts` for diagnostics | [`MATERIALS.md`](graphics/MATERIALS.md) §3.3 and §5 | Implemented: `Tools/AssetConverter` writes the table through the `toMaterial` inverse and reports, never invents, a property `.lss` cannot spell |
| Texture, CPU-visible alpha | PNG/JPEG/TGA to canonical PNG | Euphemy decode, then `PNG::encode` | `EuphPNG.hpp` | Available now |
| Texture, GPU surface | PNG/TGA to DDS | an external encoder, then `DDS::inspect` as the check | `EuphDDS.hpp` reads and validates | Direction; encoder choice below |
| Animation, morph, skeleton | glTF to the records of §2.3.2 | `GltfAnimationClip`, `buildMorphTargetSet`, `buildSkinPalette`, `readInverseBindMatrices` | The accessor reader, the seams of §2.3.1 and the `SceneSkinNode` bridge | Direction; the bridge exists and the drafts of §2.3.6 are the shapes to test against, but no record is frozen yet |
| Package | outputs to a manifest/archive | `VersionedArchiveWriter`, `PackageManifest` | [`ASSET_STREAMING.md`](ASSET_STREAMING.md) §4 | Available; not a world format |
| Lip-sync / speech track | voice clip and optional text/phoneme timing to a speech track + viseme map | Euphemy `SoundFile` decode, then the analyser (amplitude first, spectral later; in-tree `Elv::Util::fft1D` or an external FFT per §3.2) | `MorphTargetSet` and the `SceneAnimation` morph-weight path; the record fields of §2.4 | Implemented (amplitude path): `Tools/VoiceAnalyser` writes `.lvis`, `AssetConverter expand-visemes` writes the `.lanim` clip |
| Material attribute requirements | a material plus a mesh to a diagnostic | `.lss` slot texCoord/feature use against `MeshData::VertexLayout` | `MaterialFeature`/`TextureSlot` map and `LteVertexFormat` already describe what both sides carry | Direction; small - turns a missing `uv1` or tangent stream from a silent wrong sample into a converter diagnostic |
| Font face | various font formats (TrueType/OpenType and other FreeType-readable inputs; bitmap fonts through the raster path) to `.wodf` | the canonical `extern/FontPacker` tool (built out-of-tree under `build/`, never linked by `Project.pro`) | `Lib/Lotte/Text/LteFontFace` (WODF v1-5), `LteShaping`, `LteTextLayout` read the output | Available now; FontPacker is the canonical producer (§3.1.2) |
| Vector graphic | SVG to `.wodi` | the canonical `extern/FontPacker` tool (built out-of-tree under `build/`, never linked by `Project.pro`) | `Lib/Lotte/VectorGraphic/LteStoredVectorImage` and the icon pipeline read the output | Available now; FontPacker is the canonical producer (§3.1.2) |
| Detail-normal bake | a detail normal map (or height field) to a reoriented (RNM) pair | the converter's tangent-space normal encoder | reoriented normal mapping is an offline operation; the runtime only blends (UDN) | Direction - only once a detail-normal slot exists (roadmap §10.1) |

The first three rows are implemented by \ref mod_assetconverter (`Tools/AssetConverter`):
`to-canonical` converts glTF/GLB or an Assimp-readable file into `<stem>.lss` and
`<stem>_<n>.lmesh`, and `to-gltf` / `to-assimp` write canonical files back. Its module
page records the lossy decisions and the still-open rows (textures as payloads, a
manifest mode, the animation records of §2.3).

#### 3.1.1 DDS: Euphemy reads, tools write

Euphemy's DDS support is a reader, and [`graphics/TEXTURE_COMPRESSION.md`](graphics/TEXTURE_COMPRESSION.md)
§5 says so deliberately: *no encoder; the tree has no BC7 or ASTC compressor and does not pretend
to. External tools produce the files.* Three host encoders were checked on this machine
(2026-12-23) against what `Euph::Media::Image::DDS::inspect` accepts:

| Tool | Observed capability | What it is good for | Verdict |
|---|---|---|---|
| `magick` (ImageMagick 7) | `DDS rw+`; an 8x8 RGB gradient converts to a 184-byte legacy-header DDS with a `DXT1` FourCC and no DX10 header | A one-step PNG/TGA to BC1 conversion when nothing else is installed | Convenient, not the shipping encoder: its format choice is coarse, and it cannot express BC5, BC6H, BC7 or an sRGB flag |
| `nvcompress` (NVIDIA Texture Tools 2.1.2) | `-bc1` to `-bc7`, `-bc1n`/`-bc1a`/`-bc3n`, `-dds10`, `-ktx`, `-srgb`, `-normal`, `-nomips`, `-mipfilter`, `-nocuda` | The shipping path: BC1-BC7, with the DX10 header for the formats the legacy header cannot name (BC6H, BC7, sRGB variants) | The encoder to call; `-srgb` and `-normal` match the format table's sRGB spellings |
| `s2tc_compress` | `-i infile.tga -o outfile.dds -t DXT1`, `DXT3` or `DXT5`, optional `-l` for `libtxc_dxtn` | BC1/BC2/BC3 only, TGA input | Small and portable; a candidate to port into Euphemy if an in-process BC1-3 encoder is ever wanted |

`nvcompress -ktx` writes **KTX1**, not KTX2, and no KTX2 writer is present in the tree or in
that tool set; Euphemy's KTX2 support is the container reader (`inspect`/`decode`) of
[`graphics/TEXTURE_COMPRESSION.md`](graphics/TEXTURE_COMPRESSION.md) §4.

What the tool does with an encoder, and what it must not do:

- Invoke it by name from PATH, with a path override in the style of `ShaderGen`'s `--dxc`, quote
  the path, report the tool version on the console, and stop on the first non-zero exit.
- Run `DDS::inspect` over the produced file and fail the conversion if the format, mip count,
  array/face/depth or payload size is not what the entry asked for. This is the reason the reader
  is worth having even though it never writes.
- Never link the encoder, never make the runtime depend on it; the converter is a host tool like
  `ShaderGen`, and the binaries are never vendored.

| Texture role | Canonical | Why |
|---|---|---|
| Base colour, roughness/metal, occlusion, emissive, decals | DDS, BC1/BC3/BC7, sRGB flag where the format has one | The GPU consumes the blocks directly, and the encoder picks the transfer function at compression time (`isSrgbFormat`) |
| Normals and single/dual-channel masks | DDS, BC5/BC4, linear | The format carries the two channels without a fake third, and the encoder's normal mode matches |
| Alpha the CPU must still read (clickable UI item, mask, colour LUT atlas) | PNG | Reading alpha from a compressed texture would need a decode path a lossless source already answers (§2.2) |
| Anything a person edits | source stays PNG/TGA; the cooked form is DDS | Authoring inputs are not the runtime format (§1) |

**Should Euphemy grow a DDS encoder?** Not now, and the three options are worth writing down:
(a) keep the external encoder and `DDS::inspect` as the validator (current direction);
(b) port the `s2tc` BC1/BC3 encoder into Euphemy when an in-process need appears (a
runtime-editable texture, a host with no external tools) — bounded, DXT1/3/5 only; (c) link
NVIDIA Texture Tools for BC6H/BC7 — heavier, and rejected. `s2tc` is the candidate for (b)
because its encode path is small and its output is already what `EuphDDS` reads. No encoder is
vendored in this revision.

**KTX2 remains a candidate, with a concrete trigger.** No KTX2 encoder is present; the reader
is container-only and the Basis transcoder is still absent. What would justify KTX2 is a
shipping need that DDS + PNG cannot express (richer mip/array/cubemap metadata than DX10's,
supercompression beyond a whole-file Zstd wrap, or a platform that consumes only KTX2); none is
present, and the choice is not a migration of the existing texture pair.

#### 3.1.2 FontPacker: the canonical font and vector tool

FontPacker is the **canonical** tool for the font/vector half of the asset pipeline and the first
concrete instance of the tooling shape in §3.1. It is a host executable, not a library the engine
links: `Project.pro` neither builds nor links it, and the build keeps its output under `build/`
(`build/fontpacker/`). The submodule under `extern/FontPacker` is therefore **tooling only**
(MIT-licensed; see §3.2).

| Canonical pair | Input | Output | Writer | Runtime reader |
|---|---|---|---|---|
| Font face | **various font formats** — TrueType/OpenType and other FreeType-readable font files, with bitmap fonts routed through the raster path | **`.wodf`** (version 5) | FontPacker (`--infont ... --outbin ...`) | `Lib/Lotte/Text/LteFontFace` + `LteShaping`/`LteTextLayout`/`LteFontAtlas` |
| Vector graphic | **SVG** | **`.wodi`** (version 1) | FontPacker (`--insvg ... --outvectorbin ...`) | `Lib/Lotte/VectorGraphic/LteStoredVectorImage` + the icon payload pipeline |

What "canonical" locks in:

- **`.wodf` is the font-face format and `.wodi` is the standalone vector-graphic format.** The
  runtime consumes those containers; a raw font file or an SVG is an authoring input to
  FontPacker, not a runtime asset format. (FontPacker can also wrap SVG as an SVG-backed face
  through `--outbin` when a single-glyph face is needed, but the canonical vector artwork is
  `.wodi`.)
- **FontPacker is the only writer of both containers.** Its `BINARY_FORMAT.md` is the
  specification; Lotte's `LteFontFace.hpp` and `LteStoredVectorImage.hpp` mirror it for reading
  (and for deterministic round-trip export). A second producer would have to follow the same
  specification and version rules.
- **The output is deterministic.** Glyph payloads and table tags are emitted in ascending order
  (code point / 4-byte tag), so re-running FontPacker on the same inputs is reproducible and a
  diff of the containers is meaningful.
- **The tool is not a runtime dependency.** It may be built at any time with qmake out-of-tree;
  the engine builds and ships without it and never parses the source font or SVG formats at
  runtime.

### 3.2 Tooling licences: Apache-2.0 engine, any-licence tools

The root `LICENSE` is the Apache License 2.0 and covers the engine libraries the project ships:
Elvavena, Euphemy, Haruka, Kaldi and its backends, Lotte and Sepha, plus the `Sandbox`,
`UnitTests` and `ShaderGen` subprojects that link them. Every dependency linked into a shipped
engine library must be compatible with Apache 2.0 — Apache-2.0, MIT, BSD, ISC, zlib, Boost and
public domain are; **GPL, AGPL and LGPL are not**. That is the runtime rule, and it does not
change here.

Tooling is different, and the difference is deliberate: a conversion or analysis tool is a
**separate host executable** that the build or the asset pipeline runs. It is not linked into
the engine and not shipped with the runtime, so it may be under any licence its author
chooses — including GPL-2.0-or-later, GPL-3.0 or LGPL — and may therefore link GPL libraries.

| Component | Licence | May link a GPL library? | Boundary |
|---|---|---|---|
| Engine libraries and runtime (`Elvavena`, `Euphemy`, `Haruka`, `Kaldi` and its backends, `Lotte`, `Sepha`) | Apache-2.0 (root `LICENSE`) | **No** | Shipped in the runtime; a GPL/AGPL/LGPL dependency is refused |
| `UnitTests`, `Sandbox`, `ShaderGen` today | Apache-2.0 (root `LICENSE`) | **No** while they link the engine libraries | Same build and same licence as the libraries |
| Vendored `extern/FontPacker` (canonical `.wodf`/`.wodi` tool) | MIT (`extern/FontPacker/LICENSE`) | Not needed; tooling only | Built out-of-tree under `build/`, never linked into an engine library; its outputs are data files |
| Vendored `extern/rhubarb-lip-sync` (the `--mode rhubarb` analyser) | MIT (`extern/rhubarb-lip-sync/LICENSE.md`), its bundled PocketSphinx/sphinxbase/flite permissive too | Not needed; tooling only | A git submodule built out-of-tree under `build/rhubarb`, run as a subprocess by `Tools/VoiceAnalyser`, never linked; not shipped with the runtime |
| A future converter, analyser or editor tool | Anything: its own `LICENSE` in its own directory or package | **Yes** — for example FFTW linked into a GPL speech analyser | Process boundary: the engine invokes it, or never talks to it at all; it produces and consumes engine file formats and is not linked with the runtime |
| External binaries the pipeline calls (`dxc`, `naga`, `magick`, `nvcompress`, `s2tc_compress`, a GPL FFT tool) | Their own | Not applicable — never linked, only run | The engine and the converter run them as subprocesses |

**The concrete case is FFTW.** The speech-analysis path for lip-sync needs a Fourier transform
(§2.4), and FFTW is the usual recommendation. `sci-libs/fftw` is **GPL-2.0-or-later**
(`equery m sci-libs/fftw`) and the FFTW project offers a paid commercial licence to users who
will not release their software under the GPL. Linking it into the engine would either be
incompatible (Apache 2.0 is incompatible with GPLv2-only), force the combined work under GPLv3
(Apache 2.0 is compatible with GPLv3, but that would relicense the engine when shipped with
FFTW), or cost a per-version commercial licence. None of those is wanted for an offline
analyser whose output is a small table of visemes. So **FFTW may be a tool dependency; the
engine's morph and animation path never sees it.** The tree's own radix-2 FFT
(`Lib/Elvavena/Util/Math/ElvFft.hpp`) covers the power-of-two case without any external library.

What the rule permits and forbids, in one place:

- **Permitted**: a GPL-licensed analyser or converter that links FFTW, reads the canonical mesh
  and surface payloads, decodes audio through Euphemy's libraries in a separate process, and
  emits canonical files. File formats are an interface, not a derivative work; the tool is not
  distributed as part of the engine.
- **Permitted**: a permissive (MIT, BSD, Apache-2.0) tool that links the engine libraries
  directly, because nothing in that combination pulls the engine under a copyleft licence.
- **Not permitted**: a GPL, AGPL or LGPL source, header or object in an engine library or in
  the runtime link line. A GPLv2-only tool must not link the Apache-2.0 engine libraries either
  (license the tool GPLv3-or-later, or invoke an Apache-2.0 helper as a separate process).
- **Not permitted**: presenting a GPL tool as Apache-2.0. It carries its own `LICENSE` and
  notice; if the tool is distributed, its source must be available under its licence, as the
  GPL requires.
- **Unchanged**: the engine must build, run and ship without any tool present (§3's
  tooling-first rule). The licence boundary is the same boundary as the runtime dependency
  boundary.

This is a policy statement, not legal advice; the compatibility statements follow the
Apache-2.0 / GPL compatibility position
(`https://www.gnu.org/licenses/license-list.html#Apache2`,
`https://www.apache.org/licenses/LICENSE-2.0`). A tool that is meant to be GPL is a separate
directory or project with its own `LICENSE`; the root `LICENSE` does not cover it.

## 4. Longer-term ecosystem direction

> **Caveat.** The items below are directional and explicitly speculative. They are **to be
> interpreted in spirit, rather than letter**; none is an API, a schedule or a promise in this
> revision.

| Item | Intended direction | Current status |
|---|---|---|
| WasmJIT | Integrate WasmJIT into the project; Lotte and Euphemy are already dependencies of WasmJIT, so the relationship is convergence rather than a new runtime stack | Imported as the top-level `WasmJIT/` module (backend-neutral core, GNU LibJIT/SLJIT/AsmJit backends, managed tools and test harness); it is not yet wired into the Sandbox runtime |
| Sandbox scripting | Use QuickJS as the Sandbox JavaScript runtime, with WasmJIT as the longer-term WebAssembly host | The former SpiderMonkey embedding has been replaced by QuickJS; the current TypeScript/native-ES-module sandbox is documented in [`SCRIPTING.md`](SCRIPTING.md) and `Sandbox/README.md`. WasmJIT is present as a module, and a Wasm/WasmJIT host swap is still future work |
| Asset tooling | Build the conversion tooling described in §3; it is the preferred home for glTF/Assimp and similar source formats | FontPacker is the canonical font/vector tool (`.wodf`/`.wodi`, §3.1.2) and `Tools/AssetConverter` (\ref mod_assetconverter) implements the tool skeleton and the mesh and material stages of §3.1 in both directions; the animation, morph, skeleton, lip-sync and texture stages remain directions, each with its status in §3.1 |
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
| Engine font face | `.wodf` | FontPacker version 5 container; Lotte `Text/LteFontFace` reads/exports it; canonical input is a font file (various font formats) |
| Engine vector graphic | `.wodi` | FontPacker version 1 container; Lotte `VectorGraphic/LteStoredVectorImage` reads it; canonical input is SVG |
| Font/vector tooling | `extern/FontPacker` (submodule) | Canonical writer of `.wodf`/`.wodi`; tooling only, built out-of-tree under `build/`, never linked by `Project.pro` |
| Shaders | HLSL/WGSL sources → SPIR-V modules | `ShaderGen` offline toolchain; embedded in `libLotte.so`; no runtime compiler |
| Textures | PNG, JPEG, TGA, DDS, WebP, GIF decode, KTX2 container | Euphemy codecs and runtime compatibility; canonical cooked preference DDS + PNG, KTX2 candidate |
| Binary format rules | the shape every new payload follows | [`BINARY_FORMATS.md`](BINARY_FORMATS.md); a record on a `Device`, a big-endian `DataStream`, no compression flag |
| Engine package archive | `.epak` (implemented, `major = 1`) | the generic chunk container of [`ASSET_STREAMING.md`](ASSET_STREAMING.md) §4: Zstd chunks, an embedded `ElvVersionedArchive` manifest, a TOC and a footer, mounted by a `PHYSFS_Archiver`; the one place a chunk codec may be named |
| Draft engine payloads | Animations, morphs, skeletons, lip-sync tracks (`.lmorph`, `.lskel`, `.lskin`, `.lanim`, `.lvis`, text `.lvmap` — §2.3.6) and other engine concepts | Model seams exist; the record fields are in §2.3 and §2.4 and the drafts in §2.3.6, the bytes deliberately not frozen, and no code reads a draft suffix |
| Scripting and UI data | TypeScript/JavaScript, JSON/XML/theme data, future Wasm; a textual `.lgui` floated for the control data of §4 | Sandbox/`Lotte::Gui` direction; no new schema in this note (§2.3.6) |
| World/scene data | Game-owned world data, renderer runtime payloads, scene graph | No core `WorldData` format; scene graph serialization deliberately deferred in [`ASSET_STREAMING.md`](ASSET_STREAMING.md) |

The arc words are **File Formats**: each new format needs an owner, a version, a conversion
path and a concrete consumer. There is no single universal container for all of them. The
existing archive/package and device-composition layers are the common substrate; a new format
should add a payload definition, not a second runtime. The byte-level rules that definition
follows are in [`BINARY_FORMATS.md`](BINARY_FORMATS.md); §2.3 is the field list for the next
one.

## 6. Open questions

| Question | Current state |
|---|---|
| What are the canonical font and vector formats, and who produces them? | Locked: **`.wodf`** for font faces (canonical input: various font formats) and **`.wodi`** for standalone vector graphics (canonical input: SVG), both written by the canonical **FontPacker** tool under `extern/FontPacker` and read by Lotte (§2, §3.1.2) |
| What are the canonical file formats for animations, morphs and skeletons? | The field list is settled in §2.3.2 and three reviews' drafts are in §2.3.6 (`.lmorph` `LMRF`, `.lskel` `LSKL`, `.lskin` `LSKN`, `.lanim` `LANM`); no extension, magic or byte layout is frozen. The reviews close the baking of cubic tangents, the weight range, anchors and parent order (§2.3.5), and the joint-to-palette playback bridge landed as `Scene::SceneSkinNode` (a glTF rig animates in the Sandbox); what remains is a writer and a reader for the records, the morph-set scope, sparse-or-dense deltas, the inverse-bind width, and the skinned GPU draw for a textured material |
| Who owns a skin: the master skeleton, the mesh, or a separate record? | The master skeleton owns the names and hierarchy; a skin is its own record owning the ordered local joint list (an array of master joint names) and the per-joint inverse bind matrices; the mesh keeps only `JOINTS_0`/`WEIGHTS_0`; the draw pairs mesh and skin. The standards agree — glTF `skins` + `node.skin`, USD `SkelBindingAPI`, Unreal's shared `Skeleton` with per-mesh `SkeletalMesh` weights — and the rejected shapes are listed in §2.3.2 |
| DDS + PNG or KTX2 as the canonical texture pair? | DDS + PNG confirmed for the first cut: PNG through Euphemy, DDS through an external encoder (`nvcompress` for BC1-BC7/DX10, `magick` for a quick BC1, `s2tc_compress` for BC1-3) validated by `DDS::inspect`. KTX2 stays a candidate: no KTX2 or Basis encoder is present, and the reader is container-only (§3.1.1) |
| Which encoder writes the canonical DDS, and does Euphemy ever encode one? | External host tools now, chosen per format family; a port of `s2tc`'s BC1-3 encoder is the bounded in-process option if a need appears; no encoder is vendored or linked (§3.1.1) |
| When do glTF and Assimp leave the runtime, and do plugins keep them? | Tooling-first path is preferred; runtime plugins remain a valid optional seam; no removal schedule is frozen |
| Should a scene graph be serialisable? | Deliberately deferred; see `ASSET_STREAMING.md` and the scene-graph boundary there |
| How far does `DELEGATION.md` extend to JavaScript/Wasm, and what control-data format accompanies a Qt editor? | Documented as a direction only; the bounded version is the JS/Wasm delegation mapping plus an editable control-data format, while the VB-like Wasm target remains speculative |
| Where does tooling live relative to the engine? | Outside the runtime libraries; it should emit the canonical files and reuse engine data definitions/validators without becoming a runtime dependency |
| Where does lip-sync data come from, and in what form? | A speech (viseme) track plus a per-face viseme map (§2.4), expanded to an ordinary `MorphWeights` clip; no file is frozen. The 2026-12-24 reviews draft the pair as `.lvis` (binary track) and `.lvmap` (text map) in §2.3.6, with provenance outside the file. The analyser is a tool and the audio is decoded by Euphemy and played by Haruka |
| How does a model say which mesh uses which material, skin and morph set? | Open: a named *model binding* as tagged fields in the existing package/archive layer, with no transforms, so it does not become a scene format (§2.3.6). Today the pairing is the draw's (glTF `node.skin`) or game/scene data ([`ASSET_STREAMING.md`](ASSET_STREAMING.md) §2) |
| May a tool depend on a GPL library, and may the engine? | Tools: yes, process-separated and any licence, FFTW included; engine: no GPL/AGPL/LGPL dependency, Apache-2.0 stays the runtime licence (§3.2) |


## 7. Deliberately not decided here

- No frozen extensions, magic numbers or byte layouts for animations, morphs, skeletons,
  lip-sync tracks or scenes: §2.3.6's `.lskel`, `.lskin`, `.lmorph`, `.lanim`, `.lvis` and
  `.lvmap` are drafts proposed for review, §2.3's and §2.4's record fields are a study, and no
  code reads a draft suffix. The only canonical extensions are `.lmesh`, `.lss`, `.wodf` and
  `.wodi`.
- No new font or standalone-vector container beyond the locked `.wodf`/`.wodi` pair and no
  runtime parser for raw font files or SVG; those formats are inputs to FontPacker, not runtime
  assets (§2, §3.1.2).
- No lip-sync analyser, viseme vocabulary or speech-track engine type in this note; §2.4 is a
  field study and the analyser is a tool.
- No licence change: the engine libraries stay Apache-2.0 and link no GPL/AGPL/LGPL; §3.2 is a
  tooling policy, not a relicensing of the runtime.
- No encoder in Euphemy and no change to its image codecs; PNG/JPEG/TGA/DDS/WebP/GIF/KTX2
  compatibility stays, the converter calls host encoders and validates with `DDS::inspect`.
- No new converter stage in this note: `Tools/AssetConverter` (\ref mod_assetconverter) exists
  and implements the mesh and material stages of §3.1, while the animation, morph, skeleton,
  lip-sync and texture rows are still directions and this note adds no code to them.
- No Sandbox Wasm/WasmJIT host integration, no Qt editor implementation in this note, and no
  change to the now-current QuickJS embedding; the `WasmJIT/` module itself is imported
  separately.
- No world format, cell partition, gameplay entity or save-game format; those remain game-owned
  per [`ASSET_STREAMING.md`](ASSET_STREAMING.md).
- No new streaming runtime, GPU upload queue or universal asset container beside the existing
  `EuphAssetRuntime`, `GpuAssetStreamer` and archive/package layers. The `.epak` of
  [`ASSET_STREAMING.md`](ASSET_STREAMING.md) §4 is that archive layer's chunk container, not a
  second container beside it, and this note adds no code to it.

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
- FontPacker (`extern/FontPacker`, <https://github.com/Metalhead33-Foundation/FontPacker>) — the
  canonical `.wodf`/`.wodi` tool; its `BINARY_FORMAT.md` owns the container specification.
- [`BINARY_FORMATS.md`](BINARY_FORMATS.md) — the byte-level rules a new engine-owned payload
  follows: device, stream, endianness, versioning, compression and tests.
- [`graphics/SHADERS.md`](graphics/SHADERS.md),
  [`graphics/OFFLINE_SHADERS.md`](graphics/OFFLINE_SHADERS.md) — the offline-compilation
  precedent for tooling-first transformation.
- `Tools/ShaderGen/ShaderGen.cpp` — the host-tool precedent the converter roadmap follows (manifest,
  external compiler on PATH, version report, non-zero on first failure).
- [`SCRIPTING.md`](SCRIPTING.md) — the current Sandbox TypeScript/native-ES-module runtime and its
  QuickJS embedding.
- [`gui/DELEGATION.md`](gui/DELEGATION.md) — the control/model delegation seam and its
  Wasm/QuickJS direction.
- `Lib/Lotte/GFX/LteMeshFormat.hpp`, `Lib/Lotte/Material/LteSurfaceScript.hpp` — the existing canonical
  mesh and surface-script model.
- `Lib/Lotte/GFX/LteSkinPalette.hpp`, `Lib/Lotte/GFX/LteMorphTarget.hpp`, `Lib/Lotte/GFX/LteMorphUpload.hpp`,
  `Lib/Lotte/Scene/LteSceneAnimation.hpp`, `Lib/Lotte/Asset/LteAnimationMetadata.hpp` — the skeleton,
  morph and animation seams §2.3 inventories.
- `Lib/Lotte/Scene/LteSceneSkin.hpp` — the joint-to-palette playback bridge (`SceneSkinNode`): the
  joints in `JOINTS_0` order, their inverse bind matrices and the `jointWorld * inverseBind`
  composition, recomposed whenever an animated joint moved.
- `Lib/Lotte/Scene/LteScenePhysics.hpp` — the embedder physics seam that keeps Havok-style skeleton
  data out of an engine payload.
- `Lib/Lotte/Material/LteProbeGrid.hpp` — `IrradianceProbeGrid`, the renderer payload that
  [`ASSET_STREAMING.md`](ASSET_STREAMING.md) §7 and §2.3.6 name as the first codec candidate.
- `Lib/Lotte/Asset/LteAssimpMesh.hpp` — the Assimp per-mesh `aiBone` bridge, the name-keyed
  mesh-side binding precedent of §2.3.2.
- Khronos, *glTF 2.0 Specification* §3.7.3 (Skins) and its `skin`/`node` schemas (joints,
  inverse bind matrices, `node.skin`) — <https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html>,
  `specification/2.0/schema/skin.schema.json`.
- Pixar, *UsdSkel* — `Skeleton` (`joints`, `jointNames`, `bindTransforms`, `restTransforms`),
  `SkelBindingAPI` (`skel:skeleton`, `skel:joints`, `jointIndices`) and `SkelAnimation` —
  <https://openusd.org/release/api/usd_skel_page_front.html>.
- Epic Games, *Skeletons in Unreal Engine* — the shared `Skeleton` asset, its bone subset view
  and the compatible-skeleton rules — <https://dev.epicgames.com/documentation/en-us/unreal-engine/skeletons-in-unreal-engine>.
- Blender Manual, *Armature Modifier* — vertex groups matched to bones by name —
  <https://docs.blender.org/manual/en/latest/modeling/modifiers/deform/armature.html>.
- `Lib/Euphemy/Media/Audio/EuphSoundFile.hpp` — the libsndfile-backed audio decode a lip-sync
  analyser reuses; the record keeps the audio asset by name, not the samples.
- `Lib/Elvavena/Util/Math/ElvFft.hpp` — the in-tree radix-2 FFT (§2.4, §3.2) that lets the analyser
  avoid an external FFT for power-of-two frames.
- `LICENSE` — the Apache License 2.0 the engine libraries carry; §3.2's runtime rule.
- FFTW — <https://www.fftw.org/> — GPL-2.0-or-later with a commercial alternative; the concrete
  GPL-in-tooling case of §3.2.
- GNU licence list, Apache 2.0 and GPL compatibility —
  <https://www.gnu.org/licenses/license-list.html#Apache2>.
- `Lib/Euphemy/Media/Image/EuphDDS.hpp`, `EuphKTX2.hpp`, `EuphPNG.hpp` — the texture containers and
  codecs the canonical texture choices must fit.

