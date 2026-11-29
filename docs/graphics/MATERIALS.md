# Materials, surface scripts and glTF {#doc_materials}

*One material model, two border dialects, and the divergences each of them records*

Status: design note (revision 1 - 2026-11-29). It owns the unified material description,
the Lotte surface script dialect and its divergence from Quake, the glTF 2.0 import and
the dependency decision that currently keeps it switched off, the glTF 1.0 up-conversion
plan, and the deferred animation/skin plan. The API reference is the headers
([`LteMaterialModel.hpp`](../../Lotte/Material/LteMaterialModel.hpp),
[`LteSurfaceScript.hpp`](../../Lotte/Material/LteSurfaceScript.hpp),
[`LteGltfIO.hpp`](../../Lotte/Asset/LteGltfIO.hpp)); the module page
([`mod_lotte`](../modules/index.md)) lists what exists and what is a TODO.

## 1. One model, two dialects

Lotte has exactly one material description, and both file formats are *border* dialects
that produce it:

```text
glTF 2.0 JSON/GLB ──► LteGltfIO ──┐
                                  ├──► Lotte::Material::MaterialDescription ──► pipeline cache,
.lss surface script ──► LteSurfaceScript ──┘                                   bindings, draw state
```

Two material systems would mean two answers to "what is the blend state of this draw",
and the first bug would be a mesh that looks different depending on which loader produced
its material. The rule is [`PROCEDURAL.md`](../PROCEDURAL.md) §1 applied to assets: **a
string exists at the file boundary, a struct and an enum exist everywhere else.** Nothing
downstream sees a JSON object, a `values` dictionary or a script line.

The model has three layers, and they are separate because they answer different questions:

| Layer | Contents | Who fills it |
|---|---|---|
| **Appearance** | base colour, metalness, roughness, emissive, normal/occlusion scale | glTF's metallic-roughness model; a script fills what it can and leaves the rest |
| **Binding** | one `TextureBinding` per `TextureSlot`, one `SamplerDescription` | the importer |
| **State** | `RenderState`: cull, depth, blend, alpha test, colour write, queue | `resolveRenderState()` derives it from `alphaMode`/`doubleSided`; a script overrides fields |

The split is what makes a pipeline cache possible: a shader reads the appearance, the
resource layer uploads the bindings, and the pipeline cache keys on the state. A material
that only changes its blend mode must not invalidate a pipeline that differs in nothing
else, and a material with no script at all still gets a complete, deterministic state.

Stages (`std::vector<MaterialStage>`) are in the model although glTF never needs more than
one, because the *other* dialect does: an additive glow over a base pass is two passes, and
that is the single most common Quake-era material idiom. A glTF material fills stage 0 and
stops; a script fills as many as it wrote, in draw order.

## 2. Why a surface script exists at all

glTF describes a *physically based surface* completely and a *game surface* not at all:

- it has no way to say "this is flesh, footsteps are squishy" (`surfaceParm` flags);
- it has no multi-pass surface (base pass plus glow plus decal overlay);
- it has no per-surface depth or blend policy beyond `alphaMode`;
- and it has no vocabulary for the state a legacy asset already carries, which is exactly
  the state a converted Quake map needs.

Physically based rendering does not remove that need; it moves it from the renderer to the
tooling. A surface script is the compact text form of the parts glTF leaves to the engine.

**The rebranding matters.** In this tree "shader" already means a SPIR-V module
([`SHADERS.md`](SHADERS.md)), so the Quake word would be actively misleading: a surface
script is not a shader, it is the description of a *surface* - which textures it draws, in
how many passes, with which state, and which flags the game logic attaches to it. Hence
*surface script* and the `.lss` extension.

## 3. The dialect

Line oriented, like every Quake-era material file: one directive per line, `{` and `}` on
their own lines or after the opener, `//` to end of line, tokens separated by whitespace,
commas or semicolons (so a Call of Duty style `Add, InvDestAlpha, One;` and a Quake style
`one one` parse identically). A double-quoted token keeps its spaces and loses its quotes -
that is how a texture path with a space survives.

