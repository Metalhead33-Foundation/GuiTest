\page mod_spirvasm SpirvAsm

# SpirvAsm

`SpirvAsm` **assembles Vulkan SPIR-V in memory from code instead of text**: no
compiler, no shading language, no build step. It is the foundation of the
node-graph-to-SPIR-V experiment, and it is the one producer in this tree that no
shading-language compiler touches.

**Status: implemented (experiment, milestones i-v + Lotte integration).** Originated on the
`spirv-asm-experiment` branch and completed on `feat/spirv-node-graph`; \ref doc_spirv_asm
records the design and verification. `Lotte` links `SpirvAsm` (`GFX/LteGraphMaterial.hpp`)
and `UnitTests` exercises both stages and the `DeferredPass` integration.

## Implemented

| File | What it is |
|---|---|
| `ModuleWriter.hpp/.cpp` | The word-level writer: instruction packing, id allocation, the module header. Nothing above it knows what a shader is |
| `BuiltinModules.hpp/.cpp` | Milestones (i)-(iii): the do-nothing compute module, the storage-buffer vertex module and the constant-colour fragment module, one comment per opcode |
| `Graph/Graph.hpp` | The node model: `PortType` (including `TextureCube`, `Texture2DArray`, `StorageBuffer`), material-graph `NodeKind` catalogue (including `RepeatLoop`, `SampleCubeLod`, `SampleTexture2DArrayLod`, read-only SSBO loads), `DynamicPort`, `CompositeNodeDef`, `Node`, `Link`, `Graph`. Data only |
| `Graph/NodeRegistry.hpp/.cpp` | The node catalogue, its name tables (`nodeKindName`/`parseNodeKind`, ...), `findGroup()` and `validateGraph()` (including cycle, group-cycle and `RepeatLoop` signature checks) |
| `Graph/BuiltinGroups.hpp/.cpp` | 51 reusable composite node groups: 21 Lotte groups (including `CascadedPcf2x2` and `RectAreaLight`) mirroring `pbr_shading.hlsl`, `ibl_common.hlsl`, `procedural_noise.hlsl`, `shadow_visibility.hlsl` and clustered punctual lights, plus 30 standard math/colour/procedural/vector/shading groups (noise, FBM, Voronoi, magic, gradients, blend modes, blackbody, wavelength, mapping, axis-angle rotation, toon diffuse), `buildLambertCoreGraph()` (with `IblMode` specialization) and `buildGbufferSurfaceGraph()` |
| `Graph/CodeGen.hpp/.cpp` | Milestone (v): `flattenGraph()`, `computeTopologyHash()` and Vulkan 1.0 SPIR-V emission (extension-free `BufferBlock` read-only SSBOs, `OpLoopMerge`/`OpPhi` structured loops, tight texture/sampler/SSBO slot allocation) returning `GeneratedLayout` |

## The rule this module lives under

No compiler is in the loop and none may be added: `dxc`, `naga` and `glslang` stay
build-time host tools (`docs/graphics/SHADERS.md` §1). This module accepts **no text input
at all** - a
module is built from C++ calls today and from the node graph tomorrow. That is what
keeps it out of `offline-shaders-experiment`'s way: the build-time pipeline still owns
"shader source exists"; this owns "no source exists and never did".

The JSON serialization of a graph is **not** here: `Sandbox/SpirvGraphJson.cpp` owns
it, because no library in this tree may include a parser. The unit tests compile that
file directly, the way they compile `ThemeJson.cpp` and `LocalizationYaml.cpp`.

## Build and test

```sh
cd build/Desktop-Debug && env MAKE=/usr/bin/make /usr/bin/make -j16 QMAKE=/usr/bin/qmake6
LD_LIBRARY_PATH=Lib/Elvavena:Lib/Euphemy:Lib/Lotte:Plugins/Gltf:Plugins/Assimp:Plugins/Procedural:Plugins/Bsp:Plugins/Jkl:Plugins/Build:Plugins/Daggerfall:Lib/Haruka:Lib/Sepha:Lib/KaldiVK:Lib/Kaldi ./UnitTests/UnitTests "[spirv]"
```

The suite is the only consumer: `libSpirvAsm.a` is linked into `UnitTests` and into
nothing that ships. `SpirvAsm` depends on SPIRV-Headers (header-only) and on nothing
else.

## TODOs and known gaps

- [x] Milestone (v): implement `Graph/CodeGen.cpp` to flatten composite groups, prune dead
      nodes, allocate tight texture/sampler bindings, compute `topologyHash` and emit
      validated Vulkan 1.0 SPIR-V (see \ref doc_spirv_asm).
- [x] Integrate `GeneratedLayout` with Lotte's runtime pipeline cache and material system
      (`Lib/Lotte/GFX/LteGraphMaterial.{hpp,cpp}`, `DeferredPass::recordGeometry()`).
- [x] Lower vertex-stage graphs (`Stage::Vertex`, `OpImageSampleExplicitLod`, `VertexOutput`).

## References

- \ref doc_spirv_asm - the design, the milestones and the open questions.
- \ref doc_shader_provenance - which toolchains can produce the SPIR-V this assembles.
- \ref doc_offline_shaders - why nothing here is a compiler.
- [`docs/graphics/SHADERS.md`](../../docs/graphics/SHADERS.md) §1 - the "no vendored
  shading-language compiler" rule.
- [`docs/PROCEDURAL.md`](../../docs/PROCEDURAL.md) §1 - the "JSON is an application
  concern" rule.
