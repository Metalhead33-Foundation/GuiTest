# Materials {#doc_materials}

*One material model, three border dialects (glTF, Assimp, the Quake-style surface script),
and the divergences each of them records*

Status: design note (revision 3 — 2026-12-19). It owns the unified material description,
the Lotte surface script dialect and its tutorial (§3.3) and divergence from Quake, the
glTF 2.0 import and the dependency decision that currently keeps it switched off, the
glTF 1.0 up-conversion plan, the full glTF PBR core/extension coverage matrix, and the
animation/skin plan. The API
reference is the headers
([`LteMaterialModel.hpp`](../../Lib/Lotte/Material/LteMaterialModel.hpp),
[`LteSurfaceScript.hpp`](../../Lib/Lotte/Material/LteSurfaceScript.hpp),
[`LteGltfIO.hpp`](../../Plugins/Gltf/LteGltfIO.hpp)); the module page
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

That cache is `Gfx::MaterialPipelineCache` (`GFX/LtePipelineCache.hpp`): it keys a backend
pipeline on the shader, the layout *and* the state, and creates it with the state baked in
(`Kld::OpCreatePipeline::state`, additive on the HAL and without a version tag), so the draw
binds one pipeline and records no `OpSet*State`; `Gfx::pipelineStateFor` is the single
`RenderState` -> `Kld::GraphicsPipelineState` mapping (the dynamic `applyMaterialState` uses it
too) and `Gfx::RenderStateCache` stays as the dynamic path for the passes that record state ops
per draw. `[graphics][pipeline][cache][material]` pins both halves.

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
| `refractionMode <screenspace\|cubemap>` | where the transmitted radiance comes from: the bounded screen-space march (default) or the environment cube alone — the cheap tier (`#refractionMode`) |
| `refractionType <solid\|thin>` | what `volume`'s thickness means: a solid volume's path length (default) or a thin shell's micro thickness (`#refractionType`) |
| `detail "<path>" <scale> [<strength> [<quality>]]` | the tiling detail multiplier over the base colour: fills `TextureSlot::Detail` and `detailScale`/`detailStrength`/`detailQuality` (`strength` defaults to `0.5`, clamped to `[0, 1]`; `scale` must be positive; `quality` is `off`, `cheap` or `full`, default `full`). The canonical writer emits the path here and adds a `textureSlot detail { ... }` block only when the binding carries extra metadata |
| `detailNormal "<path>" [<strength> [<udn\|reoriented>]]` | the tiling detail **normal** map: fills `TextureSlot::DetailNormal`, `detailNormalStrength` and `detailNormalBlend` (`blendDetailNormal`; it shares the detail layer's sampled unit 30, so a detail layer is a multiplier or a normal map) |
| `macro "<path>" <scale> [<strength>]` | the low-frequency macro variation layer: fills `TextureSlot::Macro` and `macroScale`/`macroStrength` (same defaults and clamps as `detail`); the writer emits it as a path line, with a slot block only for metadata |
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

A worked tour with nine complete surfaces - from a stone wall to a PBR panel - is in §3.3.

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

### 3.3 A tutorial in nine surfaces

The tables above are the reference. This is the working half: nine complete surfaces, one
idea apiece, each followed by what the parser and `toMaterial()` actually make of it. Every
one can be pasted into a `.lss` file as it stands, and `SurfaceScriptTests.cpp` parses them
on every run, so the manual cannot drift from the parser.

Three ideas carry nearly all of it:

- **A surface is state; a stage is a pass.** Everything before the first `stage` block
  describes the surface as a whole - its flags, culling, depth policy, blending, queue and
  sampler. A `stage` block describes one draw of it. Stages are drawn in file order, and the
  `uvMod` and `deform` lists inside a stage are applied in the order they are written.
- **A surface that says nothing is glTF's default surface**: back-face culled, depth-tested
  with `lessOrEqual`, depth-writing, in the opaque queue, fog on, metallic `0`, roughness
  `1`. Painted stone, not chrome - §4 explains why a legacy surface starts that way.
- **Numbers are normalised.** Colours, factors and alphas are `[0, 1]` - `1 1 1` is white,
  `0.5` is half. A waveform is the one composite value: a kind, a base, an amplitude, a
  phase and a frequency, the trailing numbers optional (the order is in the paragraph above
  §3.1). It evaluates to
  `base + amplitude * waveform(kind, phase + frequency * t)`. The kinds are `sine` (or
  `sin`), `triangle`, `sawtooth` and `square`, and the word `wave` may be written or left
  out.

#### 3.3.1 The smallest surface that draws anything

```lss
textures/base/wall_stone
{
    stage
    {
        texture "textures/base/wall_stone.tga"
    }
}
```

The name line is what a mesh or a map calls the surface; it becomes the material's name.
`stage` opens one pass and `texture` binds one path. Nothing else is written, so every
default applies: cull `back`, depth test and write on, the opaque queue, fog on, one stage.
`toMaterial()` lifts that stage's texture into `TextureSlot::BaseColour`, so the forward pass
sees a base colour map even though no `textureSlot` block was written.

#### 3.3.2 Two passes: a base plus an additive glow

```lss
textures/sfx/teleporter
{
    surfaceParm noMarks
    cull none
    queue transparent

    stage
    {
        texture "textures/sfx/teleporter_frame.tga"
    }
    stage
    {
        texture "textures/sfx/teleporter_glow.tga"
        blend additive
        depthWrite off
        alphaGen wave sine 0.5 0.5 0 0.4
    }
}
```

- `surfaceParm noMarks` is a game flag, not renderer state: decals are not projected onto
  the surface. It travels in `MaterialDescription::surfaceFlags` for gameplay to read.
- `cull none` is `Kld::CullMode::NoCulling`, which `toMaterial()` also turns into
  `doubleSided`.
- `queue transparent` sorts the surface into the transparent queue, after the opaque pass.
- The **first stage** is the frame. It writes depth, as the substrate of the effect should.
- The **second stage** is the glow: `blend additive` (one, one) and `depthWrite off` are
  stage-level overrides of the surface state, and `alphaGen wave sine 0.5 0.5 0 0.4` pulses
  its alpha between 0 and 1 at 0.4 Hz.

The surface's own state has no blend, so the material's `alphaMode` stays `Opaque`; the glow
blends because its stage says so. If the whole surface is meant to count as blended - for
pipelines and for sorting - put `blend additive` at surface level instead, where it also
promotes the queue from `opaque` to `transparent`.

#### 3.3.3 A scrolling, pulsing sky

```lss
textures/sfx/sky_clouds
{
    surfaceParm sky
    surfaceParm noMarks
    cull none
    fog off
    sampler bilinear repeat

    stage
    {
        texture "textures/sfx/cloud_layer.tga"
        uvMod scroll 0.02 0.01
        uvMod scale 2 2
        colourGen wave sine 0.75 0.25 0 0.1
    }
}
```

- `surfaceParm sky` marks the dome; `cull none` because it is seen from the inside, and
  `fog off` because fogging a sky box is how the horizon turns grey.
- `sampler bilinear repeat` is the surface's sampler: every stage that does not state its
  own inherits it. One line instead of one per stage is the reason the directive exists
  (§3.1 has the binding order: binding, then material, then default).
- `uvMod scroll 0.02 0.01` then `uvMod scale 2 2`: the list is ordered, so the coordinates
  are scrolled first and scaled afterwards. Scaling by 2 halves the apparent tile size.
- `colourGen wave sine 0.75 0.25 0 0.1` breathes between 0.5 and 1.0 at one cycle per ten
  seconds (`base 0.75`, `amplitude 0.25`, `phase 0`, `frequency 0.1`).

A tint without a wave is `colourGen exact 0.6 0.8 1.0`; a flat alpha is
`alphaGen constant 0.35`. `uvSource lightmap` or `uvSource environment` selects the
light-map or a reflection coordinate set for the stage instead of the mesh's first UV set.

#### 3.3.4 An animated liquid

```lss
textures/liquids/lava
{
    surfaceParm lava
    surfaceParm noMarks
    surfaceParm nonSolid

    stage
    {
        textureAnimation "textures/liquids/lava_0.tga" "textures/liquids/lava_1.tga" "textures/liquids/lava_2.tga" "textures/liquids/lava_3.tga" 8
        deform wave 3 sine 0 0.25 0 0.1
        uvMod scroll 0.1 0.15
        colourGen exact 1 0.55 0.2
    }
}
```

- `textureAnimation` replaces `texture` for an animated stage: a frame list and a rate in
  frames per second. The paths join the same script-local path table as any `texture`, and
  `resolveTexturePaths()` resolves all of them in one pass (§3.1); the stage's single
  `texture` stays unbound.
- `deform wave 3 sine 0 0.25 0 0.1` displaces the vertices by the waveform; `3` is the
  spread - Quake's `div` for the waveform forms, the radius for `bulge` - stored on the
  `Deform` for the vertex stage to consume. The sibling forms are
  `deform normal <spread> <waveform>`, `deform bulge <spread>`,
  `deform move <x> <y> <z> <waveform>` and `deform autoSprite`. A deformation is a *stage*
  directive here, not a surface one, because a second pass over the same vertices may want
  a different displacement.
- `uvMod scroll 0.1 0.15` moves the texture itself, so the lava flows inside the mesh rather
  than with it.
- `colourGen exact 1 0.55 0.2` multiplies the texture by a constant orange glow.
- `surfaceParm lava` and `surfaceParm nonSolid` are the gameplay side: damaging liquid that
  collision ignores.

#### 3.3.5 A banner that moves

```lss
textures/sfx/banner
{
    surfaceParm castShadow
    surfaceParm noLighting
    cull none

    stage
    {
        texture "textures/sfx/banner.tga"
        deform wave 4 triangle 0 0.15 0 2
        uvMod turbulent 0.08 0 0
    }
}
```

- `surfaceParm noLighting` sets `MaterialDescription::unlit`: the surface is drawn as
  texture times colour, and no light reaches it.
- `surfaceParm castShadow` puts it in the shadow pass; `cull none` because a banner is two
  triangles that are read from both sides.
- `deform wave 4 triangle 0 0.15 0 2`: a triangle wave, spread 4, oscillating ±0.15 at
  2 Hz. The waveform is `triangle`, so the motion reverses at the peaks instead of snapping
  back like a sawtooth.
- `uvMod turbulent 0.08 0 0`: the three numbers are the turbulent warp's scale and the two
  legacy arguments Quake wrote after it; this dialect keeps the scale and the writer emits
  `0 0` for the rest.

#### 3.3.6 A decal: alpha test, polygon offset, the overlay queue

```lss
textures/sfx/bullet_hole
{
    surfaceParm noMarks
    cull none
    alphaTest greaterOrEqual 0.5
    polygonOffset -1 -2
    queue overlay 1

    stage
    {
        texture "textures/sfx/bullet_hole.tga"
    }
}
```

- `alphaTest greaterOrEqual 0.5` discards fragments whose alpha is below 0.5. It is a
  cut-out, not a blend: the fragment is either drawn or not, and the material's `alphaMode`
  becomes `Mask` with `alphaCutoff` 0.5. No sorting is needed for a cut-out surface.
- `polygonOffset -1 -2` pulls the decal towards the camera by a slope-scaled factor and a
  constant, which is what stops it fighting the wall it lies on for depth. It is a material
  property here because a decal is a material.
- `queue overlay 1` draws it with the overlay queue and a bias of 1, which orders it among
  the other overlays. `banner` and `portal` are accepted as Quake spellings of `overlay`
  (§4).
- `surfaceParm noMarks` keeps other decals off this one; `cull none` because a decal quad
  can be seen from either side.

#### 3.3.7 A glass pane: alpha blending

```lss
textures/base/window_glass
{
    surfaceParm trans
    cull none
    blend alpha
    depthWrite off

    stage
    {
        texture "textures/base/window_glass.tga"
        alphaGen constant 0.35
    }
}
```

- `surfaceParm trans` is the Quake marker for a translucent surface; on its own it promotes
  `alphaMode` to `Blend`.
- `blend alpha` states the blend itself (source alpha, one minus source alpha). Two
  consequences follow without writing them: the material's `alphaMode` is `Blend`, and the
  parser moves the queue from `opaque` to `transparent`, because a blended surface drawn in
  the opaque pass would be drawn before the wall behind it. A `queue` line is only needed to
  choose a different queue or to set a bias.
- `depthWrite off` keeps the pane from hiding the transparent surfaces drawn after it.
- `alphaGen constant 0.35` makes the whole pane 35 % opaque regardless of the texture's own
  alpha channel - the tint decides the glass, not the art.
- `cull none` because a window is seen from both sides.

The transparency checklist, in the order the questions come up: cut-out or blended? (the
previous example or this one); `depthWrite off` for anything blended; the right queue; and a
sampler of its own if the transparent surface tiles.

#### 3.3.8 A PBR surface: named slots and the core factors

```lss
textures/pbr/rusted_metal
{
    baseColour 0.82 0.78 0.72
    metallic 0.85
    roughness 0.42
    normalScale 1.2
    occlusionStrength 0.8
    parallax 0.02
    detail "textures/pbr/rust_detail.png" 8 0.6
    macro "textures/pbr/rust_macro.png" 0.25 0.4
    clearcoat 0.15 0.1 0.7

    textureSlot baseColour
    {
        texture "textures/pbr/rusted_metal_base.png"
        sampler trilinear repeat
    }
    textureSlot metallicRoughness
    {
        texture "textures/pbr/rusted_metal_mr.png"
    }
    textureSlot normal
    {
        texture "textures/pbr/rusted_metal_normal.png"
        factor 1.2
    }
    textureSlot heightMap
    {
        texture "textures/pbr/rusted_metal_height.png"
    }
    textureSlot occlusion
    {
        texture "textures/pbr/rusted_metal_ao.png"
        factor 0.8
    }
}
```

- The scalar lines are the core metallic-roughness properties: `baseColour` (RGB, optional
  A), `metallic`, `roughness`, `emissive`, `emissiveStrength`, `normalScale`,
  `occlusionStrength`.
- `parallax 0.02` is the height scale in tangent-space metres; optional trailing switches are
  `steps <n>`, `selfShadow <strength>`, `curvature <x> <y>`, `silhouette` and `curved`. When
  the scale is non-zero the forward shader runs a bounded SPOM march on `TextureSlot::HeightMap` and shifts the base UV
  (and everything sampled with it) before shading; with no height map bound, the height is zero
  and the UV is untouched. `MaterialDescription` also carries the SPOM extras:
  `parallaxSilhouetteClip`, `parallaxCurvedHorizon` + `parallaxCurvature`,
  `parallaxSelfShadow` and `parallaxSteps`; the shader discards clipped fragments,
  self-shadows the direct term and writes the marched hit depth through `SV_Depth`. That is why
  the example binds the height map slot.
- `detail "textures/pbr/rust_detail.png" 8 0.6` fills `TextureSlot::Detail` and sets the
  tiling multiplier (8) and the strength (0.6). `macro ... 0.25 0.4` does the same for the
  low-frequency `TextureSlot::Macro`. Both are multipliers over the base colour, white being
  identity, so the art is authored as a neutral patch with the detail painted into it.
- A `textureSlot <slot> { ... }` block binds one named slot. The vocabulary is the 19 glTF
  PBR slots plus the legacy seven, and the block accepts `texture`, `sampler`, `texCoord`,
  `uvTransform`, `factor`, `textureOp`, `textureMapping`, `mappingAxis`, `texFlags` and
  `stack` - the same metadata a stage carries.
- A `factor` on the `normal` or `occlusion` slot is that slot's scale: `toMaterial()` copies
  the normal slot's factor into `normalScale` and the occlusion slot's factor into
  `occlusionStrength`, so the factor in the block wins over the scalar line with the same
  number. Here both say 1.2 and 0.8; the slot would win if they disagreed.
- `clearcoat 0.15 0.1 0.7` is an extension family: factor, roughness, normal scale. The
  others are `sheen <r> <g> <b> <roughness>`, `transmission <f>`, `ior <f>`,
  `anisotropy <strength> <rotation>`, `dispersion <f>`, `specular <f> <r> <g> <b>`,
  `iridescence <f> <ior> <min> <max>`, `volume <thickness> <distance> <r> <g> <b>` and
  `scatter <f> <r> <g> <b> <anisotropy>` (§5.1 has the full property matrix). The refraction
  tier rides on two of its own: `refractionMode <screenspace|cubemap>` and
  `refractionType <solid|thin>`. Their
  textures are ordinary slots too: `textureSlot clearcoat`, `clearcoatNormal`,
  `clearcoatRoughness`, `iridescenceThickness` and so on. `textureLayer <slot> <stack>`
  adds a second stack layer on one slot, which is how a legacy multi-texture material
  survives the trip.

#### 3.3.9 A converted Quake material, and the writer as normaliser

```lss
textures/sfx/legacy_glow
{
    surfaceparm nomarks
    sort banner
    blendfunc add
    stage
    {
        map textures/sfx/legacy_glow.tga
        tcMod scroll 0 0.5
        rgbGen identity
        deformVertexes wave 2 sin 0 1 0 3
    }
}
```

Every line here is Quake's spelling, and it parses: keyword matching folds case
(`surfaceparm`), and the words that are genuinely different are aliases accepted by default
(`sort`, `blendfunc`, `map`, `tcMod`, `rgbGen`, `deformVertexes`). Turn them off with
`ScriptParseOptions::allowLegacyKeywords = false` and the same file is diagnosed at `sort`
and `map`, while `surfaceparm` still works because it is a spelling, not an alias.

Writing the parsed surface back out is the conversion. `writeSurfaceScripts()` emits the
canonical spelling in canonical order and drops what the model does not store (comments,
and the `rgbGen identity` that is already the default):

```text
textures/sfx/legacy_glow
{
    surfaceParm noMarks
    blendFunc add one one
    queue overlay
    stage
    {
        texture "textures/sfx/legacy_glow.tga"
        uvMod scroll 0 0.5
        deform wave 2 sine 0 1 0 3
    }
}
```

- `sort banner` became `queue overlay`: `banner` is a Quake sort name that maps onto the
  overlay queue (§4), and the writer only writes what the model holds.
- `blendfunc add` became `blendFunc add one one`, the explicit form of the additive preset.
  The surface's blend also set its `alphaMode` to `Blend`.
- `map`, `tcMod`, `rgbGen` and `deformVertexes` became `texture`, `uvMod`, `colourGen` and
  `deform`, and `sin` is written `sine`.
- The writer indents with tabs; the listing above uses four spaces per level.

#### 3.3.10 When it goes wrong: diagnostics instead of silence

A wrong line is reported with its line number and skipped; everything after it still
parses, and `parseSurfaceScripts()` returns `false` because at least one diagnostic was
produced. The message is always the same shape - the offending token in single quotes, and
the directive that would have accepted it:

| What was written | The diagnostic |
|---|---|
| `surfaceParm noSuchFlag` | `unknown surface flag 'noSuchFlag'` |
| `cull sideways` | `unknown cull mode 'sideways'` |
| `queue wobble` | `unknown render queue 'wobble'` |
| `wat is this` | `unknown directive 'wat'` |
| `blend one one one` | `blendFunc needs two or four factors` |
| `texture` with no path | `'texture' needs 1 argument(s)` |
| `uvMod turbulent 0.1` | `'uvMod' needs 4 argument(s)` |
| a `stage` line with no brace | `'stage' must be followed by '{'` |
| a `{` that is never closed | `unclosed block at the end of the file` |

The commonest first mistake is a stage directive above the first `stage` block: `texture` is
not a surface directive, so it is reported as `unknown directive 'texture'` and the stage
that follows parses without it. The second is an unquoted path with a space in it, which
splits one path into two tokens. `ScriptParseOptions::strict` turns the recovery off and
stops at the first diagnostic, for a converter that would rather fail fast (§3.2).

### 3.4 Pass-level materials: shell, grass, water

Three material models under `Lib/Lotte/Material/` are **not** `.lss` surfaces and are not converted from
one: they are pass-level models a renderer owns, each with a CPU reference its shaders transcribe.
`Material::LteShell` (shell texturing: thickness, strand mask, AO, LOD), the grass field settings
(`GFX/LteGrass.hpp`) and `Material::LteWater` (FFT ocean surface: meso normal, Fresnel, subsurface
scatter, foam, reflection) are configured through their passes' option structs (`ShellPass`,
`GrassDraw`, `WaterPass`), not through a material script. A `.lss` file describes a glTF-style
surface the forward pass draws; the shell, grass and water draws have their own uniform blocks. No
`.lss` directive exists for them, and none is needed: they are one material each, not a surface
language.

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
| `gl_*` extensions, `surfaceSprite` | **dropped** | OpenGL 1.x extensions and the sprite hint have no meaning in a shader pipeline |
| `nopicmip`, `nomipmaps`, `tessSize`, `entityMergable`, `projectionShadow`, `clampTime` | **recorded as state** (`LegacySurfaceOptions`, `.lss` surface/stage directives) | A converted asset should not silently lose its engine hints: the script keeps the switches and `LegacyPipelineState` turns them into pipeline-facing state (sampler mip policy, tessellation level, animation time clamp, billboard flag), so a renderer can honour or ignore them by name |
| `q3map_*` directives | **dropped** | Map *compiler* directives (light, lightmap scale, terrain...). They are not runtime data at all; a map converter writes them to its own settings |
| `videomap`, `tcGen environment` cubemap | **dropped as written**, `uvSource environment` exists | A shader samples a reflection; a `videomap` played a video through texture units. The environment *source* is the honest equivalent and is implemented as a UV source, not as the GL1 cubemap hack |
| `lightmap` stage, `fogparms`, `skyparms`, `portal` | **state only, machinery deferred** | The model can express "this pass samples the light map" and "this surface is a portal", but there is no light-map pass, no sky renderer and no portal renderer yet. Recording the vocabulary without pretending to implement it is the point |
| `deformVertexes autosprite2` | `autosprite2` stage switch (recorded in `LegacySurfaceOptions`) | Kept as the billboard flag `LegacyPipelineState::billboard`; `autoSprite` remains the generic deform |

