# Materials {#doc_materials}

*One material model, three border dialects (glTF, Assimp, the Quake-style surface script),
and the divergences each of them records*

Status: design note (revision 2 — 2026-12-15). It owns the unified material description,
the Lotte surface script dialect and its divergence from Quake, the glTF 2.0 import and
the dependency decision that currently keeps it switched off, the glTF 1.0 up-conversion
plan, the full glTF PBR core/extension coverage matrix, and the animation/skin plan. The API
reference is the headers
([`LteMaterialModel.hpp`](../../Lotte/Material/LteMaterialModel.hpp),
[`LteSurfaceScript.hpp`](../../Lotte/Material/LteSurfaceScript.hpp),
[`LteGltfIO.hpp`](../../Lotte/Asset/LteGltfIO.hpp)); the module page
([`mod_lotte`](../modules/index.md)) lists what exists and what is a TODO.

## 1. One model, three dialects

Lotte has exactly one material description, and all three inputs are *border* dialects that
produce it:

```text
glTF 2.0 JSON/GLB ──► LteGltfIO ──┐
                                  │
Assimp aiMaterial ──► LteAssimpMaterial ──┤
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
| **Appearance** | base colour, metalness, roughness, emissive, normal/occlusion scale, plus the legacy Phong surface fields | glTF's metallic-roughness model; Assimp's legacy colours/shininess; a script fills what it can and leaves the rest |
| **Binding** | one `TextureBinding` per `TextureSlot`, one `SamplerDescription`, plus stacked layers | the importer or script |
| **State** | `RenderState`: cull, depth, blend, alpha test, colour write, queue, wireframe | `resolveRenderState()` derives it from `alphaMode`/`doubleSided`; Assimp maps its blend flags; a script overrides fields |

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
| `depthTest <op\|on\|off> [op]`, `depthWrite <on\|off>` | depth state (`depthTest off <op>` preserves the comparison while disabled) |
| `alphaTest <op> [ref]`, `alphaTest off [op [ref]]` | alpha cut-out (`CompareOp` plus reference; `off` preserves authored values while disabled) |
| `blend <preset>` / `blendFunc <op>? <src> <dst> [<srcA> <dstA>]` | blend state |
| `queue <name> [bias]` | `RenderQueue` plus a signed ordering bias |
| `polygonOffset <factor> <units>` | decal and z-fighting surfaces |
| `fog <on\|off>` | whether fog applies |
| `sampler <filter> <wrapS> [wrapT] [wrapR [maxAnisotropy [lodBias]]]` | the sampler every stage uses unless it states its own |
| `opacity <a>` | alias for the base-colour alpha (`baseColour ... a`) |
| `ambient <r> <g> <b>` | legacy ambient colour (`AI_MATKEY_COLOR_AMBIENT`) |
| `specularColour <r> <g> <b>` | legacy Phong/Blinn specular colour (`AI_MATKEY_COLOR_SPECULAR`) |
| `transparent <r> <g> <b>` / `reflective <r> <g> <b>` | legacy transparent/reflective colours |
| `reflectivity <f>` | legacy reflectivity scale |
| `shininess <f>`, `shininessStrength <f>` | legacy Phong exponent and specular multiplier |
| `shadingModel <flat\|gouraud\|phong\|blinn\|toon\|orenNayar\|minnaert\|cookTorrance\|unlit\|fresnel\|pbr>` | shading model the surface was authored for |
| `wireframe <on\|off>` | rasterise as wireframe (`RenderState::wireframe`) |
| `colourWriteMask <0..15>` | the four `Kld::COLOR_WRITE_*` write bits (`0x0f` is all) |
| `scatter <strength> [<r> <g> <b> [<anisotropy>]]` | `KHR_materials_scatter` thin-surface multiscatter tint |
| `detail "<path>" <scale> [<strength>]` | the tiling detail multiplier over the base colour: fills `TextureSlot::Detail` and `detailScale`/`detailStrength` (`strength` defaults to `0.5`, clamped to `[0, 1]`; `scale` must be positive). The canonical writer emits the path here and adds a `textureSlot detail { ... }` block only when the binding carries extra metadata |
| `editorImage "<path>"` | tool-only preview; never loaded by the renderer |
| `stage { ... }` | one rendering pass |

Stage directives:

| Directive | Meaning |
|---|---|
| `texture "<path>"` | the pass's texture (a script-local path, see §3.1) |
| `sampler <filter> <wrapS> [wrapT] [wrapR [maxAnisotropy [lodBias]]]` | the sampler *this* texture uses, overriding the surface's |
| `texCoord`, `uvTransform`, `factor`, `textureOp`, `textureMapping`, `mappingAxis`, `texFlags`, `stack` | the same binding metadata a `textureSlot` block accepts |
| `textureAnimation "<a>" "<b>" ... <fps>` | a frame sequence and its rate |
| `uvSource <base\|lightmap\|environment>` | which coordinates the pass samples |
| `uvMod <scroll\|scale\|rotate\|stretch\|turbulent> <args>` | ordered UV modifications |
| `colourGen <identity\|vertex\|exact r g b\|wave ...>` | per-pass colour |
| `alphaGen <identity\|vertex\|constant a\|wave ...>` | per-pass alpha |
| `deform <wave\|normal\|bulge\|move\|autoSprite> <args>` | vertex displacement |
| `blend ...`, `depthWrite ...` | per-pass overrides of the surface state |

Texture blocks come in two forms. `textureSlot <slot> { ... }` is the primary binding for a slot.
`textureLayer <slot> <stack> { ... }` stores an additional stack layer (`n > 0`, or a second
legacy source mapped onto the same slot). Both accept `texture`, `sampler`, `texCoord`,
`uvTransform`, `factor`/`textureBlend` (TEXBLEND), `textureOp` (TEXOP), `textureMapping`
(MAPPING), `mappingAxis` (TEXMAP_AXIS), `texFlags` (`invert`, `useAlpha`, `ignoreAlpha`) and
`stack <n>`. The slot vocabulary is the 19 glTF PBR slots plus seven legacy slots: `ambient`,
`shininess`, `opacity`, `displacement`, `lightmap`, `reflection`, `unknown`.

**Round trip.** Every `SurfaceScript` field is written by `writeSurfaceScripts()` and read back by
`parseSurfaceScripts()`: the writer emits the canonical spellings, parser diagnostics are the only
thing not round-tripped besides comments, and `parse(write(parse(text)))` equals `parse(text)`.
Comments (`//`) are intentionally dropped, and the writer normalises directive order, spelling,
number formatting and the `texturePaths` table into canonical writer order - a script authored
with slots out of order gets a canonical path table and remapped indices on the next parse.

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
| `KHR_materials_clearcoat`, `KHR_materials_sheen`, `KHR_materials_transmission`, `KHR_materials_volume`, `KHR_materials_ior`, `KHR_materials_iridescence`, `KHR_materials_anisotropy`, `KHR_materials_dispersion`, `KHR_materials_specular` | imported into the core `MaterialDescription` fields (they are only "extensions" at the glTF boundary), with named `TextureSlot` entries, authored in `.lss` and sampled directly by the forward shader - see §5.1 |
| accessors, buffer views | `GltfAccessor`: shape, component, count, normalisation, buffer view, offset, and the declared bounds |
| primitive attributes | `VertexStream` with `VertexSemantic` and a set index; an unknown name keeps its spelling in `VertexStream::name` |
| nodes, cameras, skins, scenes | `GltfNode` (TRS, children, mesh/camera/skin), `GltfCamera`, `GltfSkin`, `GltfScene` |
| images and textures | `GltfImage` (buffer view, file, or an embedded URI that is not retained) and `GltfTexture`; **bytes are never decoded here**; `KHR_texture_basisu` is not handled (§4 of `TEXTURE_COMPRESSION.md`) |
| animations | `GltfAnimationSummary` plus accessor-backed `GltfAnimationClip` channel tables - see §7 |

