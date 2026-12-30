# SPIR-V assembly {#doc_spirv_asm}

*Building shader modules in `uint32_t` from code - no text in, no compiler anywhere*

Status: Milestones **(i)-(v)** of §5 are implemented and tested on `feat/spirv-node-graph`.
Audience: whoever picks this up next (integrating graph-assembled material pipelines into Lotte's renderer or editor).

## 1. What this is, and what it refuses to be

`offline-shaders-experiment` moved shader compilation into the build: `ShaderGen` runs
`dxc`/`naga`, and Lotte links the resulting words. That experiment answers *"where does
the compiler run"*. It does not answer *"what if there is no shader source at all"* -
a material system, a node editor or a scripted effect wants to **build** a module, not
to compile one.

`SpirvAsm` is that second thing:

| | `ShaderGen` (offline) | `SpirvAsm` (this) |
|---|---|---|
| Input | HLSL/WGSL text | C++ calls, later a `Graph` |
| Compiler | `dxc`, `naga` (host tools) | **none** |
| Output | `const std::uint32_t[]` linked into Lotte | `std::vector<std::uint32_t>` at run time |
| Validation | SPIRV-Tools at build time | SPIRV-Tools in the test; `spirv-val` in CI |
| Lifetime | build step | runtime, per pipeline |

**Refused, permanently:** accepting text. If a module ever needs a compiler, it belongs
to `ShaderGen`, not here. That single rule is what keeps this experiment from
re-litigating `offline-shaders-experiment`: there is no source to cache, hot-reload or
version - the graph *is* the source, and it is data.

The ambitions, in the brief's order: primarily a programmatic emitter callable from C++
(and later from JavaScript/WebAssembly through our wrappers, which is why the graph is plain data with
no `spv::` in its headers); secondarily the backend of a future Blender-style node
editor; never a production-grade shader compiler.

## 2. The layers

```text
        ┌──────────────────────────────┐
        │ GUI node editor (future)     │   Lib/Lotte/… , not started
        └──────────────┬───────────────┘
                       │ reads/writes
        ┌──────────────▼───────────────┐
        │ JSON  "lotte-spirv-graph/1"  │   Sandbox/SpirvGraphJson.cpp  (nlohmann_json)
        └──────────────┬───────────────┘
                       │ parse/serialize
        ┌──────────────▼───────────────┐
        │ Graph model + registry       │   Lib/SpirvAsm/Graph/{Graph,NodeRegistry}.hpp
        └──────────────┬───────────────┘
                       │ lower  ← milestone (v): IMPLEMENTED
        ┌──────────────▼───────────────┐
        │ flattener + SPIR-V emitter   │   Lib/SpirvAsm/Graph/CodeGen.{hpp,cpp}
        └──────────────┬───────────────┘
                       │ uint32_t words + GeneratedLayout
        ┌──────────────▼───────────────┐
        │ module writer                │   Lib/SpirvAsm/ModuleWriter.{hpp,cpp}
        └──────────────┬───────────────┘
                       │ uint32_t words
        ┌──────────────▼───────────────┐
        │ spirv-val  →  Kaldi  →  GPU  │   Kld::ShaderBinaryDescriptor
        └──────────────────────────────┘
```

Everything above the writer is replaceable; the writer is the part that is already
proven (§5). Note the direction of the JSON arrow: the **Sandbox** owns the document
format, because `PROCEDURAL.md` §1 forbids a parser inside a library. `UnitTests` compiles
`Sandbox/SpirvGraphJson.cpp` the same way it compiles `ThemeJson.cpp`, so the test
exercises the real codec rather than a copy of it.

## 3. The model, in one page

`Lib/SpirvAsm/Graph/Graph.hpp` is data only:

- `PortType` - `Float`, `Vec2`, `Vec3`, `Vec4`, `Colour`, `Mat4`, `Texture2D`, `Sampler`.
  `Colour` is a `Vec4` *with intent*: the validator lets one feed the other in either
  direction, so the editor can draw a colour picker without splitting the type system.
- `NodeKind` - the original 6 kinds (`Output`, `Constant`, `Time`, `Add`, `Multiply`,
  `TextureSample`) plus Milestone (v)'s Blender-style catalogue:
  - Sink: `SurfaceOutput` (4-MRT G-buffer matching `Lib/Lotte/Shaders/gbuffer.frag.hlsl`).
  - Inputs / parameters / resources: `ConstantFloat`, `ConstantVec2`, `ConstantVec3`,
    `TexCoord`, `Geometry`, `UniformParam`, `TextureInput`.
  - Scalar math: `FloatAdd`, `FloatSubtract`, `FloatMultiply`, `FloatDivide`, `FloatMin`,
    `FloatMax`, `FloatClamp`, `FloatMix`, `FloatSmoothstep`, `FloatPower`, `FloatSqrt`,
    `FloatAbs`, `FloatFloor`, `FloatFract`, `FloatSin`, `FloatCos`, `FloatStep`,
    `FloatNegate`, `FloatOneMinus`.
  - Vector & colour math: `Subtract`, `Divide`, `Mix`, `Clamp`, `Vec3Add`, `Vec3Subtract`,
    `Vec3Multiply`, `Vec3Scale`, `Vec3Mix`, `Vec3Dot`, `Vec3Cross`, `Vec3Normalize`,
    `Vec3Length`, `Vec3Reflect`, `CombineVec2`, `SeparateVec2`, `CombineVec3`,
    `SeparateVec3`, `CombineVec4`, `SeparateVec4`, `CombineColour`, `SeparateColour`,
    `SrgbToLinear`, `LinearToSrgb`, `Luminance`.
  - Surface & procedural helpers: `NormalMap`, `UvTransform`, `Fresnel`, `CheckerTexture`,
    `ValueNoise2D`.
  - Composite node groups: `GroupInput`, `GroupOutput`, `GroupInstance`.
  - Vertex-stage nodes (`Stage::Vertex`): `VertexInput`, `VertexTransform`, `Mat4MulVec4`,
    `Mat4MulPoint`, `Mat4MulDirection`, `VertexOutput`.
  - Transcendental, selection, derivative, LOD & forward contract nodes: `FloatExp`,
    `FloatExp2`, `FloatLog`, `FloatRsqrt`, `FloatLessThan`, `FloatSelect`, `Vec3Select`,
    `Vec4Select`, `ScreenPosition`, `DdxVec3`, `DdyVec3`, `DdxVec2`, `DdyVec2`,
    `TextureSampleLod`, `FrameLighting` (`b0` `FrameUniforms`), and `ForwardOutput`
    (5-MRT `lambert_core.frag.hlsl` sink).
- `Lib/SpirvAsm/Graph/BuiltinGroups.{hpp,cpp}` - 14 reusable pure-graph
  `CompositeNodeDef` groups mirroring `pbr_shading.hlsl`, `procedural_noise.hlsl`,
  `shadow_visibility.hlsl` and `lambert_core.frag.hlsl` (`Lotte.Pbr.GgxAlpha`,
  `DistributionGgx`, `VisibilitySmithGgx`, `FresnelSchlickRgb`, `IntegrateBrdf`,
  `SpecularMultiscatter`, `MultiBounceAO`, `HorizonFade`, `SpecularOcclusion`,
  `BlendDetailNormalRnm`, `ShadeDirectional`, `Lotte.Noise.InterleavedGradient`,
  `Lotte.Forward.DistanceFog`, `Lotte.Shadow.DirectionalPcf2x2`), plus
  `buildLambertCoreGraph()` which emits a branch-free 5-MRT `lambert_core`-equivalent
  fragment graph containing only the enabled texture slots and shading stages.
- `CompositeNodeDef { name, inputs, outputs, nodes, links }` - user-supplied reusable
  sub-graphs that may nest arbitrarily (depth limit 32; cycles rejected). `flattenGraph()`
  expands every `GroupInstance` inline, prunes nodes unreachable from the sink, and
  topologically sorts the DAG.
- `Node { id, kind, parameters, groupName }` - literals live in `parameters`, and
  `groupName` targets a `CompositeNodeDef` when `kind == NodeKind::GroupInstance`.
- `Link { fromNode, fromPort, toNode, toPort }` - port indices into the registry row or
  dynamic group port list.
- `Graph { nodes, links, groups }` with defaulted `operator==`.
- `Stage` - `Fragment` and `Vertex` (both modelled and lowered; `Stage::Vertex` uses
  `OpImageSampleExplicitLod` for vertex texture fetches).

`Lib/SpirvAsm/Graph/NodeRegistry.hpp` holds the catalogue and one name table per
vocabulary - `nodeKindName`/`parseNodeKind`, `portTypeName`/`parsePortType` - plus
`validateGraph()`, which reports `DuplicateNodeId`, `UnknownNode`, `PortOutOfRange`,
`TypeMismatch`, `CycleDetected`, `UnknownGroup`, `GroupCycle` and `DuplicateGroupName` as
structured `GraphProblem`s (never formatted text: the UI decides how to show them).
`NodeType::labelKey` is a **localisation key** (`spirv_graph.node.multiply`), never a
caption - the same rule the GUI follows.

`Lib/SpirvAsm/Graph/CodeGen.hpp` exposes `flattenGraph()`, `computeTopologyHash()`, and
`generate()`, returning both the SPIR-V 1.0 words and a reflected `GeneratedLayout`
(`stage`, `textures`, `uniforms`, `stageInputLocations`, `stageOutputLocations`,
`topologyHash`, `usesEarlyFragmentTests`, `usesFrameUniforms`, `usesVertexFrameUniforms`,
`usesVertexObjectUniforms`, `materialUniformBytes`, `outputAttachmentCount`). Live
`TextureInput` resources receive tight sequential bindings starting at
`CodeGenOptions::firstTextureSlot` using Lotte's separate-texture (`set 0`) /
separate-sampler (`set 1`) / UBO (`set 2`) convention. `topologyHash` is a 64-bit
FNV-1a hash that intentionally excludes `UniformParam` default values so material
instances share compiled binaries.

`Lib/Lotte/GFX/LteGraphMaterial.hpp` bridges `SpirvAsm` into Lotte with
`GraphBindingStorage`, `GraphMaterialCache` (keyed by combined `topologyHash`), and
`GraphMaterialInstance`, wired directly into `DeferredPass::recordGeometry()` via
`DeferredDraw::graphMaterial`.

## 4. The JSON format

`Sandbox/SpirvGraphJson.cpp` writes and reads exactly this, with `dump(2)` formatting
and a trailing newline:

```json
{
  "format": "lotte-spirv-graph/1",
  "nodes": [
    { "id": 1, "kind": "Output",   "parameters": [] },
    { "id": 2, "kind": "Multiply", "parameters": [] },
    { "id": 3, "kind": "Constant", "parameters": [1.0, 0.5, 0.25, 1.0] }
  ],
  "links": [
    { "fromNode": 3, "fromPort": 0, "toNode": 2, "toPort": 0 },
    { "fromNode": 2, "fromPort": 0, "toNode": 1, "toPort": 0 }
  ]
}
```

Rules the reader enforces, and why each one is strict:

| Rule | Reason |
|---|---|
| `format` must be exactly `lotte-spirv-graph/1` | a document from a future layout must be rejected whole, never half-read |
| `kind` goes through `parseNodeKind` | an unknown kind is an error; the format cannot invent vocabulary |
| `id`, `fromNode`, `toNode` are `uint32`; port indices are `uint8` | the model's own types, so parsing cannot silently truncate |
| `parameters` defaults to empty | a kind without literals writes nothing |
| `groupName` and `groups` omitted when empty | keeps simple graphs byte-for-byte compatible with the original schema |
| **unknown keys are ignored, missing required keys are errors** | forward-compatible for editors, strict about meaning |

`fromJson()` does **not** validate structure: `validateGraph()` does, so a hand-built
graph and a parsed one are checked by the same function, and a round trip cannot
launder an invalid graph into a valid-looking one.

The format is `nlohmann_json` today because that is what the Sandbox already uses. A
bespoke binary format is an explicit future option (§7); nothing in the model depends
on JSON.

## 5. The milestones

| | Done criterion (from the brief) | State | Where it is verified |
|---|---|---|---|
| (i) | `spirv-val` passes; under 60 words; a comment per opcode; loaded and run on a null backend | **done** | `[spirv][asm][milestone-i]`; `spirv-val` on `minimal_compute.spv` |
| (ii) | (i) plus reflection shows the SSBO binding; documented descriptor layout | **done** | `[spirv][asm][milestone-ii]`; `spirv-cross --reflect` on `storage_vertex.spv` |
| (iii) | (ii) plus a fragment stage, reflection shows the colour output, SPIRV-Cross to GLSL succeeds | **done** | `[spirv][asm][milestone-iii]`; the tree's own `GL::spirvToGlsl` |
| (iv) | 3-node graph -> JSON -> graph is `==`; schema documented; no codegen | **done** | `[spirv][graph][milestone-iv]`, `[spirv][graph][json]` |
| (v) | generate a module from a graph | **done** | `[spirv][graph][codegen][milestone-v]`; `spirv-val`, SPIRV-Cross, `GL::spirvToGlsl` |

Milestones (i)-(iii) are hand-assembled modules in `Lib/SpirvAsm/BuiltinModules.cpp`;
they are not thrown away when (v) lands - they are the reference output a generator
would have to reproduce, and the smallest documentation of the engine's conventions.

### 5.1 Milestone (i): a compute module that does nothing

Thirty-five words, and the whole file is:

```text
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %1 "main"
OpExecutionMode %1 LocalSize 1 1 1
%void = OpTypeVoid
%2 = OpTypeFunction %void
%1 = OpFunction %void None %2
%4 = OpLabel
OpReturn
OpFunctionEnd
```

Every instruction is one line of C++ with one comment (`BuiltinModules.cpp`), and
`spirv-dis` prints the same story back. The module is 140 bytes on disk, validates as
Vulkan 1.0 SPIR-V, and the test hands it to `UnitTests::Support::NullDevice` - a
`Kld::Device` that accepts every command and copies the shader words - so "runs on a
null backend" means the module crossed the HAL boundary unchanged:

```cpp
const Kld::ShaderBinaryDescriptor shader{Kld::ShaderStage::Compute, words.data(), words.size()};
Kld::GfxOp op{};
op.opcode = Kld::Opcode::CreateComputePipeline;
op.opt.opCreateComputePipeline.shader = &shader;
device.processCommandQueue({&op, 1});          // Kld::HalOk
CHECK(device.shaderWords() == words);          // byte for byte
```

### 5.2 Milestone (ii): a vertex module reading a storage buffer

158 words (632 bytes). The descriptor path is one `StorageBuffer` block at set 0 /
binding 0, a runtime array of `vec2` with `ArrayStride 8`, `VertexIndex` in and
`Position` out. The interesting parts, in the order the spec requires them:

| Instruction | Why it is there |
|---|---|
| `OpExtension "SPV_KHR_storage_buffer_storage_class"` | the `StorageBuffer` storage class is core only from SPIR-V 1.3; in a 1.0 module it must be declared. `naga` and Slang emit the same line |
| `OpDecorate %block Block`, `OpMemberDecorate … Offset 0` | an SSBO is a block with explicit member offsets |
| `OpDecorate %array ArrayStride 8` | one `vec2` is eight bytes |
| `OpDecorate %ssbo DescriptorSet 0` / `Binding 0` | **the descriptor identity**, and the only numbers the engine sees |
| `OpDecorate %gl_VertexIndex BuiltIn VertexIndex`, `… Position` | built-ins are decorations, never names |
| `OpAccessChain` + `OpLoad` + `OpCompositeConstruct` + `OpStore` | the whole body: `gl_Position = vec4(positions[gl_VertexIndex], 0.0, 1.0)` |

Checked three ways: `spirv-val` passes; `spirv-cross --reflect` reports
`ssbos[0] = {set 0, binding 0}`; the tree's own `GL::spirvToGlsl()` turns it into
`layout(binding = 0, std430) buffer …` with `gl_Position` and `gl_VertexID`.

### 5.3 Milestone (iii): a fragment module writing a constant colour

Seventy-eight words (312 bytes): `OriginUpperLeft`, a `Location 0` output, four float
constants and one `OpConstantComposite`. `spirv-cross --reflect` shows one stage output
at location 0; `GL::spirvToGlsl()` emits `out vec4` and keeps
`vec4(1.0, 0.5, 0.25, 1.0)`.

### 5.4 Milestone (iv): the node graph

`[spirv][graph][milestone-iv]` builds the three-node graph of §4 in C++, serializes
it, parses it back and compares with `operator==`; it also asserts that re-serializing
the parsed copy reproduces the document byte for byte. `[spirv][graph][registry]`
walks every kind and every port type through its name table, which is what stops the
JSON format and the model from drifting.

## 6. Things this hit, that the next person should not

Measured while building the milestones; each one cost time.

1. **`spirv.hpp11` and SPIRV-Cross's headers cannot share a translation unit.**
   SPIRV-Cross ships its own `spirv.hpp` with *unscoped* enumerators
   (`spv::DecorationBinding`), while SPIR-V-Headers' `spirv.hpp11` uses `enum class`
   (`spv::Decoration::Binding`) in the same namespace. Including both makes
   SPIRV-Cross fail inside its own headers (`'StorageClassGeneric' is not a member of
   'spv'`). The public headers here therefore carry **no `spv::` types** - modules
   travel as `std::vector<std::uint32_t>` - which lets one test file include the
   emitter, SPIRV-Tools and SPIRV-Cross together. Keep it that way.
2. **A `StorageBuffer` in a 1.0 module needs `SPV_KHR_storage_buffer_storage_class`**
   (`spirv-val`: "2nd operand of TypePointer … requires one of these extensions").
   `Uniform` + `BufferBlock` is the pre-1.3 alternative; naga and Slang choose the
   extension, and so does `BuiltinModules.cpp`.
3. **`spv::FunctionControlMask` has no `None`** - the zero value is `MaskNone`.
   Likewise every mask enum: `SelectionControlMask::MaskNone`, `MemoryAccessMask::MaskNone`.
4. **`Kld::GfxOp`'s union is named `opt`** (`op.opt.opCreateComputePipeline`), and
   `HandleId` is a plain `uint32_t`, not a struct.
5. **The build tree is the place for artefacts.** The suite writes the three modules to
   `$$OUT_PWD/shaders/spirvasm/` so the CLI checks below can be re-run on the same
   bytes; nothing is written into the source tree.

## 7. Design decisions resolved by Milestone (v) and remaining open questions

### 7.1 Types and coercion (resolved)

- **Strict** for node links, except `Colour`↔`Vec4` (same 4-component representation).
  Component packing/unpacking is explicit (`CombineVec*` / `SeparateVec*` /
  `CombineColour` / `SeparateColour`).

### 7.2 Descriptor allocation (resolved)

- **Generator-assigned tight sequential slots** for reachable `TextureInput` nodes
  (starting at `CodeGenOptions::firstTextureSlot`), using Lotte's separate-texture
  (`set 0`), separate-sampler (`set 1`), and uniform-buffer (`set 2`) convention.
  Unreachable textures and `UniformParam`s are pruned before binding allocation. The host
  consumes `GeneratedLayout` directly.

### 7.3 Control flow (partially resolved)

- The graph remains a pure straight-line DAG with **nestable composite node groups**
  (`CompositeNodeDef`), flattened inline with zero call overhead. The only branch emitted
  is an optional structured `OpKill` on `SurfaceOutput::alphaCutoff`; when `alphaCutoff`
  is unconnected, `EarlyFragmentTests` is emitted instead.

### 7.4 Serialization (unchanged)

- JSON (`lotte-spirv-graph/1`) remains the authoring format; `groups` and `groupName` are
  omitted when empty. A cooked binary format remains a future option.

### 7.5 Consumers (Lotte wired)

- **C++ / `UnitTests` / `Lotte`**: `Lotte` links `MhLib::SpirvAsm` and exposes
  `LteGraphMaterial.hpp` (`GraphMaterialCache`, `GraphMaterialInstance`) wired into
  `DeferredPass::recordGeometry()`. JavaScript bindings and a GUI node editor remain
  future steps.

### 7.6 What "Output" means per stage (resolved)

- Fragment graphs choose between `Output` (single RGBA target at `location 0`) and
  `SurfaceOutput` (4-MRT G-buffer matching `gbuffer.frag.hlsl` and `lambert.vert.hlsl`
  stage input locations `0..6`).
- Vertex graphs use `VertexInput`, `VertexTransform` (`b0`/`b4`), matrix math
  (`Mat4MulVec4`, `Mat4MulPoint`, `Mat4MulDirection`), and `VertexOutput` (`BuiltIn Position`
  plus lazy `VsOutput` locations `0..6`), using `OpImageSampleExplicitLod` for vertex
  `TextureSample` fetches.

## 8. Build, run, verify

```sh
# build
cd build/Desktop-Debug && /usr/bin/qmake6 ../../Project.pro
env MAKE=/usr/bin/make /usr/bin/make -j16 QMAKE=/usr/bin/qmake6

# the suite (the only consumer of libSpirvAsm.a)
LD_LIBRARY_PATH=Lib/Elvavena:Lib/Euphemy:Lib/Lotte:Lib/Haruka:Lib/Sepha:Lib/KaldiVK:Lib/SpirvAsm \
    ./UnitTests/UnitTests "[spirv]"

# the CLI checks, on the bytes the suite just validated
cd UnitTests/shaders/spirvasm
spirv-val --target-env vulkan1.0 minimal_compute.spv
spirv-val --target-env vulkan1.0 storage_vertex.spv
spirv-val --target-env vulkan1.0 constant_fragment.spv
spirv-dis storage_vertex.spv                       # the module, instruction by instruction
spirv-cross storage_vertex.spv --reflect           # ssbos[0] = set 0, binding 0
spirv-cross constant_fragment.spv --version 450    # out vec4, location 0
spirv-cross storage_vertex.spv --hlsl --shader-model 50 | head -1   # register(u0)
```

## References

- [`SHADER_PROVENANCE.md`](SHADER_PROVENANCE.md) - which toolchains emit what this
  assembles by hand, and why no compiler is in the loop.
- [`OFFLINE_SHADERS.md`](OFFLINE_SHADERS.md) - the build-time compiler this does not
  replace.
- [`SHADERS.md`](SHADERS.md) - the authoring policy and the descriptor conventions.
- `Lib/SpirvAsm/README.md` - the file table and the module's own rules.
- [`SHADERS.md`](SHADERS.md) §1 - "no vendored shading-language compiler" (rule 4).
- [`../PROCEDURAL.md`](../PROCEDURAL.md) §1 - "JSON is an application concern".
- `Lib/Kaldi/KldDevice.hpp` - the two virtual functions a null backend has to implement,
  which is why milestone (i)'s "runs on a null backend" was cheap.