Two deliberate *additions*: `depthTest`/`depthWrite`/`alphaTest` are surface-level, not
global, because a material that cannot state its own depth policy forces every caller to
special-case it; and `polygonOffset` is a material property because decals are materials.

## 5. glTF 2.0: what the importer does

The mapping is the definition, and it lives next to the conversion
([`LteGltfIO.cpp`](../../Plugins/Gltf/LteGltfIO.cpp)) as well as here:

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
a stage for that stage's texture. The forward pass consumes those descriptions through
`ForwardPass::materialSamplerDescriptions` and binds them in the 16 sampler slots the shader
declares (D3D11/12's per-stage cap): core maps own a slot each, extension companion textures share
a feature-family slot (the first bound slot resolves it), and detail/macro/height have their own;
`[forwardpass][sampler]` pins the mapping.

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

**Emissive units.** `emissiveFactor * emissiveStrength` is measured in reference whites of
`Material::EmissiveReferenceNits` (100 nits): the fragment shaders (`lambert.frag.hlsl`,
`wboit_common.hlsl`) multiply the authored product by that constant, so an authored white `1.0` at
strength 1 is a 100-nit emitter - 555x middle grey and above the default bright-pass threshold at
exposure 1 - instead of a wash that only lightens a lit surface. `Material::MinEmitterNits` is the
stated emitter floor (one reference white), `emissiveRadiance` returns the nits and `isEmitter`
answers whether a material clears it. The bright pass compares in exposed units
(`BloomSettings::threshold`, `bloomPrefilter(..., exposure)`), so the effective scene-radiance
threshold is `threshold / exposure`: a 100-nit emitter glows at exposure 1 and sits on middle grey
in a 100-nit scene, where the adapted exposure is `0.18 / 100` (`[material][emissive][lighting]`,
`[bloom][postchain][exposure]`).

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
   `displacement`, `lightmap`, `reflection`, `unknown`, and `detailNormal` - the tiling
   tangent-space detail normal map, blended into the base normal by `blendDetailNormal`),
   with `TextureSlotCount = 29`
   (the first `MaterialUniformSlotCount = 20` are the forward-pass uniform slots), name tables and
   `textureSlotChannelContract()`, kept in sync with the forward-pass binding slots. Per-slot
   `KHR_texture_transform` affine maps and `texCoord` set selection are carried in
   `MaterialSurfaceUniforms`; `detail` (slot 19) is bound at sampled-texture slot 30 (what the
   slots cost and which channels may share a texture is @ref doc_texture_slots) and its
   strength/scale travel in `MaterialSurfaceUniforms::detail` (`x`/`y`), blended by
   `lambert.frag.hlsl` with the same formula as `Lotte::Material::blendDetail`.
   `detailNormal` shares that same unit 30 when the material's `detail.w` (normal strength)
   is above zero - the fragment table is full, so the detail layer reads as a colour
   multiplier *or* as a normal map (`detailNormal` sets the strength and the blend,
   `normalBlend` in `DetailSettings`).
