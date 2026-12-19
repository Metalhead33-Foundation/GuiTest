# Texture budget and shader variants {#doc_texture_slots}

*Packing channels against the 32-sampler ceiling, and the über-shader versus permutations*

Status: study note (revision 2 — 2026-12-19). Documentation only — it opens no work. It asks
two questions and answers both with the numbers this tree can measure: **which texture inputs
may share a texture** (packing rules, and what packing would actually free), and **whether the
forward shader should stay one über-shader or split into permutations** — i.e. which of the
two is the lesser evil. *Permutation* here means one module per feature combination, and the
note takes both provenances the tree has: an **offline text compile** (`ShaderGen`, embedded
words) and an **on-demand assembly of a node graph** (`SpirvAsm`, `SPIRV_ASM.md` — no
compiler, the graph is data). Audience: whoever adds a surface feature or a texture slot.

## 1. The ceiling, counted

The forward fragment module `Shaders/lambert.frag.hlsl` declares **29** sampled textures
(`Gfx::ForwardPassSampledTextureSlotCount = 29`) against a limit of **32**
(`ForwardPassSampledTextureSlotLimit = 32`) — every OpenGL profile the tree targets caps the
fragment stage at `GL_MAX_TEXTURE_IMAGE_UNITS` = 32, and NVidia's driver refuses a program
with more ("profile doesn't support more than 32 samplers"). SPIR-V to GLSL turns every
statically used image into one combined sampler, so **the number of declared slots is the
number of samplers**: 29 of 32, three units left.

| Group | Set-0 binding | Register | Slot |
|---|---|---|---|
| Shadow cascades | 0, 7, 8 | t0, t9, t10 | `shadowMap`, `shadowMap1`, `shadowMap2` |
| Spot shadow | 9 | t11 | `spotShadowMap` |
| Environment | 10 | t12 | `environmentCube` |
| Point shadow atlas | 11 | t13 | `pointShadowAtlas` (3 x 2 tiles, one binding since the atlas) |
| Cluster lights | 6 | t6 | `clusterLights` |
| Portal/mirror target | 32 | t32 | `portalTexture` |
| Core material | 1, 2, 3, 4, 5 | t1..t5 | `baseColour`, `metallicRoughness`, `normal`, `occlusion`, `emissive` |
| Height | 33 | t33 | `heightTexture` |
| Clearcoat | 17, 18, 19 | t17..t19 | `clearcoat`, `clearcoatRoughness`, `clearcoatNormal` |
| Sheen | 20, 21 | t20, t21 | `sheenColour`, `sheenRoughness` |
| Transmission / volume | 22, 23 | t22, t23 | `transmission`, `thickness` |
| Iridescence | 24, 25 | t24, t25 | `iridescence`, `iridescenceThickness` |
| Anisotropy / specular / scatter | 26, 27, 28, 29 | t26..t29 | `anisotropy`, `specular`, `specularColour`, `multiscatterColour` |
| Detail / macro | 30, 31 | t30, t31 | `detail`, `macro` |

The table is 8 view/frame slots and **21 material slots**. `Material::TextureSlot` has 28
entries: the first 20 (`MaterialUniformSlotCount = 20`) carry per-slot UV rows, `Macro` is
slot 27 with its own two factors, and the seven legacy slots (`Ambient` through `Unknown`)
are carried by the model and `.lss` but never bound by the forward pass.

Binding numbers 12..16 are *holes* left by folding the six point-shadow faces into one atlas
— they buy nothing, because the ceiling is the sampler **count**, not the highest index. The
headroom is three slots. That is the budget every future surface feature (per-light spot
arrays, area-light maps, reflection probes) spends.

## 2. What one slot costs, and what one permutation costs

They are not the same currency, and the whole study turns on that.