**Samplers resolve in three steps**, and the first step is glTF's own model: a
`TextureBinding` may carry its own sampler (one sampler per *texture*, the glTF rule and the
default for every importer); if it does not, the material's `samplerOverride` applies - the
opt-in for a multi-texture material whose author decided one sampler is the whole story; if
that is empty too, `defaultSampler` (repeat, trilinear) applies. `samplerFor()` performs the
resolution, so no caller re-implements it and no importer has to collapse two textures'
samplers into one. A `.lss` script writes `sampler` at surface level for the override or in
a stage for that stage's texture.

Document indices are preserved everywhere: a message that names material 7 still names
material 7 after the import, which matters when the log line and the file are compared.

### 5.1 glTF PBR coverage: core properties and Khronos extensions

The reference list is Khronos' *Physically Based Rendering in glTF* page. "Coverage" below
means the path from the document to the model, the CPU reference, the renderer and the tests;
a factor in `MaterialDescription` without importer and shader wiring is not coverage.

**Core metallic-roughness properties**

| Property | glTF authoring | Model and reference | Renderer today |
|---|---|---|---|
| Alpha Coverage | Core `alphaMode` (`OPAQUE`/`MASK`/`BLEND`), `alphaCutoff` default `0.5`, base-colour alpha and `COLOR_0.a` | `AlphaMode`, `alphaCutoff`, `resolveRenderState`; alpha test compares `opacity >= cutoff` | Rendered: OPAQUE/MASK/BLEND, discard alpha test, sorted transparent queue; alpha-to-coverage/coverage masks are not wired |
| Ambient Occlusion | Core `occlusionTexture` red channel, `occlusionTexture.strength` | `TextureSlot::Occlusion`, `MaterialDescription::occlusionStrength`, `TextureBinding::factor` | Rendered: multiplies indirect diffuse, combined with screen-space AO |
| Base Color | Core `pbrMetallicRoughness.baseColorFactor` RGBA, `baseColorTexture` sRGB, `COLOR_0` | `baseColourFactor`, `TextureSlot::BaseColour`, vertex colour product | Rendered: sRGB texture decode, factor and vertex colour product |
| Emissive | Core `emissiveFactor` RGB and `emissiveTexture` sRGB | `emissiveFactor`, `TextureSlot::Emissive`, HDR emission | Rendered; `KHR_materials_emissive_strength` implemented below |
| Metallic | Core `pbrMetallicRoughness.metallicFactor`, metallic/roughness texture blue channel | `metallicFactor` and `TextureSlot::MetallicRoughness` | Rendered: F0 mix and metal workflow |
| Normal | Core `normalTexture` RGB tangent-space, `normalTexture.scale` | `normalScale`, `TextureSlot::Normal`, tangent/bitangent frame with derivative fallback | Rendered: shading normal over geometric normal |
| Roughness | Core `pbrMetallicRoughness.roughnessFactor`, metallic/roughness texture green channel | `roughnessFactor`, `TextureSlot::MetallicRoughness` | Rendered: GGX `alpha = roughness²` and Smith visibility |

Core secondary and extension maps are imported by `LteGltfIO`; the `.lss` dialect expresses
them through named `textureSlot` bindings and the canonical writer round-trips those slots.

**Extension properties** (ratified glTF 2.0 extensions)