2. **Texture authoring directives.** A `textureSlot <slot> { ... }` block binds a path,
   sampler, UV transform, coordinate set and factor to a named slot (`texture`, `sampler`,
   `texCoord`, `uvTransform`, `factor`); `resolveTexturePaths()` resolves slot paths and the
   canonical writer round-trips them.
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
`Shaders/transmission.comp.hlsl` (pass).

**The refraction tiers.** `KHR_materials_transmission`/`volume` do not say *where* the
transmitted light is looked up or *what* `thickness` measures when the volume is a shell, so two
core fields carry it (roadmap §5.6): `refractionMode` (`screenspace` default, or `cubemap` — the
environment cube along the refracted direction, the cheap tier that needs no transmission pass)
and `refractionType` (`solid` default: `thickness` is the path length the march steps and
Beer-Lambert absorbs over; or `thin` — a shell: no offset, the transmitted radiance is the
background at the entry pixel, and `thickness` is a **micro thickness** the absorption alone
uses). A zero thickness is glTF's thin-walled surface in either type: no offset, no absorption.
`RefractionMode`, `RefractionType`, `Material::refractionOffsetLength` and
`Material::refractionAbsorptionLength` are the names; the `.lss` spellings are in §3.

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
shininess, blend flags and *stacks* of textures. [`LteAssimpMaterial.hpp`](../../Plugins/Assimp/LteAssimpMaterial.hpp)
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
was postponed while the importer proved itself: it started behind a `GLTF=1` switch on
`Lotte.pro`, and **the switch is gone - the importer is the glTF plugin now**
([`PLUGINS.md`](../PLUGINS.md), [`mod_gltf`](../../Plugins/Gltf/README.md)).