- **A slot** costs one combined sampler (a texture unit on GL, a descriptor of a bound
  image on Vulkan) per draw, a `BindTexture` command per slot per draw (29 per draw today,
  with the pass's 1x1 white, flat-normal and black fallbacks so unbound slots stay valid),
  and nothing in the arithmetic when the branch that reads it is a uniform branch. The hard
  limit is 32 of them.
- **A permutation** costs one shader module per feature combination, and *what produces the
  module* decides the price. The tree has two provenances (`SHADERS.md`,
  `SHADER_PROVENANCE.md`), and `SHADERS.md` rule 1 forbids only a *shading-language compiler*
  in a running process, not every producer:
  - **Text source** (HLSL/WGSL): compiled *offline* by `ShaderGen` (`dxc`/`naga` as host
    tools), the words embedded in `LotteShaders.cpp` — one embedded module per variant.
  - **Graph or bytecode**: **assembled on the fly** by `SpirvAsm` (`SPIRV_ASM.md`). Writing
    SPIR-V words is not compiling — no front end, no optimizer — and the graph is plain data
    (`lotte-spirv-graph/1`, `SpirvAsm/Graph/Graph.hpp`). The graph-to-module step
    (`SpirvAsm/Graph/CodeGen.hpp`) is the one piece still a stub (milestone v).

  Either way the module reaches every backend, because **SPIR-V is the one language all five
  accept** — only Vulkan consumes it directly. The others translate it at pipeline creation
  (`SHADERS.md` §2): GL and GLES through SPIRV-Cross to GLSL (`KaldiGLCommon/GlSpirvShader`,
  linked into `KaldiGL`/`KaldiGLES`, with the `GlslCacheCallbacks` cache keyed on the words),
  and Direct3D 11/12 through SPIRV-Cross to HLSL (`D3D::spirvToHlsl`) followed by a real
  HLSL compile to DXBC/DXIL (`D3D::compileHlsl`; `d3dcompiler_47` or `dxcompiler` on Windows,
  the vkd3d/DXC libraries under the Linux harness — no bytecode cache there). So the variant
  pays one pipeline per attachment set and state (`GraphicsPipelineCache::acquire` only
  hashes and creates), plus a GLSL translation per GL cache miss, plus an HLSL compile per
  pipeline on Direct3D. What it buys is a module that declares **only the samplers its own
  features sample**.

So the two currencies hurt in different places. A slot is a fixed *per-program* budget: 32
combined samplers, and the program of every material must fit in it. A permutation splits that
budget **per material**, at the cost of a module, a pipeline, a translation and a test surface
per variant actually used.

## 3. The channel contracts

`textureSlotChannelContract()` in `Material/LteMaterialModel.cpp` is the contract; the
sampled slots sort into four kinds by how many channels they read:

| Kind | Slots | Channels read |
|---|---|---|
| Four-channel colour | `BaseColour` | RGB sRGB colour, A opacity (alpha test reads it) |
| Three-channel sRGB colour | `Emissive`, `SheenColour`, `SpecularColour`, `MultiscatterColour` | RGB, sRGB transfer |
| Three-channel linear | `Normal`, `ClearcoatNormal`, `Detail`, `Macro` | RGB; `Detail` and `Macro` are linear multipliers with white as identity, the two normals are tangent-space |
| Two-channel | `MetallicRoughness`, `Anisotropy` | G roughness and B metallic; RG direction and B strength |
| One-channel scalar | `Occlusion` (R), `Clearcoat` (R), `ClearcoatRoughness` (G), `SheenRoughness` (A), `Transmission` (R), `Thickness` (G), `Iridescence` (R), `IridescenceThickness` (G), `Specular` (A), `HeightMap` (R) | one channel each |

Ten of the twenty-one material slots read **one channel** and nothing else. The core textures
leave channels unused by their own contract: `MetallicRoughness` reads only G and B (R and A
unused), `Occlusion` reads only R (G, B and A unused). That is five free channels before any
new authoring convention exists, and it is where the packing candidates in §5 live.

## 4. What makes a merge legal

Two maps may share one texture only when all of the following hold. Each is a way a merge
breaks silently rather than loudly, which is why they are listed as rules rather than advice.

1. **One transfer function per texture.** A hardware sRGB texture decodes *all three* RGB
   channels and leaves alpha linear. An sRGB colour map therefore cannot share its RGB with a
   linear scalar, and a linear mask cannot be stored in a texture the sampler will sRGB-decode.
   Mixing the two classes is possible only as a UNORM texture with the sRGB decode done by
   hand in the fragment shader — which costs instructions and loses the hardware's
   filter-in-linear-space accuracy at mip boundaries. **Rule: pack within one class — sRGB
   colour with sRGB colour (if any), linear scalars with linear scalars.**
2. **One UV mapping.** `uvFor(slot, uv0, uv1)` applies a per-slot affine transform
   (`MaterialSurfaceUniforms::uvRow0/uvRow1`, per slot for the first 20 slots) and a per-slot
   texture-coordinate set. A merged texture has one transform and one set, so only slots whose
   transform and set are identical can merge without baking the transform into the pixels.
   `Detail` and `Macro` are the obvious example of two maps that tile at *different* scales
   (`materialSurface.detail.y` against `materialSurface.macro.y`) and can therefore never
   share a texture.
3. **One grid and one sampler state.** A merge forces one resolution, one mip chain and one
   wrap/filter pair. A 4096 base colour merged with a 256 mask wastes memory and forces the
   mask through the colour map's mip chain; a `REPEAT` mask merged into a `CLAMP` map wraps.
4. **Channels that do not collide, and alpha that is not spoken for.** `BaseColour`'s alpha is
   opacity and the alpha-test path reads it; a scalar packed there disappears the moment a
   material is alpha-tested. Two scalars that both live in channel A (sheen roughness and the
   specular factor, today) cannot share one texture's alpha.
5. **Precision that fits.** 8-bit UNORM is the glTF standard for occlusion, clearcoat,
   smoothness and the transmission factor. Roughness banding is visible in tight specular
   peaks at 8 bits; height/displacement and thickness want 16-bit or half-float; a normal map
   wants two channels with the third reconstructed (or BC5), not three of eight bits.
6. **Compression that tolerates the neighbour.** Block compression shares every 4x4 block
   between the packed channels: a smooth mask next to a high-frequency map degrades the map
   that needs the detail, and mip generation averages all four channels together so one
   channel's contrast bleeds into the others' far mips.
7. **One lifetime.** A merged texture streams, loads and unloads as one object; the two maps
   lose independent residency and independent streaming LOD.

Beyond the rules there is a cheaper move that needs no packing at all: **bind the same image
handle to two slots** when the asset already references one image twice (glTF allows it —
`occlusionTexture` and `metallicRoughnessTexture` pointing at the same "ORM" image is the
idiom). It saves upload memory, not a sampler: two slots bound to one image are still two
texture units. To free a *slot* the two reads must be merged into one slot reading two
channels, which is exactly the packing question above.

## 5. Candidate merges, and what each would free

| Merge | Slots saved | Legal in stock glTF | What it needs |
|---|---|---|---|
| `Occlusion` R + `MetallicRoughness` G/B — the ORM idiom | 1 | Yes: glTF lets both textures name the same image | importer sees one image referenced twice, routes the three reads to one slot; the shader reads G/B/R of one sample |
| `Clearcoat` R + `ClearcoatRoughness` G | 1 | Yes: `KHR_materials_clearcoat` defines one texture with R intensity, G roughness | same detection: one image, two slots collapse to one read of R and G |
| `Clearcoat` R into `MetallicRoughness` R (free channel) | 1 | No: authoring convention | a packer or an `.lss` directive; the shader reads the unused channel of the core map |
| `Specular` A into `MetallicRoughness` A (free channel) | 1 | No | as above |
| `Transmission` R + `Thickness` G | 1 | No: two extension textures | a routing convention; both are linear scalars, same class |
| `Iridescence` R + `IridescenceThickness` G | 1 | No | as above |
| `SheenRoughness` A + `Specular` A | 0 | No | channel collision in A — not mergeable as written |
| Packed scalar mask: `Transmission` R, `Thickness` G, `Iridescence` B, `IridescenceThickness` A | 3 | No | one RGBA UNORM mask slot plus a routing table; the build-time packer is the real cost |
| `Detail` RGB + `Macro` RGB | 0 | No | rule 2 — they tile at different scales |
| `HeightMap` R into `Occlusion` A (free channel) | 1 | No | rule 5: height usually wants more than 8 bits |

The rows are alternatives, not a cumulative plan: the packed-mask row and the individual
free-channel rows compete for the same channels, so a real plan picks one per feature.

- **Without new conventions: two slots.** The ORM and the clearcoat merges are what the glTF
  schemas already intend, and the importer can detect them from one image handle appearing in
  two slots. That moves the forward pass from 29 to 27 of 32.
- **With an authoring convention (a packing step in the asset build, or an `.lss` directive
  that names the channel routing): up to eight slots** — the ten one-channel scalars fit
  into the five free core channels plus one RGBA mask, taking the material slots from 21 to
  about 13 and the pass from 29 to about 21.
- **The floor is not zero.** The sRGB colour maps (`BaseColour`, `Emissive`, `SheenColour`,
  `SpecularColour`, `MultiscatterColour`), the two normals and the two tiling multipliers are
  three-channel maps in different transfer classes; they cannot share channels without hand
  decoding. A material with every feature on will always need roughly a dozen colour and
  vector textures.

## 6. The alternatives

### 6.1 A: one über-shader with uniform branches (today)

`lambert.frag.hlsl` declares all 21 material slots and branches on the values and the feature
mask: `clearcoatFactor > 0`, `scatterStrength > 0 && transmissionFactor > 0`,
`alphaTestParameters.x` (hashed alpha), `environmentParameters.x`, `portal.x`,
`shadowParameters.x`, `spotShadowParameters.x` / `.w`, `pointShadowParameters.x` / `.w`, and
the cluster mode. One fragment module, two vertex modules (`lambert.vert`,
`lambert_skinned.vert`), and the backend creates one pipeline variant per render-pass
attachment set and blend/depth state — a Sponza frame is three `LotteForwardPass` variants.

| Pros | Cons |
|---|---|
| One code path to read, test and document; the `[shading]` parity tests pin one transcription | Every draw binds all 29 slots, unbound ones to the 1x1 fallbacks |
| No pipeline explosion, no first-use driver compile for a new material | The 32-sampler budget is **shared**: every program declares all 29 slots, so the feature *set* grows only by the three free slots or by packing |
| The GL/Vulkan parity work (`docs/graphics/SHADERS.md`) is one module | The unused lobes still sit in the instruction stream; register pressure is the worst case's |

### 6.2 B: permutations — a module per feature combination, assembled on demand

`MaterialFeature` has 11 bits: Clearcoat, Sheen, Transmission, Volume, Iridescence,
Anisotropy, Dispersion, Specular, Ior, Scatter, Detail. The extensions constrain them —
volume requires a transmitting extension, dispersion requires volume/IOR, scatter requires
transmission — which cuts the reachable masks from 2048 to **896**: seven independent bits
(128 combinations) times the seven valid states of the transmission chain. Multiplying by
the vertex stages (`lambert.vert`, `lambert_skinned.vert` = 2) and the target sets (scene
MRT, transmissive-surface MRT = 2) gives the worst case:

| Multiplier | Count |
|---|---|
| Reachable feature masks | 896 |
| Vertex stages | 2 |
| Target sets | 2 |
| **Possible variants, upper bound** | **3584** |

That number is the whole objection to a *precompiled* permutation matrix and no longer the
whole story. With the graph path the variant is **assembled when a material first needs it**,
so what a scene pays is the number of masks its materials actually use — tens, not thousands
— and the upper bound only says how many a pathological scene could provoke. A precompiled
text matrix has to embed all 3584 into `LotteShaders.cpp` (71 modules today); a graph has to
be able to *express* them.

What a permutation buys that packing cannot: **a per-material sampler budget.** A glass
material's variant declares base colour, metallic-roughness, normal, occlusion, emissive,
transmission and thickness — seven material slots instead of twenty-one; an untinted opaque
material, five. The samplers a variant leaves out are not declared, so the 32-sampler ceiling
applies per material and the **feature set can grow past 32 total slots** as long as no
single material needs more than 32 at once. That is the structural win, and it is the one
thing the shared-budget über-shader cannot do.

What it costs — this is where the graph path currently stands:

| Cost | State today |
|---|---|
| Graph → SPIR-V code generation | `SpirvAsm/Graph/CodeGen` is a stub that refuses; milestone (v) of `SPIRV_ASM.md` is "not started, not designed" |
| Expressing the BRDF as a graph | the model has six node kinds (`Output`, `Constant`, `Time`, `Add`, `Multiply`, `TextureSample`), no control flow, no mutable state, no descriptor assignment and no coercion beyond `Colour`↔`Vec4`; the nine lobes, the shadow lookups and the clustered light loop of `lambert.frag.hlsl` would all have to be node kinds or library subgraphs |
| A per-variant reference | `[shading]` pins *one* transcription of the BRDF against the CPU model; a graph turns that into a reference per node kind plus a graph-level check |
| Pipelines, translations and caches | one pipeline per (variant, attachment set, state) created on first use; GL/GLES translate to GLSL per cache miss; Direct3D translates to HLSL and then *compiles* it to DXBC/DXIL per pipeline, with no bytecode cache |
| The material model | every glTF/`.lss` material maps to a variant key *and*, eventually, to a graph: the factor block (`MaterialSurfaceUniforms`, 848 bytes, 20 uv rows) would need a graph-side model too |

### 6.3 C: the hybrid (recommended)

Split by *what changes*:

- **A permutation when the interface changes** — the vertex stage and its inputs (skinned,
  morph targets), the attachment layout (scene MRT against the transmissive-surface MRT), the
  alpha-test hashing, or the binding *set* (a different descriptor layout). A uniform cannot
  express those, and there are a handful of them: the count stays in single digits per axis.
- **A uniform branch when a value changes** — every feature lobe, every factor, which cascade
  or light is active, the cluster mode. This is what the shader does today.
- **Packing when a slot is needed and none is free** — per §4 and §5, starting with the two
  merges that stock glTF already allows.
- **A graph-assembled permutation when the feature *set* must grow past the shared budget** —
  per-material modules, assembled on demand, never a precompiled matrix of text modules.

That is the status quo for the shipped glTF PBR set plus one rule for new features, one for
the slot ceiling, and the designated exit (§7).

## 7. Verdict: the lesser evil

**Today: keep the über-shader, pack before you split. When the shared budget is exhausted:
a graph-assembled permutation per material — not a precompiled matrix of text modules.**

The argument, in one line each:

- Packing raises the **shared** budget: 29/32 to 27/32 from the two glTF-schema packs alone,
  to about 21/32 with a packer convention (§5). A per-material permutation removes the shared
  budget altogether, because a variant declares only the samplers its own features sample.
- A *precompiled* permutation matrix is the wrong shape: 896 reachable masks times 2 vertex
  stages times 2 target sets is 3584 embedded modules, and it still only helps the simple
  materials. Do not build it.
- A *graph-assembled* permutation is the right shape: assembled when a material first needs
  it, the graph is the material's own authored data — the Blender-style node material
  `SpirvAsm` exists for — and it doubles as an authoring surface, not only an optimisation.
  It is not available yet: `SpirvAsm/Graph/CodeGen` is a stub and the BRDF has to be
  expressible as graph nodes before it can produce the forward shader.
- So the order of moves: pack (§5) while the glTF PBR set fits in 32; keep uniform branches
  for the lobes; keep permutations for interface changes (vertex inputs, attachment layout,
  binding set); and when the feature set really outgrows the shared budget, build the graph
  path rather than a text-module matrix.
- A *single* material that needs more than 32 maps itself is a different problem: neither
  packing nor permutations help it, and the answer is a second pass (split the surface over
  two draws) — outside this note.

## 8. Signals that would change the verdict

Each is cheap to measure, and any of them moves the balance between the two paths:

- **`SpirvAsm` code generation lands** (`SPIRV_ASM.md` milestone v) and the graph can express
  a BRDF lobe: the cost of a graph permutation drops from "re-author the forward shader as a
  graph" to "add node kinds", and the exit in §7 stops being future work.
- **The shared budget runs out** — a feature that needs new slots with no legal merge (§5).
  The question then stops being "which channel can it share" and becomes "which materials
  should declare it at all".
- **The variant count a real scene provokes**, measured rather than guessed (a scene touching
  tens of masks, or hundreds?), for the assertion in §6.2 that on-demand assembly is cheap.
- Profile evidence that the forward shader is instruction- or register-bound for simple
  materials (the unused lobes costing time on the measured hardware), not just
  binding-bound.
- Measured first-use stalls on the `GraphicsPipelineCache` miss path, or a
  material-count-driven frame spike — the other half of the permutation price.
- A backend without the 32-sampler cap becoming a target that pays for itself — descriptor
  indexing on a Vulkan profile above 1.0; the tree's SPIR-V 1.0 / Vulkan 1.0 floor is what
  keeps that door closed today.

## 9. References

- `Shaders/lambert.frag.hlsl` - the 29 sampled-texture bindings, the per-draw uniform blocks
  and the uniform branches the study counts.
- `GFX/LteForwardPass.hpp` - `ForwardPassSampledTextureSlotCount` (29),
  `ForwardPassSampledTextureSlotLimit` (32), the slot-table comment and the fallback textures.
- `Material/LteMaterialModel.hpp` - `TextureSlot` (28 entries), `TextureSlotCount`,
  `MaterialUniformSlotCount` (20), `MaterialFeature` (11 bits), `SurfaceFlag`.
- `Material/LteMaterialModel.cpp` - `textureSlotChannelContract()`, the channel contract §3
  quotes.
- `GFX/LtePipelineCache.cpp` - `pipelineKeyFor` and `GraphicsPipelineCache::acquire`: what a
  pipeline is keyed on today.
- [`SPIRV_ASM.md`](SPIRV_ASM.md) and `SpirvAsm/README.md` - the online producer: the graph
  model, the word-level writer, and milestone (v) code generation as the stub that refuses.
- `KaldiGLCommon/GlSpirvShader.hpp` / `.cpp`, `KaldiGL/KaldiGL.pro` - SPIR-V to GLSL at
  pipeline creation with the per-word GLSL cache (`GlslCacheCallbacks`); SPIRV-Cross is
  linked into `KaldiGL` and `KaldiGLES`, so an assembled module reaches GL too.
- [`SHADER_PROVENANCE.md`](SHADER_PROVENANCE.md) - what each producer in the tree emits and
  what each backend accepts.
- [`SHADERS.md`](SHADERS.md) - the offline-compilation rule, the binding-slot contract and
  the sampler ceiling this study spends.
- [`SHADER_CACHE.md`](SHADER_CACHE.md) - the per-driver program cache and what a pipeline
  actually costs at first use.
- [`MATERIALS.md`](MATERIALS.md) - the glTF extension matrix, the feature dependencies §6.2
  uses and the named texture slots.
- [`TEXTURE_COMPRESSION.md`](TEXTURE_COMPRESSION.md) - the block formats behind §4 rule 6.
- [`RENDERING_ROADMAP.md`](RENDERING_ROADMAP.md) - §5.2 (lighting and the BRDF ladder, where the
  material feature mask is introduced) and §5.3 (shadows, including the point-shadow atlas
  that freed five bindings).
- Khronos, *glTF 2.0 Specification*, and the `KHR_materials_*` extension READMEs -
  <https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html>,
  <https://github.com/KhronosGroup/glTF/tree/main/extensions/2.0/Khronos>
- Khronos, *OpenGL 4.6 Specification* - `GL_MAX_TEXTURE_IMAGE_UNITS` (the 32-sampler
  fragment-stage limit).