| Extension / property | Authoring fields and texture channels | Status in Lotte | Required work |
|---|---|---|---|
| `KHR_materials_anisotropy` | `anisotropyStrength` default `0`, `anisotropyRotation` radians default `0`, `anisotropyTexture` RG tangent/bitangent direction (`[-1,1]`) and B strength | Core fields and `Anisotropy` texture slot imported; `MaterialSurfaceSample` carries direction/rotation/strength; `.lss` directive and slot; anisotropic GGX D/V (`at = mix(alpha, 1, strength²)`, `ab = alpha`), UV1/UV0 derivatives as the tangent frame when TANGENT is absent, and a bent-normal multi-tap IBL approximation in reference and forward shader | Complete within the directional/IBL approximation; no PMREM anisotropic prefiltering |
| `KHR_materials_clearcoat` | `clearcoatFactor` default `0`, `clearcoatTexture` R intensity, `clearcoatRoughnessFactor` default `0`, `clearcoatRoughnessTexture` G, `clearcoatNormalTexture` (RGB + scale) | Factors in `MaterialDescription`; `shadeMaterial` and the forward shader layer the second GGX lobe with its own normal frame/scale and attenuate the base by the dielectric Fresnel coat weight; importer, `Clearcoat`/`ClearcoatRoughness`/`ClearcoatNormal` slots and `.lss` authoring are wired | Complete within the bounded layer approximation |
| `KHR_materials_dispersion` | `dispersion` default `0` (`20 / Abbe number`), no texture; builds on volume + IOR | Core field, `.lss` directive, `dispersionIor` reference and the three-channel IOR path in `Material::marchScreenSpaceRefraction` / `Gfx::TransmissionPass` | Complete within the bounded screen-space march; no hardware ray tracing |
| `KHR_materials_emissive_strength` | `emissiveStrength` default `1`, no texture | Imported (`LteGltfIO`), carried in `emissive.a`, shader multiplies emission | Done for core emissive path |
| `KHR_materials_ior` | `ior` default `1.5`, no texture; affects dielectric F0 and refraction | Core field in `MaterialDescription` and `.lss`; `dielectricF0()` derives its base from IOR and `MaterialFeature::Ior` is set when it differs from 1.5; forward shader and `TransmissionPass` use the same IOR | Complete within the bounded screen-space march |
| `KHR_materials_iridescence` | `iridescenceFactor` default `0`, `iridescenceTexture` R, `iridescenceIor` default `1.3`, `iridescenceThicknessMinimum` default `100`, `iridescenceThicknessMaximum` default `400`, thickness texture G | Factors + range in `MaterialDescription`; `Iridescence`/`IridescenceThickness` slots imported; `thinFilmTint`, `shadeMaterial` and the forward shader evaluate the range/texture variation and tint F0; `.lss` authoring wired | Full Airy/Fresnel energy handling remains a quality tier |
| `KHR_materials_sheen` | `sheenColorFactor` default `[0,0,0]`, `sheenColorTexture` sRGB RGB, `sheenRoughnessFactor` default `0`, `sheenRoughnessTexture` A | Factors in `MaterialDescription`; `SheenColour`/`SheenRoughness` slots imported; reference and forward shader evaluate the Charlie distribution and `V_Sheen` for direct light with the ambient rim as an IBL approximation; `.lss` factors and slots wired | No prefiltered sheen environment or `E(x)` albedo-scaling table |
| `KHR_materials_specular` | `specularFactor` default `1`, `specularTexture` A, `specularColorFactor` default `[1,1,1]`, `specularColorTexture` sRGB RGB | Factors in `MaterialDescription`, `dielectricF0()` implements the factor/colour formula; `Specular`/`SpecularColour` slots imported; reference and forward shader evaluate A/RGB with IOR; `.lss` factors/slots wired | Complete |
| `KHR_materials_transmission` | `transmissionFactor` default `0`, `transmissionTexture` R; mutually exclusive with alpha coverage | Core factor and `MaterialSurfaceSample`; `Transmission` slot imported; `shadeMaterial`/forward shader scale reflected albedo by `1 - transmission`; transmissive draws render into a separate MRT surface target while `Gfx::TransmissionPass` refracts against the opaque scene colour/depth and adds `transmission * refracted * transmittance`; `.lss` factor/slot wired | Complete within the bounded screen-space policy; off-screen geometry falls back to the opaque entry colour; no ray tracing |
| `KHR_materials_scatter` | `scatterStrengthFactor` default `1`, `multiscatterColorFactor` default `[1,1,1]`, `multiscatterColorTexture` sRGB RGB, `scatterAnisotropy` default `0` (draft extension, parsed from raw JSON) | Core `scatterStrength`/`multiscatterColourFactor`/`scatterAnisotropy` fields, `Scatter` feature bit and `MultiscatterColour` texture slot; reference and forward shader add the lit multiscatter lobe for thin-surface transmission | Approximation for frosted/thin transmission; no path-traced multiple scattering |
| `KHR_materials_volume` | `thicknessFactor` default `0`, `thicknessTexture` G, `attenuationDistance` default infinity, `attenuationColor` default white; requires transmission | Core thickness/attenuation fields, `.lss` `volume`/slot and `volumeTransmittance` reference; forward shader writes the attenuation record and `TransmissionPass` applies Beer-Lambert along the screen-space path | Complete with the material-provided thickness estimate; geometric thickness estimation remains a quality tier |

`KHR_materials_unlit`, `KHR_texture_transform` and the archived
`KHR_materials_pbrSpecularGlossiness` are also imported; they are outside the Khronos PBR
property table. `KHR_materials_scatter` is a draft extension read from the raw JSON because the
installed fastgltf does not know it. `KHR_materials_diffuse_transmission`,
`KHR_materials_retroreflection`, `KHR_materials_subsurface` and other newer extensions are not
part of this matrix.

**Layering and constraints.** glTF's extension rules are part of the contract: clearcoat is a
layer over the base material, sheen is layered under clearcoat, iridescence modifies the
dielectric F0 (and sits under clearcoat), specular modifies dielectric F0, and transmission,
volume, IOR and dispersion describe light leaving/entering a surface rather than alpha
coverage. Clearcoat, sheen, transmission, volume, iridescence, anisotropy, dispersion and
specular are forbidden on `KHR_materials_unlit` and `KHR_materials_pbrSpecularGlossiness`
materials. Dispersion builds on volume/IOR; volume requires a transmitting extension such as
`KHR_materials_transmission`.

**Descriptor-language additions — landed.** The `.lss` dialect now expresses the whole matrix:

1. **Named texture slots.** `TextureSlot` has one entry per glTF extension map and channel
   contract (clearcoat intensity/roughness/normal, sheen colour/roughness, transmission,
   thickness, iridescence intensity/thickness, anisotropy, specular intensity/colour,
   multiscatter colour, `detail` - the tiling linear multiplier over the base colour, white is
   identity - plus the seven legacy slots `ambient`, `shininess`, `opacity`,
   `displacement`, `lightmap`, `reflection`, `unknown`), with `TextureSlotCount = 27`
   (the first `MaterialUniformSlotCount = 20` are the forward-pass uniform slots), name tables and
   `textureSlotChannelContract()`, kept in sync with the forward-pass binding slots. Per-slot
   `KHR_texture_transform` affine maps and `texCoord` set selection are carried in
   `MaterialSurfaceUniforms`; `detail` (slot 19) is bound at sampled-texture slot 30 and its
   strength/scale travel in `MaterialSurfaceUniforms::detail` (`x`/`y`), blended by
   `lambert.frag.hlsl` with the same formula as `Lotte::Material::blendDetail`.