`Plugins/Gltf` (library `LotteGltf`) links fastgltf, simdjson and simdutf itself, and
`Lotte.pro` mentions none of them: `libLotte.so` contains no glTF code at all. The harnesses
and the converter opt in by including `Plugins/Gltf/Gltf.pri`, which is the same one-line
change the switch asked for, without the switch. The importer's assertions (`[gltf]`) run
against the plugin.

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
channels, and uploads updated baked vertex ranges; a clipped joint node also drives the skin
palette (the last bullet below), so the plan below keeps the boundary honest:

- **Hard skinning only.** Four influences per vertex, weights normalised at import. Soft
  skinning is not a feature this engine will carry: it buys nothing a rigid palette does not,
  and it costs a second bone transform per joint.
- **The joint palette is a device-side buffer, and a UBO cannot be it.** A mat4 palette is
  64 bytes per joint, so 256 joints is exactly 16 KiB - the floor the APIs guarantee
  (`VkPhysicalDeviceLimits::maxUniformBufferRange` and the GL 3.3 minimum). One 256-bone
  character would consume a draw's entire uniform budget, and per-draw palette rebinding
  would break batching on top of that. Hence two storage forms behind one payload:
  - **SSBO (primary)**: one `mat4` per joint (four `float4` columns), indexed by joint id - the
    natural form, and the one `UploadedSkinPalette` records. A dual-quaternion palette is the
    same buffer at eight floats a joint (`SkinPaletteForm::DualQuaternion`).
  - **`RGBA32F` texture (fallback)**: a matrix is **four `RGBA32F` texels** - column `c` of
    joint `j` at texel `(c, j)`, 128 bits per texel and 512 bits per matrix - and the vertex
    shader loads the four `vec4`s and assembles the `mat4`. No packed quaternion, no
    reconstruction arithmetic: the texel *is* the column. The same image carries a **dual
    quaternion** in **two texels** (the real part and the dual part, 8 floats, 256 bits), so the
    fallback is representation-agnostic - 4 texels for a matrix, 2 for a dual quaternion - and
    `UploadedSkinPaletteTexture` uploads it at sampled-texture slot `SkinPaletteTextureSlot`
    (`Gfx::SkinPaletteTextureSlot`, 15), which the forward pass leaves free and which sits in
    the 16 units a vertex stage is guaranteed.

  Both are the same bytes in a different envelope, which is why the engine writes one and
  reads the other without a second data model. It is the same "SSBO, texture fallback" idiom
  the clustered light assignment already uses.