```text
textures/sfx/cloudshadow
{
    surfaceParm noMarks
    cull none
    blend additive            // or: blendFunc one one
    depthWrite off
    queue transparent 3       // queue name, then a bias inside it
    stage
    {
        texture "textures/sfx/cloudshadow.tga"
        uvMod scroll 0.05 0
        colourGen wave sine 0.6 0.4 0 0.5
    }
}
```

Surface directives:

| Directive | Meaning |
|---|---|
| `surfaceParm <flag>` | ORs one `SurfaceFlag` into the surface's flag mask |
| `cull <back\|front\|none\|both>` | `Kld::CullMode` |
| `depthTest <op\|on\|off>`, `depthWrite <on\|off>` | depth state |
| `alphaTest <op> [ref]` | alpha cut-out (`CompareOp` plus reference) |
| `blend <preset>` / `blendFunc <op>? <src> <dst> [<srcA> <dstA>]` | blend state |
| `queue <name> [bias]` | `RenderQueue` plus a signed ordering bias |
| `polygonOffset <factor> <units>` | decal and z-fighting surfaces |
| `fog <on\|off>` | whether fog applies |
| `editorImage "<path>"` | tool-only preview; never loaded by the renderer |
| `stage { ... }` | one rendering pass |

Stage directives:

| Directive | Meaning |
|---|---|
| `texture "<path>"` | the pass's texture (a script-local path, see §3.1) |
| `textureAnimation "<a>" "<b>" ... <fps>` | a frame sequence and its rate |
| `uvSource <base\|lightmap\|environment>` | which coordinates the pass samples |
| `uvMod <scroll\|scale\|rotate\|stretch\|turbulent> <args>` | ordered UV modifications |
| `colourGen <identity\|vertex\|exact r g b\|wave ...>` | per-pass colour |
| `alphaGen <identity\|vertex\|constant a\|wave ...>` | per-pass alpha |
| `deform <wave\|normal\|bulge\|move\|autoSprite> <args>` | vertex displacement |
| `blend ...`, `depthWrite ...` | per-pass overrides of the surface state |

A waveform is `<kind> <base> <amplitude> <phase> <frequency>`, with the trailing numbers
optional, and the literal word `wave` may precede it. The four kinds are Euphemy's
(`sine`, `triangle`, `sawtooth`, `square`) - the same enum the procedural recipes use, so a
script's wave and a stripe recipe name one function, not two.

### 3.1 Texture paths, not texture names

The dialect names textures by *path*; the model binds them by *index*. A script therefore
carries a small string table (`SurfaceScript::texturePaths`) and its stages index into it.
`resolveTexturePaths()` maps those indices through a caller-supplied lookup, which is the
step where a script meets an asset's texture table. Nothing in the model holds a path, so a
shipped material carries no file system knowledge.

### 3.2 Diagnostics instead of refusal

A malformed line is reported with its line number and skipped; the rest of the file still
parses. One typo in a hand-written material file must not make the other twenty surfaces
disappear - but it must not pass silently either, which is why `parse()` returns false and
the diagnostics accumulate. `ScriptParseOptions::strict` stops at the first problem for a
converter that would rather fail fast.

## 4. Divergence from Quake 3 and Call of Duty

The dialect is *Quake-shaped*, not Quake. What was kept, what changed, and what was
dropped - each with the reason, because "we changed it" without a reason is how a format
becomes folklore:

| Quake concept | Here | Why |
|---|---|---|
| `surfaceparm <flag>` | `surfaceParm`, same vocabulary (32 flags) | The only part of the legacy format that has no PBR equivalent at all; it is game data, not rendering state |
| `map` / `clampmap` | `texture` | One word for one thing. The clamp distinction moved to the material's sampler, because a sampler is a per-material object now, not a per-stage GL texture object |
| `blendfunc <a> <b>` | `blendFunc [op] <a> <b> [<c> <d>]` | Kaldi takes separate colour and alpha factors and separate ops, so the dialect can express what the hardware does; `Add, InvDestAlpha, One` (Call of Duty) parses too |
| `blendfunc blend/add/filter` | `blend alpha/additive/filter` presets | Named presets are the readable form; the raw factors remain available |
| `sort <magic>` | `queue <name> [bias]` | Quake's fixed sort numbers encoded engine internals. A named queue plus a bias says what the material wants and lets the renderer decide where that lands |
| `tcMod scroll/scale/rotate/stretch/turbulent` | `uvMod`, same five | The idea survived; the name is `uv` because it modifies UVs, not texture coordinates of a fixed-function unit |
| `rgbGen` / `alphaGen` (`identity`, `vertex`, `wave`, `exact`, `const`) | `colourGen` / `alphaGen` | Collected spelling: one colour, so `colourGen` |
| `deformVertexes wave/normal/bulge/move/autosprite` | `deform`, same five | Kept: they are the cheap animation vocabulary that a shader-based renderer still wants for sprites and banners |
| `animMap <fps> <frames>` | `textureAnimation <frames> <fps>` | Same thing, one order. Both orders parse, because both exist in the wild |
| `qer_editorimage` | `editorImage` | Tooling only; kept because a converter needs somewhere to put it |
| `gl_*` extensions, `nopicmip`, `nomipmaps`, `tessSize`, `surfaceSprite`, `entityMergable` | **dropped** | OpenGL 1.x extensions and engine hints for a fixed-function pipeline. `nopicmip` is a property of the texture asset now, `entityMergable` is what the batching key decides |
| `q3map_*` directives | **dropped** | Map *compiler* directives (light, lightmap scale, terrain...). They are not runtime data at all; a map converter writes them to its own settings |
| `videomap`, `tcGen environment` cubemap | **dropped as written**, `uvSource environment` exists | A shader samples a reflection; a `videomap` played a video through texture units. The environment *source* is the honest equivalent and is implemented as a UV source, not as the GL1 cubemap hack |
| `lightmap` stage, `fogparms`, `skyparms`, `portal` | **state only, machinery deferred** | The model can express "this pass samples the light map" and "this surface is a portal", but there is no light-map pass, no sky renderer and no portal renderer yet. Recording the vocabulary without pretending to implement it is the point |
| `deformVertexes autosprite2` | **dropped** | Camera-aligned quads along the view axis; `autoSprite` covers the case that matters |

Two deliberate *additions*: `depthTest`/`depthWrite`/`alphaTest` are surface-level, not
global, because a material that cannot state its own depth policy forces every caller to
special-case it; and `polygonOffset` is a material property because decals are materials.

## 5. glTF 2.0: what the importer does

The mapping is the definition, and it lives next to the conversion
([`LteGltfIO.cpp`](../../Lotte/Asset/LteGltfIO.cpp)) as well as here:

| glTF | Lotte |
|---|---|
| `alphaMode` | `AlphaMode`; `mask` enables the alpha test, `blend` enables alpha blending and disables depth writes |
| `alphaCutoff` | `AlphaTestState::reference` |
| `doubleSided` | `Kld::CullMode::NoCulling` (otherwise `Back`) |
| `pbrMetallicRoughness` factors and its two textures | appearance and `BaseColour`/`MetallicRoughness` bindings |
| `normalTexture.scale`, `occlusionTexture.strength` | `TextureBinding::factor` |
| `emissiveFactor`, `KHR_materials_emissive_strength` | `emissiveFactor`, `emissiveStrength` |
| `KHR_materials_unlit` | `unlit` |
| `KHR_texture_transform` | `UvTransform` on the binding |
| `KHR_materials_pbrSpecularGlossiness` | approximated: diffuse becomes base colour, glossiness becomes `1 - roughness`, metalness `0`. The extension is archived and the approximation is recorded, not hidden |
| accessors, buffer views | `GltfAccessor`: shape, component, count, normalisation, buffer view, offset, and the declared bounds |
| primitive attributes | `VertexStream` with `VertexSemantic` and a set index; an unknown name keeps its spelling in `VertexStream::name` |
| nodes, cameras, skins, scenes | `GltfNode` (TRS, children, mesh/camera/skin), `GltfCamera`, `GltfSkin`, `GltfScene` |
| images and textures | `GltfImage` (buffer view, file, or an embedded URI that is not retained) and `GltfTexture`; **bytes are never decoded here** |
| animations | `GltfAnimationSummary` only - see §7 |