2. **Texture authoring directives.** `textureSlot <slot> { texture ...; sampler ...; texCoord n;
   uvTransform offsetX offsetY scaleX scaleY rotation; factor f; }` binds a path, sampler, UV
   transform, coordinate set and factor to a named slot; `resolveTexturePaths()` resolves slot
   paths and the canonical writer round-trips them.
3. **Core factors/defaults.** Core `baseColour`, `metallic`, `roughness`, `emissive`,
   `emissiveStrength`, `normalScale`, `occlusionStrength` and the surface directives (including
   `clearcoat` normal scale, transmission/volume/IOR/iridescence/anisotropy/dispersion/specular)
   parse and write canonically.
4. **Feature policy.** `MaterialFeature::Ior` is a bit alongside clearcoat, sheen, transmission,
   scatter, volume, iridescence, anisotropy, dispersion and specular, so a renderer keys on actual use;
   `MaterialDescription::dielectricF0()` derives its base from IOR and then applies the specular
   factor and tint.
5. **Channel layout.** `MaterialTextureSamples` names one sample per slot with the shared channel
   contract; `MaterialSurfaceSample::from(material, samples)` consumes that layout and the forward
   shader samples each named slot directly (no packed RGBA texel assumption).
   `MaterialSurfaceUniforms` carries the factors, feature mask and per-slot UV transform rows in
   a separate std140 block.

**First-class in the engine.** The surface fields live directly on `MaterialDescription` and
`SurfaceScript` (no `MaterialExtensions` member): only `LteGltfIO` knows the `KHR_materials_*`
spellings, while Lotte, `.lss` and the renderer use the same core fields, feature bits and
`MaterialSurfaceSample`/`shadeMaterial` references. The bounded screen-space translation is
`Material/LteTransmission.hpp` (CPU reference) and `GFX/LteTransmission.hpp/.cpp` +
`Shaders/transmission.frag.hlsl` (pass).

**Ray policy for the extension set.** Hardware ray tracing (DXR, Vulkan
`VK_KHR_ray_tracing`) and full path tracing are **forbidden** and remain refused in
`RENDERING_ROADMAP.md` §8. Reflections and refractions of any kind stay **screen-space**:
transmission and volume refract against the opaque scene colour/depth buffer from a separately
rendered transmissive-surface MRT target, with a thickness estimate and a bounded screen-space
ray march; SSR/SSPR is the reflection/refraction mechanism. Bounded raymarching
in compute or fragment shaders is allowed where a technique genuinely needs it (parallax/POM,
SSR, local volume/thickness integration, screen-space refraction), and must not turn into a
general scene ray tracer, BVH traversal, secondary visibility or a hardware ray-tracing
pipeline. Dispersion is a wavelength-dependent extension of the screen-space refraction/volume
march, not a spectral path tracer.

### 5.2 Assimp `AI_MATKEY`: temporary bridge, complete property accounting

Assimp's material table predates metallic-roughness: it describes legacy Phong/Blinn colours,
shininess, blend flags and *stacks* of textures. [`LteAssimpMaterial.hpp`](../../Lotte/Asset/LteAssimpMaterial.hpp)
turns an `aiMaterial` into the same @ref Lotte::Material::MaterialDescription (plus a texture-path
table), and every missing property is first-class in the model and expressible in `.lss`:

| Assimp `AI_MATKEY` | Unified model | `.lss` |
|---|---|---|
| `NAME` | `MaterialDescription::name` | surface name |
| `COLOR_DIFFUSE` | `baseColourFactor.rgb` | `baseColour` |
| `COLOR_SPECULAR` | `specularColour` (legacy Phong, separate from glTF dielectric `specularColourFactor`) | `specularColour` |
| `COLOR_AMBIENT` | `ambientColour` | `ambient` |
| `COLOR_EMISSIVE` | `emissiveFactor` | `emissive` |
| `COLOR_TRANSPARENT` | `transparentColour` | `transparent` |
| `COLOR_REFLECTIVE` | `reflectiveColour` | `reflective` |
| `REFLECTIVITY` | `reflectivity` | `reflectivity` |
| `WIREFRAME` | `RenderState::wireframe` | `wireframe` |
| `TWOSIDED` | `doubleSided` and `RenderState::cull = NoCulling` | `cull none` |
| `SHADING_MODEL` | `shadingModel` (`flat`, `gouraud`, `phong`, `blinn`, `toon`, `orenNayar`, `minnaert`, `cookTorrance`, `unlit`, `fresnel`, `pbr`); `NoShading` also sets `unlit` / `NoLighting` | `shadingModel`, `noLighting` |
| `BLEND_FUNC` | `alphaMode` plus `RenderState::blend` (`Default` is alpha blending, `Additive` is additive) | `blend alpha` / `blend additive` |
| `OPACITY` | `baseColourFactor.a`; below 1 selects `AlphaMode::Blend`, no depth write, transparent queue | `opacity`, or `baseColour ... <a>` |
| `SHININESS` | `shininess`; derived perceptual roughness when no PBR roughness/glossiness key exists | `shininess` |
| `SHININESS_STRENGTH` | `shininessStrength` | `shininessStrength` |
| `REFRACTI` | `ior` | `ior` |
| `TEXTURE(t,n)` | primary binding for stack 0, `textureLayers` for later stacks or colliding types | `textureSlot <slot>` / `textureLayer <slot> <n>` |
| `TEXBLEND(t,n)` | `TextureBinding::factor` | `factor` / `textureBlend` |
| `TEXOP(t,n)` | `TextureBinding::op` (`multiply`, `add`, `subtract`, `divide`, `smoothAdd`, `signedAdd`) | `textureOp` |
| `MAPPING(t,n)` | `TextureBinding::mapping` (`uv`, `sphere`, `cylinder`, `box`, `plane`, `other`) | `textureMapping` |
| `UVWSRC(t,n)` | `TextureBinding::texCoord` | `texCoord` |
| `MAPPINGMODE_U` / `MAPPINGMODE_V` | per-binding `SamplerDescription::wrapS` / `wrapT` (`wrap`→repeat, `clamp`→clamp, `mirror`→mirrored repeat, `decal`→clamp to border) | `sampler` |
| `TEXMAP_AXIS(t,n)` | `TextureBinding::mappingAxis` | `mappingAxis` |
| `TEXFLAGS(t,n)` | `TextureBinding::flags` (`invert`, `useAlpha`, `ignoreAlpha`) | `texFlags` |