- **Matrices first, dual quaternions as the opt-in second.** A mat4 palette is the industry
  default and covers ~95% of cases, so it is the default here too (`SkinPaletteForm::Matrix`).
  A dual quaternion is 8 floats instead of 16 and blends better across joints, at the cost of a
  per-joint conversion and of losing scale and shear (the encoding is rotation plus
  translation) - which is why it is the ~5% path: high-quality hero and cinematic rigs opt in,
  everything else pays neither the conversion nor the bandwidth. `DualQuaternion::fromMatrix()`
  / `toMatrix()` are the CPU encode and decode; the dual-quaternion vertex modules blend the
  quaternions (sign-aligned, normalised once) and convert once, the same arithmetic
  `Shaders/skin_common.hlsl` implements for the GPU. The SSBO stays the default binding for
  both payload forms; the texture is the fallback for both.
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
  `Gfx::SkinPalette` composes `jointWorld * inverseBind` per joint and encodes dual quaternions,
  `UploadedSkinPalette` records the SSBO (matrix or dual quaternion) and
  `UploadedSkinPaletteTexture` the `RGBA32F` fallback image (four texels a matrix, two a dual
  quaternion), `Shaders/skin_common.hlsl` is the one gather the four vertex permutations share
  (`lambert_skinned[_dq][_tex].vert`, and the same four for `lambert_morph_skinned` and both
  shadow casters), and `Gfx::ForwardPass` / `Gfx::ShadowPass` expose `createSkinned` /
  `createMorphedSkinned` with a `SkinPaletteForm` and a `SkinPaletteBinding`, each skinned
  `record()` overload uploading the palette it binds and refusing a palette of another form or
  binding with `std::logic_error`. **The playback bridge** is `Scene::SceneSkinNode`
  (`Scene/LteSceneSkin.hpp`): it holds the skin's joints in `JOINTS_0` order and its bind
  matrices (`Asset::readInverseBindMatrices`), and recomposes the palette whenever an animated
  joint's world transform moved - the clip that drives the joint nodes is the same
  `SceneAnimationManager` path every other TRS clip uses, so there is no skin-keyframe layer.
  The Sandbox plays node TRS and material base-colour pointer clips by refreshing baked
  world-space vertex ranges (`UploadedMesh::recordVertexUpdate`) and the material surface, and a
  skinned primitive is re-baked through that palette the frame a joint moved (`RiggedFigure`,
  `Fox` and `RecursiveSkeletons` animate that way). Morph weights have the
  `UploadedMorphTargets`/morph vertex path above. What is still open is the *GPU* skinned draw
  for the full material path: the skinned vertex modules interpolate position, normal and
  colour only - no UV, no tangent - so they serve an untextured material. Every palette variant
  already shares the *same* fragment module (`lambert.frag`, `shadow.frag`), so the difference
  is entirely vertex-stage: giving them UV and tangent is a change to the four vertex bodies,
  and a deferred layout (one fragment pass over a G-buffer, animated geometry fed by a matching
  vertex stage) would make that difference even cheaper. That decision is deferred; it is a
  pipeline variant decision either way, not a missing mesh path.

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

