# Texture budget and shader variants {#doc_texture_slots}

*Packing, array textures and permutations against the 32-sampler ceiling — and what deferred would change*

Status: study note - Documentation only — it opens no work. It asks
two questions and answers both with the numbers this tree can measure: **how a surface with
more maps than samplers is served** — the three levers are channel **packing**, **array
textures** with a slice-index block, and **shader permutations** — and **whether the forward
shader should stay one über-shader or split into permutations**, i.e. which of them is the
lesser evil, and what changes if deferred arrives. *Permutation* here means one module per
feature combination, and the note takes both provenances the tree has: an **offline text
compile** (`ShaderGen`, embedded words) and an **on-demand assembly of a node graph**
(`SpirvAsm`, `SPIRV_ASM.md` — no compiler, the graph is data). Audience: whoever adds a surface
feature, a texture slot or a deferred path.

## 1. The ceiling, counted

The forward fragment module `Shaders/lambert.frag.hlsl` declares **32** sampled textures
(`Gfx::ForwardPassSampledTextureSlotCount = 32`) against a limit of **32**
(`ForwardPassSampledTextureSlotLimit = 32`) — every OpenGL profile the tree targets caps the
fragment stage at `GL_MAX_TEXTURE_IMAGE_UNITS` = 32, and NVidia's driver refuses a program
with more ("profile doesn't support more than 32 samplers"). SPIR-V to GLSL turns every
statically used image into one combined sampler, so **the number of declared slots is the
number of samplers**: 32 of 32, zero headroom left.

| Group | Set-0 binding | Register | Slot |
|---|---|---|---|
| Shadow cascades | 0, 7, 8 | t0, t9, t10 | `shadowMap`, `shadowMap1`, `shadowMap2` (one atlas, three tiles) |
| Spot shadow atlas | 9 | t11 | `spotShadowMap` (one 2x2 atlas for four spot slots) |
| Environment | 10 | t12 | `environmentCube` |
| Point shadow atlas | 11 | t13 | `pointShadowAtlas` (one 6x4 multi-light atlas for four point slots) |
| IBL prefilter & BRDF LUT | 12, 13, 14 | t14..t16 | `irradianceCube`, `prefilteredCube` (6-layer `Texture2DArray`s), `brdfLutTexture` |
| Cluster lights | 6 | t6 | `clusterLights` |
| Portal/mirror target | 32 | t32 | `portalTexture` |
| Core material | 1, 2, 3, 4, 5 | t1..t5 | `baseColour`, `metallicRoughness`, `normal`, `occlusion`, `emissive` |
| Height | 33 | t33 | `heightTexture` |
| Clearcoat | 17, 18, 19 | t17..t19 | `clearcoat`, `clearcoatRoughness`, `clearcoatNormal` |
| Sheen | 20, 21 | t20, t21 | `sheenColour`, `sheenRoughness` |
| Transmission / volume | 22, 23 | t22, t23 | `transmission`, `thickness` |
| Iridescence | 24, 25 | t24, t25 | `iridescence`, `iridescenceThickness` |
| Anisotropy / specular / scatter | 26, 27, 28, 29 | t26..t29 | `anisotropy`, `specular`, `specularColour`, `multiscatterColour` |
| Detail / macro | 30, 31 | t30, t31 | `detail`, `macro` (slot 30 also carries `detailNormal` when the detail normal layer is active) |

The table is 11 view/frame/IBL slots and **21 material slots** (32 total). `Material::TextureSlot`
has **29** entries (`TextureSlotCount = 29`, including `DetailNormal`): the first 20
(`MaterialUniformSlotCount = 20`) carry per-slot UV rows, `Macro` is slot 27 with its own two
factors, and the seven legacy slots (`Ambient` through `Unknown`) are carried by the model and
`.lss` but never bound by the forward pass.