The texture-type routing covers the whole installed `aiTextureType` range: diffuse/base-colour/maya-base →
`baseColour`, specular/maya-specular → `specularColour`, ambient → `ambient`, emissive/emission-colour →
`emissive`, height → `heightMap`, normals/normal-camera → `normal`, shininess → `shininess`, opacity →
`opacity`, displacement → `displacement`, lightmap → `lightmap`, reflection → `reflection`, metalness /
diffuse-roughness / glTF metallic-roughness / maya-roughness → `metallicRoughness`, ambient-occlusion →
`occlusion`, sheen stack 0/1 → `sheenColour`/`sheenRoughness`, clearcoat 0/1/2 →
`clearcoat`/`clearcoatRoughness`/`clearcoatNormal`, transmission 0/1 → `transmission`/`thickness`,
anisotropy → `anisotropy`, unknown → `unknown`. The modern Assimp PBR factor keys (`BASE_COLOR`,
`METALLIC_FACTOR`, `ROUGHNESS_FACTOR`, `GLOSSINESS_FACTOR`, `SPECULAR_FACTOR`, `SHEEN_*`,
`CLEARCOAT_*`, `TRANSMISSION_*`, `VOLUME_*`, `EMISSIVE_INTENSITY`, `ANISOTROPY_*`) are also read when present.
The model and `.lss` are complete for all of these; the forward pass still consumes the first 19
(PBR) slots and the PBR material fields, while the legacy Phong fields and the seven extra slots
are carried for the legacy shader path and tooling. `LteAssimpMaterial` is the Assimp half of the
seam that will move to tooling when the run-time Assimp dependency is retired; `.lss` and our own
mesh format remain the long-term sources.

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

## 7. Animations and skins: clips imported, sandbox playback, skinning landed

The importer records both the reportable summary (`GltfAnimationSummary`: name, channel count,
sampler count) and the channel table (`GltfAnimationClip`: target node, translation/rotation/
scale path, interpolation mode, input/output accessor indices). The keyframe bytes stay in the
asset buffers, because external `.bin` payloads are attached after JSON import. The Sandbox
reads those accessors, loops node TRS clips and `KHR_animation_pointer` `baseColorFactor`
channels, and uploads updated baked vertex ranges; skin keyframes and morph weights are still
deferred, so the plan below keeps the boundary honest:

- **Hard skinning only.** Four influences per vertex, weights normalised at import. Soft
  skinning is not a feature this engine will carry: it buys nothing a rigid palette does not,
  and it costs a second bone transform per joint.
- **The joint palette is a device-side buffer, and a UBO cannot be it.** A mat4 palette is
  64 bytes per joint, so 256 joints is exactly 16 KiB - the floor the APIs guarantee
  (`VkPhysicalDeviceLimits::maxUniformBufferRange` and the GL 3.3 minimum). One 256-bone
  character would consume a draw's entire uniform budget, and per-draw palette rebinding
  would break batching on top of that. Hence two storage forms behind one payload:
  - **SSBO (primary)**: one `mat4` per joint, indexed by joint id - the natural form, and the
    one `LteSkinPalette` uploads.
  - **`RGBA32F` texture (fallback)**: a matrix is **four `RGBA32F` texels** - column `c` of
    joint `j` at texel `(c, j)`, 128 bits per texel and 512 bits per matrix - and the vertex
    shader does four `texelFetch`es and assembles the `mat4` from the returned `vec4`s. No
    packed quaternion, no reconstruction arithmetic: the texel *is* the column. The same form
    carries a **dual quaternion** in **two texels** (the real part and the dual part, 8 floats,
    256 bits), so the fallback is representation-agnostic - 4 fetches for a matrix, 2 for a
    dual quaternion - and the choice stays in the shader.

  Both are the same bytes in a different envelope, which is why the engine writes one and
  reads the other without a second data model. It is the same "SSBO, texture fallback" idiom
  the clustered light assignment already uses.
- **Matrices first, dual quaternions as the opt-in second.** A mat4 palette is the industry
  default and covers ~95% of cases, so it is the path this engine implements first. A dual
  quaternion is 8 floats instead of 16 and blends better across joints, at the cost of a
  per-joint conversion and of losing the shear a matrix can express (which this engine never
  wants) - which is why it is the ~5% path, not the default: high-quality hero and cinematic
  rigs opt in, everything else pays neither the conversion nor the bandwidth. Both fit the
  storage above without a change, because the palette is a buffer of per-joint payloads
  either way; what changes is the vertex shader's per-joint gather.
- **Assimp is the rig bridge.** Lotte already links Assimp at run time, and it provides what
  this importer deliberately only summarises: `aiBone` chains with per-vertex
  `mBoneWeights`, `aiAnimation` channels, and a material model a converter can map onto §5.
  It is therefore the source for bones *and* a second opinion on materials - and, like
  fastgltf, a dependency that may move to tooling later (deferred indefinitely, see §6.1).
  Assimp does **not** cap influences per vertex, so the four-influence limit above is the
  engine's, applied at import.
- **Keyframes are baked.** glTF's `LINEAR`, `STEP` and `CUBICSPLINE` channels become one flat
  sampler table per animation (times plus values, strides included), uploaded once and read
  by the same shader that skins. An animated node's TRS then replaces the static TRS the
  importer stored - `GltfNode` already carries it.