[`LteVertexFormat.hpp`](../../Lib/Lotte/GFX/LteVertexFormat.hpp) therefore does what Direct3D's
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
11-11-10), morph-target channels and arbitrary N-stream descriptors. Per-instance channels are
no longer absent: `Kld::VertexStepMode::Instance` puts an attribute on the per-instance stream
(vertex binding 1, `VertexDescriptor::instanceStride`, step rate 1) and
`VertexLayoutBuilder::withInstance` builds one. Each remaining item is a change to one small
layer, not a redesign.

### 8.2 Morph targets: CPU seam and shader path

Morph (blend-shape) animation - a face whose nose, jaw and chin follow sliders - is supported
without a second mesh type. glTF expresses it as `primitives[].targets[]` (an array of attribute
deltas) plus `mesh.weights` and per-node `weights`; the importer records all three in
`GltfMorphTarget`/`GltfMesh::weights`, and `Gfx::MorphTargetSet` owns the deltas, clamped weights
and CPU weighted sum.

- **A target is per-vertex deltas, not a struct.** `Gfx::UploadedMorphTargets` packs weights first,
  then three `float4` texels (position, normal, tangent) per target/vertex into one storage
  buffer. Weight-only updates rewrite the prefix without re-uploading deltas.
- **Weights are uniform data, not vertex data.** A per-draw `MorphUniforms` block carries
  target/vertex counts and the delta offset; the morph buffer and block are slot 6/slot 5 of the
  morph vertex variants (`lambert_morph`, `lambert_morph_skinned`, `shadow_morph`,
  `shadow_morph_skinned`). Existing base pipelines keep their original layouts.