The four spot-shadow slots share one 2x2 atlas at binding 9 and the four point-shadow slots
share one 6x4 multi-light face atlas at binding 11, so the multi-light arrays spend no new
samplers. Binding numbers 15..16 are *holes* in the index range — they buy nothing, because the
ceiling is the sampler **count**, not the highest index. The headroom is zero slots; a future
surface feature (area-light maps, reflection probes) has to fold into an existing atlas or array
or replace a binding.

The first feature to spend that rule is the detail-normal map (`TextureSlot::DetailNormal`,
roadmap §5.1): it shares the detail layer's unit 30 - the forward pass binds the detail
normal there when `materialSurface.detail.w` > 0 and the colour multiplier otherwise -
because packing it into a free channel would need the two maps in one texture, and the
detail multiplier's own texture has no two spare channels.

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
    (`lotte-spirv-graph/1`, `Lib/SpirvAsm/Graph/Graph.hpp`). The graph-to-module step
    (`Lib/SpirvAsm/Graph/CodeGen.hpp`) is the one piece still a stub (milestone v).

  Either way the module reaches every backend, because **SPIR-V is the one language all five
  accept** — only Vulkan consumes it directly. The others translate it at pipeline creation
  (`SHADERS.md` §2): GL and GLES through SPIRV-Cross to GLSL (`Lib/KaldiGLCommon/GlSpirvShader`,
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
  two slots. That moves the forward pass from 32 to 30 of 32.
- **With an authoring convention (a packing step in the asset build, or an `.lss` directive
  that names the channel routing): up to eight slots** — the ten one-channel scalars fit
  into the five free core channels plus one RGBA mask, taking the material slots from 21 to
  about 13 and the pass from 32 to about 24.
- **The floor is not zero.** The sRGB colour maps (`BaseColour`, `Emissive`, `SheenColour`,
  `SpecularColour`, `MultiscatterColour`), the two normals and the two tiling multipliers are
  three-channel maps in different transfer classes; they cannot share channels without hand
  decoding. A material with every feature on will always need roughly a dozen colour and
  vector textures.

Packing is not the only lever for the same question: §6 examines array textures, which free
more slots than either packing case without changing the asset.

## 6. Array textures: one sampler, many maps

The third lever does not merge channels at all. Put several maps in one `Texture2DArray`, give
the material a small **index block** that says which slice each slot reads, and the shader
keeps **one sampler** for the whole array, sampling `float3(uv, slice[slot])`. A sentinel
(`-1`) means "this map is not bound", which is *stronger* than today's 1x1 fallback: a uniform
branch on the sentinel skips the fetch instead of sampling a white texel.

### 6.1 What the tree already has

| Layer | State |
|---|---|
| HAL | `OpCreateTexture2DArray`, `OpUpdateTexture2DArray`, `Kld::TextureBindingType::ArrayTexture2D`; both ops exist on all five backends, and `BACKEND_MATRIX.md` lists `OpCreateTexture2DArray` as **yes** for GL, GLES, Vulkan, D3D11 and D3D12 |
| Vulkan | `VK_IMAGE_VIEW_TYPE_2D_ARRAY` in `VkUtil`; `VkExecutorPipelines` checks that an `ArrayTexture2D` slot is bound to a 2D-array view |
| OpenGL / GLES | `GL_TEXTURE_2D_ARRAY`, `glTexImage3D` per level, `glGenerateMipmap(GL_TEXTURE_2D_ARRAY)`; **compressed array formats are refused** ("the requested array format cannot be expressed in this GL dialect") |
| Direct3D 11 / 12 | `createTexture2DArray` / `updateTexture2DArray` implemented per backend |
| Lotte | **partial**: `ResourceFactory::createTexture2DArray` (`LteResourceFactory.hpp`) and IBL 6-layer `Texture2DArray` bindings (slots 12–13) exist; only the **material-slot** array planner, `ArrayTexture2D` material binding, and slice-index block remain open |

So the HAL prerequisite is met on every backend; what is missing is Lotte's half: a factory
call, an `ArrayTexture2D` binding, a per-material slice block in `MaterialSurfaceUniforms`,
and a `Texture2DArray` sample with a *dynamic* layer coordinate (a dynamic layer is legal
everywhere; unlike an array of *samplers*, it needs no dynamic-indexing capability).

### 6.2 What a slice shares, and what it does not

| Property | Channel packing (§4) | Array slices |
|---|---|---|
| Format / transfer function | one per texture | **one per array** — still rule 1: an sRGB map and a linear mask cannot share an array either |
| Resolution, mip chain | one per texture | one per array: a 256 mask beside a 4096 colour map is padded to 4096 |
| Wrap / filter / mip mode | one sampler | **one sampler** — still rule 3: a `CLAMP` map and a `REPEAT` map cannot share an array |
| Per-slot UV transform | must be identical | **free** — the transform is uniform data (`uvRow0/uvRow1`), the slice is not |
| Channel collisions | the merge problem | **none** — every slice is a whole texture |
| Precision | per channel | one format per array: a 16F height map drags the array to 16F, or gets its own |
| Block compression | one block per texture | per slice, but one format family and **refused on GL/GLES anyway** |
| Lifetime / streaming | one texture | one allocation — slices are created, resized and freed together |
| Samplers spent | 1 per merged group | **1 per array** |
| Texture fetches spent | **fewer** (one fetch feeds several channels) | unchanged — nine slices are nine fetches |

Two rows carry the whole comparison: arrays free *bindings* but not *fetches*, and they keep
the per-slice UV transform that packing has to give up.

### 6.3 What it would free

| Array (one sampler each) | Slices | Slots → | Freed |
|---|---|---|---|
| Linear UNORM8 scalars | `Occlusion`, `Clearcoat`, `ClearcoatRoughness`, `SheenRoughness`, `Transmission`, `Thickness`, `Iridescence`, `IridescenceThickness`, `Specular` | 9 → 1 | 8 |
| sRGB colour maps | `BaseColour` (opacity in A), `Emissive`, `SheenColour`, `SpecularColour`, `MultiscatterColour` | 5 → 1 | 4 |
| Tangent-space normals | `Normal`, `ClearcoatNormal` | 2 → 1 | 1 |
| Linear multipliers | `Detail`, `Macro` (different tiling, same format — arrays allow that) | 2 → 1 | 1 |

What is left as a singleton: `MetallicRoughness` (G/B), `Anisotropy` (RG/B) and `HeightMap`
(precision). So **21 material slots become 7** and the forward pass drops from 32 to 18 of 32 —
more than packing can free, and with no authoring convention. *If the maps agree*: the grouping
key is (format, resolution, sampler state), so a set whose colour maps are 2048² and masks are
256² forms a separate array per bucket, or pads the small slices up to the big extent. The
saving is bounded by the number of bucket classes, not by the map count.

### 6.4 What it costs

- **An index block.** One integer per material slot: 21 × 4 bytes (96 bytes padded) added to
  `MaterialSurfaceUniforms` (880 today) or a small block of its own, re-uploaded per draw like
  the rest of the surface block.
- **An array planner.** The work moves from the author to the upload: group maps by (format,
  resolution, sampler), allocate arrays, upload slices (`OpUpdateTexture2DArray`), and manage
  residency — an array has to exist before the first draw that indexes it, and adding or
  streaming a material later means a new array or a re-pack. This is a new subsystem, the
  upload-time counterpart of §5's packer.
- **Padding memory.** Every slice pays the largest extent and the full mip chain of its array.
- **A dynamic layer coordinate.** The slice index travels in the texture coordinate, so each
  fetch reads a uniform and an extra coordinate component; cheap, but not free, and some
  drivers optimise a constant layer better.
- **No compressed arrays on GL/GLES.** `createTexture2DArray` refuses block-compressed formats
  there, so the colour and normal arrays would be uncompressed on the GL path (or stay
  per-texture, which keeps their samplers).
- **The fetches stay.** Nine slices are nine samples; packing nine scalar channels into three
  RGBA textures is three.
- **One sampler per array means one wrap/filter pair.** A material that mixes a `CLAMP` map
  and a `REPEAT` map needs two arrays even when format and resolution agree.

### 6.5 The three levers side by side

| | Channel packing (§4–§5) | Array slices (§6) | Permutations (§7.2) |
|---|---|---|---|
| Samplers spent | 1 per merged group, and **fewer fetches** | 1 per array; fetches unchanged | only what the variant samples |
| Authoring | the asset must be packed (glTF: ORM, clearcoat only) | none — grouping happens at upload | graph or feature key per material |
| Per-slot UV transform | must be identical | free | free |
| Format / resolution | per channel | one per array | free |
| New machinery | a channel-routing convention | an array planner + an index block | `SpirvAsm` codegen + graph BRDF |
| Moves the 32-sampler budget | yes | **yes, the most** | per material only |

Arrays win on slots per unit of authoring effort; packing wins on fetch count and on being
invisible to the asset; permutations win on the *per-material* budget and are the only one that
lets a single material exceed the shared 32 without the others paying.

## 7. The alternatives

### 7.1 A: one über-shader with uniform branches (today)

`lambert.frag.hlsl` declares all 21 material slots and branches on the values and the feature
mask: `clearcoatFactor > 0`, `scatterStrength > 0 && transmissionFactor > 0`,
`alphaTestParameters.x` (hashed alpha), `environmentParameters.x`, `portal.x`,
`shadowParameters.x`, `spotShadowParameters.x` / `.w`, `pointShadowParameters.x` / `.w`, and
the cluster mode. One fragment module paired with the forward vertex family (`lambert.vert`, four skinned
variants `lambert_skinned[_dq][_tex].vert`, `lambert_instanced.vert`,
`lambert_instanced_morph.vert`, `lambert_morph.vert`, and four skinned-morph variants), and the
backend creates one pipeline variant per render-pass attachment set and blend/depth state.

| Pros | Cons |
|---|---|
| One code path to read, test and document; the `[shading]` parity tests pin one transcription | Every draw binds all 32 slots, unbound ones to the 1x1 fallbacks |
| No pipeline explosion, no first-use driver compile for a new material | The 32-sampler budget is **exhausted** (32/32): new surface features must reuse an atlas/array or pack channels |
| The GL/Vulkan parity work (`docs/graphics/SHADERS.md`) is one module | The unused lobes still sit in the instruction stream; register pressure is the worst case's |

### 7.2 B: permutations — a module per feature combination, assembled on demand

`MaterialFeature` now has **14 bits** (`Clearcoat`, `Sheen`, `Transmission`, `Volume`,
`Iridescence`, `Anisotropy`, `Dispersion`, `Specular`, `Ior`, `Scatter`, `Detail`,
`RefractionCubemap`, `RefractionThin`, `DetailNormal`). Extension dependencies prune invalid
combinations, yet a full precompiled matrix multiplied across the vertex stage family and
target sets remains far too large to embed in `LotteShaders.cpp` (**154 embedded modules**
today across the whole renderer). With a graph assembler the variant is instead **assembled
when a material first needs it**, so a scene pays only for the masks its materials actually
use.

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
| Graph → SPIR-V code generation | `Lib/SpirvAsm/Graph/CodeGen` is a stub that refuses; milestone (v) of `SPIRV_ASM.md` is "not started, not designed" |
| Expressing the BRDF as a graph | the model has six node kinds (`Output`, `Constant`, `Time`, `Add`, `Multiply`, `TextureSample`), no control flow, no mutable state, no descriptor assignment and no coercion beyond `Colour`↔`Vec4`; the nine lobes, the shadow lookups and the clustered light loop of `lambert.frag.hlsl` would all have to be node kinds or library subgraphs |
| A per-variant reference | `[shading]` pins *one* transcription of the BRDF against the CPU model; a graph turns that into a reference per node kind plus a graph-level check |
| Pipelines, translations and caches | one pipeline per (variant, attachment set, state) created on first use; GL/GLES translate to GLSL per cache miss; Direct3D translates to HLSL and then *compiles* it to DXBC/DXIL per pipeline, with no bytecode cache |
| The material model | every glTF/`.lss` material maps to a variant key *and*, eventually, to a graph: the factor block (`MaterialSurfaceUniforms`, 880 bytes, 20 uv rows) would need a graph-side model too |

### 7.3 C: the hybrid (recommended)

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
the slot ceiling, and the designated exit (§9).

## 8. What deferred changes

The roadmap puts deferred after forward+ (`RENDERING_ROADMAP.md` §5.5), requires `shade()` to be
the same function in both paths (§3.3 of that note), and describes the intended G-buffer as
albedo plus material flags in one target, roughness and metallic in the unused channels, depth
for position reconstruction, alpha-tested opaque writing it, and blended transparency staying
forward (§5.6). Inside that frame the three levers change rank:

- **The G-buffer pass inherits the sampler ceiling unchanged.** A deferred material pass still
  samples the material's maps to *write* the G-buffer, so 32 samplers per program still apply
  there. What deferred removes is the *lighting* pass's access to material maps: it reads the
  G-buffer, not the textures.
- **A G-buffer can carry only a compact material.** Base colour, metallic, roughness, normal
  and a flag word fit; clearcoat, sheen, transmission/volume, iridescence, anisotropy, scatter
  and dispersion do not. The roadmap's answer is to keep in the forward path whatever the
  G-buffer cannot hold (§5.6) — which splits the material set into a G-buffer class and a
  forward class, a permutation by *class* rather than by feature mask.
- **Arrays become the natural fit for a deferred-texturing resolve.** If the G-buffer stores a
  material id and a later pass evaluates many materials in one program, every material's maps
  can live in a few arrays and the id selects the slice block: one program, N materials, under
  32 samplers. That is where arrays pay off most. Without deferred texturing — one draw per
  material, as today — an array buys the same per-draw saving it buys now.
- **Permutations become the natural fit for a material-id resolve's divergence.** The standard
  cure for `switch (materialId)` divergence is to bin pixels by material and run a
  per-material program: a graph-assembled permutation per material, the exit §9 already names.
- **Packing is unchanged, and the G-buffer is the same problem again.** A compact G-buffer *is*
  a channel-packing layout (albedo RGB, a scalar in A, normal z reconstructed) under the same
  §4 rules: one transfer function per target, one precision, no channel collision.
- **Detail, macro and anything that moves the surface stay a data problem.** §5.5 records that
  a G-buffer cannot defer an effect that moves the surface (parallax wants UV and height), and
  `LteDeferredDetail.hpp` records that the detail/macro resolve wants the base colour, the base
  UV and both slot bindings at resolve time. Arrays do not remove that data — they turn "the
  slot binding is available at resolve" into "the slice index is available at resolve", which
  the index block of §6.4 already is.

## 9. Verdict: the lesser evil

**Today: keep the über-shader, and fold slots in this order — arrays first where the maps
agree, packing where they cannot, a graph-assembled permutation only for a material that must
go past the shared budget or for a deferred material-id resolve.**

The argument, in one line each:

- The 32-slot budget is a per-program ceiling and all three levers move it differently. Arrays
  free the most bindings with no authoring change (21 material slots to about 7 if format,
  resolution and sampler agree, §6.3), at the price of an array planner and an index block.
  Packing is invisible to the asset and reduces fetches, but needs a channel-routing
  convention and only covers what glTF already packs for free (ORM, clearcoat: 32 to 30). A
  per-material permutation is the only lever that lets one material exceed the shared budget.
- A *precompiled* permutation matrix stays refused: 896 masks times 2 stages times 2 targets is
  3584 embedded modules, and it still only helps the simple materials.
- The permutation this note keeps is the **graph-assembled** one — assembled when a material
  first needs it, the graph is the material's own data (`SpirvAsm`), and it doubles as an
  authoring surface. Milestone (v) (`Lib/SpirvAsm/Graph/CodeGen.{hpp,cpp}`) now lowers
  Blender-style fragment/vertex graphs and nested composite groups directly to Vulkan 1.0
  SPIR-V with tight sequential texture/sampler allocation and dead-node pruning, and
  `Lib/Lotte/GFX/LteGraphMaterial.{hpp,cpp}` wires `GeneratedLayout` and `topologyHash`
  into `MaterialPipelineCache` and `DeferredPass` (branch `feat/spirv-node-graph`).
- So the order of moves: (1) the two glTF-schema merges (ORM, clearcoat) as one slot each — no
  new machinery; (2) the array planner and the slice index block — the biggest slot lever;
  (3) packing by convention (a channel-routing mask, §5) for what arrays cannot take: mixed
  formats, mixed sampler states, compressed arrays on GL; (4) uniform branches for the lobes,
  because they are values; (5) permutations for interface changes (vertex inputs, attachment
  layout, binding set), and a graph-assembled per-material variant when a material must exceed
  the shared budget — which is also the answer a deferred material-id resolve wants (§8).
- A *single* material that needs more than 32 maps itself is a different problem: neither
  packing, arrays nor permutations help it, and the answer is a second pass (split the surface
  over two draws) — outside this note.

## 10. Signals that would change the verdict

Each is cheap to measure, and any of them moves the balance between the two paths:

- **`SpirvAsm` code generation has landed** (`SPIRV_ASM.md` milestone v, on branch
  `feat/spirv-node-graph`): the graph emits `Output` and 4-MRT `SurfaceOutput` modules with
  tight slot allocation, dead-node pruning and `topologyHash` caching. Next signal: wiring
  `GeneratedLayout` into Lotte's runtime pipeline cache and measuring real scene variant
  counts / compile stalls.
- **The shared budget runs out** — a feature that needs new slots with no legal merge (§5).
  The question then stops being "which channel can it share" and becomes "which materials
  should declare it at all".
- **The variant count a real scene provokes**, measured rather than guessed (a scene touching
  tens of masks, or hundreds?), for the assertion in §7.2 that on-demand assembly is cheap.
- Profile evidence that the forward shader is instruction- or register-bound for simple
  materials (the unused lobes costing time on the measured hardware), not just
  binding-bound.
- Measured first-use stalls on the `GraphicsPipelineCache` miss path, or a
  material-count-driven frame spike — the other half of the permutation price.
- A backend without the 32-sampler cap becoming a target that pays for itself — descriptor
  indexing on a Vulkan profile above 1.0; the tree's SPIR-V 1.0 / Vulkan 1.0 floor is what
  keeps that door closed today.
- **An array-texture path in Lotte** (a factory call, an `ArrayTexture2D` binding, a slice
  index block): the HAL already has the ops on all five backends (§6.1), so this is the
  cheapest move that moves the ceiling, and the moment it exists the order of moves in §9
  starts with it rather than with packing.
- **Compressed array textures on GL/GLES** (`createTexture2DArray` refuses them today): the
  cost of the colour and normal arrays on the GL path drops from "uncompressed or per-texture"
  to "compressed like everything else".
- **Deferred shading landed** (`GFX/LteDeferredPass.{hpp,cpp}`, `gbuffer.frag.hlsl`,
  `deferred_lighting.comp.hlsl`); deferred *texturing* (storing a material id and evaluating
  many materials in one resolve) remains optional future work.

## 11. References

- `Shaders/lambert.frag.hlsl` - the 32 sampled-texture bindings, the per-draw uniform blocks
  and the uniform branches the study counts.
- `GFX/LteForwardPass.hpp` - `ForwardPassSampledTextureSlotCount` (32),
  `ForwardPassSampledTextureSlotLimit` (32), the slot-table comment and the fallback textures.
- `Material/LteMaterialModel.hpp` - `TextureSlot` (29 entries), `TextureSlotCount`,
  `MaterialUniformSlotCount` (20), `MaterialFeature` (14 bits), `SurfaceFlag`.
- `Material/LteMaterialModel.cpp` - `textureSlotChannelContract()`, the channel contract §3
  quotes.
- `GFX/LtePipelineCache.cpp` - `pipelineKeyFor` and `GraphicsPipelineCache::acquire`: what a
  pipeline is keyed on today.
- [`SPIRV_ASM.md`](SPIRV_ASM.md) and `Lib/SpirvAsm/README.md` - the online producer: the graph
  model, the word-level writer, and milestone (v) code generation as the stub that refuses.
- `Lib/KaldiGLCommon/GlSpirvShader.hpp` / `.cpp`, `Lib/KaldiGL/KaldiGL.pro` - SPIR-V to GLSL at
  pipeline creation with the per-word GLSL cache (`GlslCacheCallbacks`); SPIRV-Cross is
  linked into `KaldiGL` and `KaldiGLES`, so an assembled module reaches GL too.
- [`SHADER_PROVENANCE.md`](SHADER_PROVENANCE.md) - what each producer in the tree emits and
  what each backend accepts.
- [`SHADERS.md`](SHADERS.md) - the offline-compilation rule, the binding-slot contract and
  the sampler ceiling this study spends.
- [`SHADER_CACHE.md`](SHADER_CACHE.md) - the per-driver program cache and what a pipeline
  actually costs at first use.
- [`MATERIALS.md`](MATERIALS.md) - the glTF extension matrix, the feature dependencies §7.2
  uses and the named texture slots.
- [`TEXTURE_COMPRESSION.md`](TEXTURE_COMPRESSION.md) - the block formats behind §4 rule 6.
- `Lib/Kaldi/KaldiOperation.hpp` - `OpCreateTexture2DArray`, `OpUpdateTexture2DArray` and
  `TextureBindingType::ArrayTexture2D`, the array vocabulary §6.1 counts on.
- `Lib/KaldiGLCommon/GlExecutorResources.cpp` (array creation, the refusal of compressed array
  formats), `Lib/KaldiGLCommon/GlExecutorMapping.hpp` (`GL_TEXTURE_2D_ARRAY`),
  `Lib/KaldiVK/VkExecutorResources.cpp`, `Lib/KaldiVK/VkExecutorPipelines.cpp` (2D-array view check),
  `Lib/KaldiD3D11/D3D11ExecutorResources.cpp`, `Lib/KaldiD3D12/D3D12ExecutorResources.cpp` - the five
  backends' array-texture implementations.
- [`BACKEND_MATRIX.md`](BACKEND_MATRIX.md) - `OpCreateTexture2DArray` answered yes on all five.
- [`RENDERING_ROADMAP.md`](RENDERING_ROADMAP.md) §5.5 and §5.6 - the deferred stance (after
  forward+, one shared `shade()`, the compact G-buffer, transparency staying forward) that §8
  reads.
- `GFX/LteDeferredDetail.hpp` - the deferred detail/macro resolve contract (`base colour`,
  `base UV`, slot bindings retained for the resolve).
- [`RENDERING_ROADMAP.md`](RENDERING_ROADMAP.md) - §5.2 (lighting and the BRDF ladder, where the
  material feature mask is introduced) and §5.3 (shadows, including the point-shadow atlas
  that freed five bindings).
- Khronos, *glTF 2.0 Specification*, and the `KHR_materials_*` extension READMEs -
  <https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html>,
  <https://github.com/KhronosGroup/glTF/tree/main/extensions/2.0/Khronos>
- Khronos, *OpenGL 4.6 Specification* - `GL_MAX_TEXTURE_IMAGE_UNITS` (the 32-sampler
  fragment-stage limit).