- **What exists, and what is left.** The mesh builder (§8.3), the palette and the draw are in:
  `Gfx::SkinPalette` composes `jointWorld * inverseBind` per joint,
  `UploadedSkinPalette` records the SSBO (and `texels()` produces the `RGBA32F` image the
  fallback needs), `Shaders/lambert_skinned.vert.hlsl` blends four influences from the SSBO, and
  `Gfx::ForwardPass` declares the palette at slot 0 of set 3 and its skinned `record()` overload
  calls `recordUpdate()` before every draw. The Sandbox plays node TRS and material base-colour
  pointer clips by refreshing baked world-space vertex ranges (`UploadedMesh::recordVertexUpdate`)
  and the material surface; a skin-keyframe playback layer, a texture-fallback shader variant and
  morph-weight evaluation remain the next pieces. This is a pipeline variant decision, not a
  missing mesh path.

A real rigged asset (73 nodes, one skin, **66 joints**, an inverse-bind-matrix accessor,
`JOINTS_0`/`WEIGHTS_0` streams and no animation) imports today with every one of those
facts intact - the importer is not the part that is missing.

## 8. Instancing, batching and vertex formats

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

### 8.1 Vertex formats: channels and a builder, not a struct per combination

An imported mesh cannot have a compile-time vertex type. glTF offers up to eight UV sets,
four colour sets, tangents, bitangents, joints and weights, and semantics it does not name;
Assimp's `aiMesh` mirrors that (`mTextureCoords[8]`, `mColors[8]`, `mTangents`,
`mBitangents`). Enumerating the combinations as structs - and writing a `Kld::VertexDescriptor`
for each - is a permutation explosion with no upside.

[`LteVertexFormat.hpp`](../../Lotte/GFX/LteVertexFormat.hpp) therefore does what Direct3D's
Flexible Vertex Format did in 1996: **channels as an enum, storage as a `Kld::PrimitiveType`
per channel, offsets and stride computed**. `VertexLayoutBuilder` names the channels and the
packing; `VertexLayout` owns the attribute array that Kaldi's `std::span`-holding descriptor
points into, and keeps that pointer valid across copies and moves.

Three consequences are worth stating, because they are the decisions:

- **Defaults are the shipping defaults, not the fat ones.** `F32x3` position and normals,
  `F32x2` UVs, `UN8x4` colours, `U8x4` joints, `UN8x4` weights. A caller that wants
  `F2x16` UVs writes one `with(channel, format)` call; nothing in the layer forces 32-bit
  floats on a field that does not need them.
- **Layout order is canonical, and locations are positions.** Kaldi's GL/Vulkan backends
  address an attribute by its index in the descriptor array (semantic names exist for the
  Direct3D input layout), so a channel's location is its *rank among the present channels*.
  The builder sorts by the enum, so two layouts with the same channels agree; dropping a
  channel shifts the ones after it, which is why a shader is authored per layout and why the
  pipeline cache keys on the layout.
- **Four generic channels, on purpose.** `Custom0`-`Custom3` carry a stream the header has no
  name for (a splat mask set, a foliage pivot, a wind weight) by *channel packing* rather than
  by a new semantic per project - the same answer a AAA pipeline gives when it packs four
  greyscale masks into one RGBA attribute.

What is deliberately absent: packed formats Kaldi cannot express yet (10-10-10-2 normals, an
11-11-10), morph-target channels, per-instance streams (they need a divisor, not a channel)
and multi-stream descriptors (one buffer binding, as Kaldi models it). Each is a change to
one small layer, not a redesign.

### 8.2 Morph targets: the seam landed, the shader path is deferred

Morph (blend-shape) animation - a face whose nose, jaw and chin follow sliders - is a feature
this engine intends to support. glTF expresses it as `primitives[].targets[]` (an array of
attribute deltas) plus `mesh.weights` and per-node `weights`; the importer now records all three in
`GltfMorphTarget`/`GltfMesh::weights`, and `Gfx::MorphTargetSet` owns the deltas, the clamped weights
and the CPU weighted sum. The plan for the GPU half is unchanged:

- **A target is a channel, not a struct.** A morph target is per-vertex *deltas* for the
  channels it touches, so it is the same channel vocabulary as §8.1 with an index: the
  builder grows an optional second attribute array per target, and the shader blends by
  weight in the vertex stage.
- **Weights are uniform data, not vertex data.** A handful of scalars per mesh, uploaded like
  the joint palette, which is why morph targets and skinning should land together: both are
  "per-mesh parameters the vertex shader reads from a buffer".
- **A slider is a UI concept.** The face-slider use case is `Gui` driving `mesh.weights`;
  there is no new asset concept, only the existing weight vector.

### 8.3 The mesh pipeline: three inputs, one type, one file

```
glTF accessors ──► Asset/LteGltfMesh ──┐
aiMesh         ──► Asset/LteAssimpMesh ─┼──► Gfx::MeshData ──► MeshBuilder ──► Kaldi buffers
.lmesh         ──► Gfx/LteMeshFormat ──┘            │
                                                    └──► writeMesh() ──► .lmesh
```

`MeshData` is the hinge: an interleaved vertex blob plus the `VertexLayout` that describes it
(§8.1), an index buffer, and submeshes. Every producer writes it, every consumer reads it, and
because the layout travels with the bytes a mesh from glTF, from Assimp and from our own file
are the same object.

**glTF** splits in two on purpose: `LteGltfIO` imports structure and materials without touching
vertex data, `LteGltfMesh` reads accessors into channels. That keeps a tool that only wants to
inspect a document cheap, and it is why the buffer bytes are retained (`GltfAsset::buffers`)
rather than decoded eagerly. Two entry points matter: `importGltf(bytes)` for embedded
documents (GLB, data URIs) and `importGltfFile(path)` for the real case - a `.gltf` beside a
`.bin`, which cannot be resolved from bytes alone because the buffer is named by a relative
path. `GltfMeshOptions` chooses each channel's storage, so the same document produces a fat
editor mesh or a packed shipping one.