- **Order.** Morph deltas are applied in local space before skinning and before `ObjectUniforms`;
  zero weights skip reads and bounds checks keep invalid indices inert.
- **A slider is a UI concept.** The face-slider use case is `Gui` driving `mesh.weights`; there is
  no new asset concept, only the existing weight vector. `SceneMorphNode`/`MorphWeights` and the
  scene render adapter connect the scene weights to the upload. Instanced morph is
  `ForwardPass::createInstancedMorphed` over `lambert_instanced_morph.vert`, and the
  previous-weight half of a morph motion vector is `MorphTargetSet::rememberWeights`/
  `previousDisplacement`/`motionDelta` with `Gfx::MorphPreviousWeights`; a GPU motion-vector
  pass that consumes that buffer is still the follow-up.

### 8.3 The mesh pipeline: three inputs, one type, one file

```
glTF accessors ──► Plugins/Gltf/LteGltfMesh ──┐
aiMesh         ──► Plugins/Assimp/LteAssimpMesh ─┼──► Gfx::MeshData ──► MeshBuilder ──► Kaldi buffers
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
Plugins/Procedural/LteMaterialLibrary  (world recipes, the plugin; wood, stone, metal, masonry, ground, water, clouds, galaxy)
Lib/Lotte/Procedural/LteGuiMaterials     (GUI/theme furniture and icons, in Lotte)
                 \                    /
                  -> SurfaceMaterial = (position, signedDistance) -> MaterialSample
                 /                    \
SurfaceCanvas::shade -> GuiAtlas -> Theme   LteMaterialGpu (block+pass) / LteProceduralMaterial -> 3D forward material
```