Two limitations are recorded rather than papered over. **One sampler per material**, where
glTF allows one per texture: the material takes the sampler of its first bound texture, and
a material whose normal map and base colour disagree already has a `KHR_texture_transform`
problem worth fixing in the asset. And **one sampler description, not one per coordinate
set**, for the same reason.

Document indices are preserved everywhere: a message that names material 7 still names
material 7 after the import, which matters when the log line and the file are compared.

## 6. The dependency, and glTF 1.0

### 6.1 fastgltf is installed, measured, and switched off

The importer is written against [fastgltf](https://github.com/spnda/fastgltf) 1.0.1 instead
of a hand-written parser, because the parser was never the interesting part: the *model* is,
and a spec-complete reader already exists. But fastgltf is not lean, and it is not
self-contained:

| Component | Version installed | Note |
|---|---|---|
| `libfastgltf.a` | 1.0.1 | 10.6 MB static archive, installed as a CMake package |
| `simdjson` | 5.3.0 | fastgltf's floor is 5.3.0; found through `pkg-config` |
| `simdutf` | 9.3.3 | floor 9.3.3; found through `pkg-config` |

Three link-time dependencies for one asset loader in a graphics library is a decision that
has been **deferred indefinitely**, so the importer is an opt-in switch rather than a fact of
the build:

```bash
qmake Lotte.pro GLTF=1          # then build as usual
qmake UnitTests.pro GLTF=1      # the [gltf] cases follow the same switch
```

With the switch off, `Lotte.pro` does not mention fastgltf, simdjson or simdutf, and
`libLotte.so` contains no glTF code at all - the header stays (it is documented API), the
translation unit does not. With it on, both the library and the suite compile against the
installed archive, and the importer's 94 assertions pass. The switch exists because the
importer is *finished*: turning it on must be one word, not a port.

The public header never names a fastgltf type. That was the condition for writing against it
at all: a future replacement - our own reader, a different library, or a build-time
converter that emits our own binary format - changes one translation unit.

### 6.2 glTF 1.0 is detected and refused by name

1.0 is a different material model, not a dialect of 2.0: it describes materials as a
`technique` (a named list of parameters and render passes) plus a `values` dictionary of
uniforms, with `KHR_materials_common` for PBR-ish parameters. fastgltf - like every current
loader - refuses it, and the importer turns that refusal into a status
(`GltfImportStatus::UnsupportedVersion`) with a message that names the version and this
section.

The up-conversion table is written down so that a converter is a mechanical job later:

| glTF 1.0 | This model |
|---|---|
| `materials[].values.diffuse` (or `KHR_materials_common.values.diffuse`) | `baseColourFactor`, `metallicFactor = 0` |
| `values.specular` / `KHR_materials_common.values.specular` | folded into `metallicFactor` by the approximation §5 records for `pbrSpecularGlossiness` |
| `values.emission` | `emissiveFactor` |
| `values.transparency` | `AlphaMode::Blend` with `baseColourFactor.a` |
| `materials[].technique` render passes | one `MaterialStage` per pass; the states map as in §4 |
| `meshes[].primitives[].attributes` / `indices` | unchanged in shape; the same `VertexStream`/accessor conversion |
| `scenes`, `nodes`, `cameras`, `skins`, `animations` | the same shape as 2.0, so the same structs |

The missing piece is a JSON reader, and that is precisely the dependency question above: 1.0
conversion has to *look* at a document fastgltf will not parse, and writing a JSON reader
into this library to serve one legacy version is the reinvention the tree avoids. Until the
dependency question is answered, 1.0 stays a named refusal plus this table - which is better
than a half-converter that silently drops a technique.

## 7. Animations and skins: deferred, with a plan

The importer records that an asset *has* animations (`GltfAnimationSummary`: name, channel
count, sampler count) and stops. The reason is scope, not doubt: keyframe and skeletal
animation are geometry concerns and need the mesh builder, the joint palette and the frame
graph's per-frame updates to exist first. The plan, so that the deferral stays a decision:

- **Hard skinning only.** Four influences per vertex, weights normalised at import. Soft
  skinning is not a feature this engine will carry: it buys nothing a rigid palette does not,
  and it costs a second bone transform per joint.
- **The joint palette is a device-side buffer.** First choice is an SSBO indexed by joint id,
  which every backend has; the fallback for a device without storage buffers is a
  frequently-updated float texture, one matrix per texel row. The "96 bits" question -
  storing a quaternion plus translation in three 32-bit lanes and rebuilding the matrix in
  the vertex shader - is a *bandwidth* decision, deferred until a palette exists to measure;
  the model does not commit to a representation.
- **Keyframes are baked.** glTF's `LINEAR`, `STEP` and `CUBICSPLINE` channels become one flat
  sampler table per animation (times plus values, strides included), uploaded once and read
  by the same shader that skins. An animated node's TRS then replaces the static TRS the
  importer stored - `GltfNode` already carries it.
- **What must exist first:** the mesh builder that turns `GltfAccessor` metadata into vertex
  and index buffers with `Kld::VertexDescriptor`s, and a frame-graph pass that updates the
  palette before the skinned draws.

## 8. Instancing and batching

`EXT_mesh_gpu_instancing` is a node extension, so the importer reports it per node
(`GltfNode::instanced`) and leaves the data as accessor metadata like every other attribute.
Two renderer strategies are planned and neither is implemented yet:

- **Instanced rendering**: one draw per (mesh, material) with
  `MeshDrawRange::instanceCount` and the per-instance TRS from a dedicated buffer.
- **Batching**: primitives sharing a material and a vertex layout are merged into one buffer;
  the batch key is (material index, layout, topology), and `MeshDrawRange` records where each
  original primitive ended up.

The importer's part in both is done: document indices stay intact so the builder can group by
them.

## 9. What is tested

| Suite | Covers |
|---|---|
| `SurfaceScriptTests.cpp` | every surface and stage directive, the Quake aliases and their switch, diagnostic line numbers, recovery, the writer's round trip, script-to-material conversion, texture path resolution, and the enum name tables |
| `GltfIOTests.cpp` (opt-in) | material conversion and resolved state, sampler mapping, accessor metadata, primitive semantics, camera/node/skin/scene conversion, animation summaries, the 1.0 refusal, empty and malformed input, and a GLB container matching its JSON |

The glTF cases compile only with `GLTF=1`, because their symbols live in an opt-in
translation unit; the surface-script cases always run, because the dialect has no dependency.

## References

- [glTF 2.0 specification](https://github.com/KhronosGroup/glTF/tree/main/specification/2.0)
  and its [schema](https://github.com/KhronosGroup/glTF/tree/main/specification/2.0/schema) -
  the oracle for the material, geometry, camera and scene vocabulary.
- [fastgltf](https://github.com/spnda/fastgltf) - the reader behind the opt-in importer.
- [Quake 3 shader manual](https://graphics.stanford.edu/courses/cs448-00-spring/q3ashader_manual.pdf) -
  the dialect this one is a rebranding of; §4 is the difference list.
- [`LteMaterialModel.hpp`](../../Lotte/Material/LteMaterialModel.hpp) - the model these notes
  describe.
- [`LteSurfaceScript.hpp`](../../Lotte/Material/LteSurfaceScript.hpp) and
  [`LteGltfIO.hpp`](../../Lotte/Asset/LteGltfIO.hpp) - the two dialects' APIs.
- [`PROCEDURAL.md`](../PROCEDURAL.md) §1 - the "structs and enums, not JSON" rule the
  importers obey.
- [`SHADERS.md`](SHADERS.md) - why the word "shader" is taken.