**Assimp** is the opposite shape: `aiMesh` hands over decoded arrays and per-bone sparse
`aiBone::mWeights`, so `LteAssimpMesh` inverts the influence list into per-vertex joints and
weights, keeps the strongest four and renormalises, and fan-triangulates any face with more
than three indices. It is the only mesh file that includes an Assimp header.

**`.lmesh`** is the format §8.1 enabled: magic, version, name, stride, vertex count, the
channel list (channel id plus `Kld::PrimitiveType`), the vertex blob, the indices (big-endian
words) and the submeshes. Every scalar goes through `Elv::Io::DataStream` (big-endian), so the
file is byte-identical on every host, and the layout is *reconstructed* on read - a file cannot
describe a stride it does not have, because the reader rebuilds the layout and compares.
Compression and encryption are **device** concerns, not format fields: `ZstdCompressor` /
`ZstdDecompressor` and `CryptoProxyDevice` wrap the device, so a `.lmesh.zst` is written and
read through a proxy with no format switch (`[mesh]` tests the zstd composition). Quantisation
is likewise already there - a channel's *format* is its quantisation, and `writeAttribute` is
the single place a future fixed-point `PrimitiveType` would learn.

A real rigged asset - 73 nodes, one 66-joint skin, an external `.bin` - goes through the whole
path today: `importGltfFile` → `buildMeshes` (5986 vertices, 8862 indices, a 40-byte stride
carrying position, normal, UV, joints and weights) → `writeMesh` (274 961 bytes) → `readMesh`
(same 5986 vertices). Its palette is equally live: `buildSkinPalette` reads the inverse bind
accessor (a `Mat4` accessor, which the accessor reader handles as four `vec4` columns) and
fills `Gfx::SkinPalette` - 66 joints, 4224 bytes, 1056 floats in texel order.

The last hop is one call: `uploadMesh(commands, meshData)` records the two buffer creations
and `drawRangesOf(meshData)` turns submeshes into `MeshDrawRange`s, which is what
`recordBind`/`recordDraw` consume. The `MeshData` outlives the recorded commands (Kaldi
payloads hold pointers) and outlives the `MeshView` (the view borrows the layout), so a mesh
is uploaded once and drawn while it lives - the same contract `MeshBuilder` documents.



## 9. Procedural materials: one contract across 2D and 3D

The 2D and 3D sides of the tree already share one material contract:

```text
Lotte/Procedural/LteMaterialLibrary  (world recipes: wood, stone, metal, masonry, ground, water, clouds, galaxy)
Lotte/Procedural/LteGuiMaterials     (GUI/theme furniture and icons)
                 \                    /
                  -> SurfaceMaterial = (position, signedDistance) -> MaterialSample
                 /                    \
SurfaceCanvas::shade -> GuiAtlas -> Theme   LteMaterialGpu / LteProceduralMaterial -> 3D forward material
```

`MaterialSample` carries linear albedo, grain height (`micro`), metalness, broad specular
(`shine`) and a Blinn-Phong gloss. `Lotte/Procedural` evaluates it on the CPU for the GUI
atlas, icons and generated textures; `Lotte/Material/LteProceduralMaterial.hpp` is the bridge
that turns a sample (or a procedural recipe) into the 3D `MaterialDescription`:

| Procedural channel | 3D material field | Rule |
|---|---|---|
| `albedo` | `baseColourFactor.rgb` | clamped linear RGB; alpha keeps the description's value |
| `metal` | `metallicFactor` | clamped to `[0, 1]` |
| `gloss` | `roughnessFactor` | `sqrt(2 / (gloss + 2))`, clamped; the Blinn-Phong to perceptual-roughness approximation |
| `micro` | height/normal input | retained in the packed sample for normal/parallax work; not a raw `MaterialDescription` factor |
| `shine` | GUI shading / future specular scale | not a direct glTF factor |

**Compute translation.** `Lotte/Procedural/LteMaterialGpu.hpp/.cpp` packs each recipe into
`ProceduralMaterialParams` (144 bytes: recipe id, extent, seed, four colours, four parameter
vectors) and `Lotte/Shaders/procedural_material.comp.hlsl` evaluates the per-pixel recipes on
the device. It includes `Lotte/Shaders/procedural_noise.hlsl`, the shared HLSL transcription of
the `EuphNoise` primitives, via DXC's preprocessor include path. The CPU functions
`proceduralParams(...)`, `makeProceduralMaterial(...)` and `evaluateProceduralMaterial(...)`
are the reference image the compute translation is checked against; `ProceduralMaterialPass`
records the bounded 8x8 compute dispatch into a two-`float4` sample buffer. `terrainMaterial`
stays a caller-supplied elevation composition on the CPU (the elevation field is application
data, not a shader constant).

**Texture and compute consumers.** `ProceduralMaterialTextures` runs `procedural_material_pack.comp.hlsl`
over the sample buffer and produces the five `MaterialTextureHandles` images, while
`ProceduralMaterialCache` reuses identical sets; `TerrainMaterialPass` composes packed layers against
a caller-owned elevation buffer; `IconGpuRenderer` (`LteIconGpuRenderer.*`) runs the full compute icon
compositor and ray-cast stone cube, with `IconComputePass` kept as the bounded seam; and Sandbox
exposes `bProceduralMaterial` / `sProceduralRecipe` / `uProceduralSize`, `bIconCompute` / `sIconStyle`
/ `uIconSize`, and the existing `bWboit` / `bDof` post toggles with headless captures.

**What is still a gap:** a custom `SurfaceMaterial` callback has no GPU recipe (built-in
`IconMaterial` recipes are GPU-evaluated; custom callbacks need pre-baking or the CPU path); motion
blur still needs a Sandbox velocity-texture producer. Those are recorded in
`docs/graphics/RENDERING_ROADMAP.md` §11.

## 10. What is tested