`MaterialSample` carries linear albedo, grain height (`micro`), metalness, broad specular
(`shine`) and a Blinn-Phong gloss. `Lib/Lotte/Procedural` evaluates it on the CPU for the GUI
atlas, icons and generated textures; `Plugins/Procedural/LteProceduralMaterial.hpp` is the bridge
that turns a sample (or a procedural recipe) into the 3D `MaterialDescription`:

| Procedural channel | 3D material field | Rule |
|---|---|---|
| `albedo` | `baseColourFactor.rgb` | clamped linear RGB; alpha keeps the description's value |
| `metal` | `metallicFactor` | clamped to `[0, 1]` |
| `gloss` | `roughnessFactor` | `sqrt(2 / (gloss + 2))`, clamped; the Blinn-Phong to perceptual-roughness approximation |
| `micro` | height/normal input | retained in the packed sample for normal/parallax work; not a raw `MaterialDescription` factor |
| `shine` | GUI shading / future specular scale | not a direct glTF factor |

**Compute translation.** `Plugins/Procedural/LteProceduralMaterialEval.hpp/.cpp` packs each recipe into
`ProceduralMaterialParams` (the block itself lives in `Lib/Lotte/Procedural/LteMaterialGpu.hpp`) (144 bytes: recipe id, extent, seed, four colours, four parameter
vectors) and `Lib/Lotte/Shaders/procedural_material.comp.hlsl` evaluates the per-pixel recipes on
the device. It includes `Lib/Lotte/Shaders/procedural_noise.hlsl`, the shared HLSL transcription of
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
| `SurfaceScriptTests.cpp` | every surface and stage directive (including `sampler` extras and legacy/Assimp fields), the Quake aliases and their switch, diagnostic line numbers, recovery, a complete all-field `parse(write(parse(text)))` round trip, canonical texture-path ordering with comments dropped, script-to-material conversion, texture path resolution, the sampler resolution order, the enum name tables, and the nine example surfaces of the §3.3 tutorial (each parsed, diagnosed, and written as a fixed point) |
| `VertexFormatTests.cpp` | primitive-type byte sizes against the Kaldi bitfield, offsets and stride for a channel set, packing (`F3x16`/`F2x16`/`UN8x4`), canonical ordering regardless of insertion order, channel override/removal, and that a copied or moved layout keeps its descriptor pointing at its own array |
| `MeshDataTests.cpp` | channel packing round trips (including `F2x16` and `UN8x4` precision), refusal of a channel the layout lacks, submesh index/vertex ranges, stride-invariant vertex appends, half-float conversion |
| `MeshFormatTests.cpp` | `.lmesh` round trip (layout, bytes, indices, submeshes, name), a foreign stream refused by magic, a layout-less mesh refused on write, and the zstd device composition |
| `AssimpMeshTests.cpp` | `aiMesh` channel extraction, quad fan-triangulation, and the five-influence case capped to four and renormalised |
| `AssimpMaterialTests.cpp` | `aiMaterial` legacy colours/Phong values/state and texture stacks with per-layer blend, operation, mapping, axis, flags and wrap modes |
| `MeshUploadTests.cpp` | the two buffer creations (sizes, usages, and payloads that point at the mesh's own bytes), the view borrowing the mesh's layout, submesh→draw-range conversion, and the empty-mesh no-op |
| `SkinPaletteTests.cpp` | `jointWorld * inverseBind` composition, resizing, the four-texels-per-matrix image, the SSBO creation and update operations, and the empty-palette no-op |
| `MorphTargetTests.cpp` | delta-length validation, default/clamped weights, the weighted position/normal sums and an out-of-range vertex |
| `ShadowMapTests.cpp` | the light orthographic projection, the bilinear-weighted PCF tap and bias path, and the depth-only pass's pipeline/uniform/draw order |
| `GltfIOTests.cpp` (`Plugins/Gltf`) | material conversion and resolved state, per-texture sampler resolution, accessor metadata, primitive semantics, camera/node/skin/scene conversion, animation summaries and channel clips, the 1.0 refusal, empty and malformed input, a GLB container matching its JSON, and building a `MeshData` from a document with real vertex bytes (default and packed layouts) |

The glTF cases link the `Plugins/Gltf` plugin ([`PLUGINS.md`](../PLUGINS.md)); the
surface-script cases run in Lotte itself, because the dialect has no dependency.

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
- [`LteVertexFormat.hpp`](../../Lib/Lotte/GFX/LteVertexFormat.hpp) - the FVF-style channel set and
  the layout builder.
- [`LteMaterialModel.hpp`](../../Lib/Lotte/Material/LteMaterialModel.hpp) - the model these notes
- [`LteProceduralMaterial.hpp`](../../Plugins/Procedural/LteProceduralMaterial.hpp) and
  [`LteMaterialGpu.hpp`](../../Lib/Lotte/Procedural/LteMaterialGpu.hpp) - the procedural-sample to
  `MaterialDescription` bridge and the compute-shader material generator (§9).
  describe.
- [`LteSurfaceScript.hpp`](../../Lib/Lotte/Material/LteSurfaceScript.hpp),
  [`LteGltfIO.hpp`](../../Plugins/Gltf/LteGltfIO.hpp) and
  [`LteAssimpMaterial.hpp`](../../Plugins/Assimp/LteAssimpMaterial.hpp) - the three dialects' APIs.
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