| Suite | Covers |
|---|---|
| `SurfaceScriptTests.cpp` | every surface and stage directive (including `sampler` extras and legacy/Assimp fields), the Quake aliases and their switch, diagnostic line numbers, recovery, a complete all-field `parse(write(parse(text)))` round trip, canonical texture-path ordering with comments dropped, script-to-material conversion, texture path resolution, the sampler resolution order, and the enum name tables |
| `VertexFormatTests.cpp` | primitive-type byte sizes against the Kaldi bitfield, offsets and stride for a channel set, packing (`F3x16`/`F2x16`/`UN8x4`), canonical ordering regardless of insertion order, channel override/removal, and that a copied or moved layout keeps its descriptor pointing at its own array |
| `MeshDataTests.cpp` | channel packing round trips (including `F2x16` and `UN8x4` precision), refusal of a channel the layout lacks, submesh index/vertex ranges, stride-invariant vertex appends, half-float conversion |
| `MeshFormatTests.cpp` | `.lmesh` round trip (layout, bytes, indices, submeshes, name), a foreign stream refused by magic, a layout-less mesh refused on write, and the zstd device composition |
| `AssimpMeshTests.cpp` | `aiMesh` channel extraction, quad fan-triangulation, and the five-influence case capped to four and renormalised |
| `AssimpMaterialTests.cpp` | `aiMaterial` legacy colours/Phong values/state and texture stacks with per-layer blend, operation, mapping, axis, flags and wrap modes |
| `MeshUploadTests.cpp` | the two buffer creations (sizes, usages, and payloads that point at the mesh's own bytes), the view borrowing the mesh's layout, submesh→draw-range conversion, and the empty-mesh no-op |
| `SkinPaletteTests.cpp` | `jointWorld * inverseBind` composition, resizing, the four-texels-per-matrix image, the SSBO creation and update operations, and the empty-palette no-op |
| `MorphTargetTests.cpp` | delta-length validation, default/clamped weights, the weighted position/normal sums and an out-of-range vertex |
| `ShadowMapTests.cpp` | the light orthographic projection, the bilinear-weighted PCF tap and bias path, and the depth-only pass's pipeline/uniform/draw order |
| `GltfIOTests.cpp` (opt-in) | material conversion and resolved state, per-texture sampler resolution, accessor metadata, primitive semantics, camera/node/skin/scene conversion, animation summaries and channel clips, the 1.0 refusal, empty and malformed input, a GLB container matching its JSON, and building a `MeshData` from a document with real vertex bytes (default and packed layouts) |

The glTF cases compile only with `GLTF=1`, because their symbols live in an opt-in
translation unit; the surface-script cases always run, because the dialect has no dependency.

## References

- [glTF 2.0 specification](https://github.com/KhronosGroup/glTF/tree/main/specification/2.0)
  and its [schema](https://github.com/KhronosGroup/glTF/tree/main/specification/2.0/schema) -
  the oracle for the material, geometry, camera and scene vocabulary.
- [fastgltf](https://github.com/spnda/fastgltf) - the reader behind the opt-in importer.
- [Quake 3 shader manual](https://graphics.stanford.edu/courses/cs448-00-spring/q3ashader_manual.pdf) -
  the dialect this one is a rebranding of; §4 is the difference list.
- [opengl-tutorial.org #22](https://ogldev.org/www/tutorial22/tutorial22.html) and
  [#38](https://ogldev.org/www/tutorial38/tutorial38.html) - the Assimp mesh-loading and
  skeletal-animation walkthroughs §7 and §8.1 answer; the second is also the source of the
  256-bone estimate the palette section disproves for UBOs.
- [Assimp `aiMesh` reference](https://documentation.help/assimp/structai_mesh.html) - the
  per-vertex vocabulary (§8.1) that `LteVertexFormat` generalises into channels.
- [`LteVertexFormat.hpp`](../../Lotte/GFX/LteVertexFormat.hpp) - the FVF-style channel set and
  the layout builder.
- [`LteMaterialModel.hpp`](../../Lotte/Material/LteMaterialModel.hpp) - the model these notes
- [`LteProceduralMaterial.hpp`](../../Lotte/Material/LteProceduralMaterial.hpp) and
  [`LteMaterialGpu.hpp`](../../Lotte/Procedural/LteMaterialGpu.hpp) - the procedural-sample to
  `MaterialDescription` bridge and the compute-shader material generator (§9).
  describe.
- [`LteSurfaceScript.hpp`](../../Lotte/Material/LteSurfaceScript.hpp),
  [`LteGltfIO.hpp`](../../Lotte/Asset/LteGltfIO.hpp) and
  [`LteAssimpMaterial.hpp`](../../Lotte/Asset/LteAssimpMaterial.hpp) - the three dialects' APIs.
- [`PROCEDURAL.md`](../PROCEDURAL.md) §1 - the "structs and enums, not JSON" rule the
  importers obey.
- [Khronos glTF PBR properties](https://www.khronos.org/gltf/pbr/) - the core and extension
  property list covered by §5.1.
- Khronos glTF PBR extension specifications, used for channel and default tables in §5.1:
  [anisotropy](https://github.com/KhronosGroup/glTF/tree/main/extensions/2.0/Khronos/KHR_materials_anisotropy),
  [clearcoat](https://github.com/KhronosGroup/glTF/tree/main/extensions/2.0/Khronos/KHR_materials_clearcoat),
  [dispersion](https://github.com/KhronosGroup/glTF/tree/main/extensions/2.0/Khronos/KHR_materials_dispersion),
  [emissive strength](https://github.com/KhronosGroup/glTF/tree/main/extensions/2.0/Khronos/KHR_materials_emissive_strength),
  [IOR](https://github.com/KhronosGroup/glTF/tree/main/extensions/2.0/Khronos/KHR_materials_ior),
  [iridescence](https://github.com/KhronosGroup/glTF/tree/main/extensions/2.0/Khronos/KHR_materials_iridescence),
  [sheen](https://github.com/KhronosGroup/glTF/tree/main/extensions/2.0/Khronos/KHR_materials_sheen),
  [specular](https://github.com/KhronosGroup/glTF/tree/main/extensions/2.0/Khronos/KHR_materials_specular),
  [transmission](https://github.com/KhronosGroup/glTF/tree/main/extensions/2.0/Khronos/KHR_materials_transmission),
  [volume](https://github.com/KhronosGroup/glTF/tree/main/extensions/2.0/Khronos/KHR_materials_volume).
- [`SHADERS.md`](SHADERS.md) - why the word "shader" is taken.




