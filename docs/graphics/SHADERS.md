# Shader pipeline {#doc_shaders}

*HLSL or WGSL → SPIR-V, offline: what the engine authors, what compiles it, and why nothing
compiles at run time*

Status: policy - HLSL (`dxc`) is the primary shading language and WGSL (`naga`) stays supported; both compile strictly offline via `ShaderGen` (see [`OFFLINE_SHADERS.md`](OFFLINE_SHADERS.md)).
Audience: anyone authoring a shader, editing `Lib/Lotte/Shaders/shaders.manifest`, or
touching `ShaderGen`.

## 1. The pipeline

| Stage | Where | What happens |
|---|---|---|
| Authoring | game / engine code | **HLSL** (primary) or WGSL; one file per stage under `Lib/Lotte/Shaders/` (or the game's own shader folder), listed in a manifest |
| Compilation (build time) | `ShaderGen` → `dxc` / `naga` | `dxc -spirv -T <profile> -E main -fspv-target-env=vulkan1.0` for HLSL, `naga --keep-coordinate-space` for WGSL → **Vulkan SPIR-V 1.0** |
| Validation and optimization | `ShaderGen` → SPIRV-Tools | `spirv-val` against `SPV_ENV_VULKAN_1_0`, then `spirv-opt -O`; a module that fails either step fails the build. Each module then gets a report-only statistics line (instructions, resources, interface, word count, cross-compiled GLSL/HLSL text size; `--baseline` for a diff) |
| Embedding | `ShaderGen` → `LotteShaders.cpp` | one `const std::uint32_t` array per module plus an `EmbeddedShader` table, generated into the build tree and linked into `libLotte.so` |
| Lookup | `Lotte::Gfx::embeddedShader("name")` | a linear scan of that table; the name is the manifest name |
| Vulkan | `KaldiVK` | consumes the SPIR-V words as-is (`Kld::ShaderBinaryDescriptor`), no cross-compiler |
| OpenGL / OpenGL ES | `Lib/KaldiGLCommon/GlSpirvShader` | SPIR-V → GLSL through SPIRV-Cross. Desktop GL could load the module directly through `GL_ARB_gl_spirv`; that was tried and rendered black, so the translation is still the only path (§5.1) |
| Direct3D 11 / 12 | `Lib/KaldiD3DCommon/D3DSpirvShader` | SPIR-V → HLSL through SPIRV-Cross (Shader Model 5.0 / 5.1) |

The consequences that matter when authoring a shader:

- **One blob per stage serves every backend**, and it is produced before the binary
  exists. Changing a shader means rebuilding; there is no hot reload and no run-time
  compiler to fall back on.
- **SPIR-V 1.0 / Vulkan 1.0 is the floor.** `dxc` is pinned with
  `-fspv-target-env=vulkan1.0`, `naga` with `--spirv-version 1.0`, and
  `ShaderGen` validates against that environment before it embeds anything.
- The SPIR-V must stay lowerable by SPIRV-Cross to GLSL 4.x / ES 3.2 *and* to Shader
  Model 5.0/5.1. That rules out Shader Model 6 / WebGPU extension features: bindless
  and descriptor-indexing resources, wave/subgroup intrinsics, 16-bit types, dynamic
  resources. `spirv-val` catches a module that needs an optional capability, and the
  `[shader][embedded]` tests cross-compile every embedded module to GLSL so the GL
  path cannot break silently.
- **Bindings are explicit, and they are the Kaldi → Vulkan mapping.** In HLSL that is
  `[[vk::binding(0, 0)]]` (textures, set 0) and `[[vk::binding(0, 1)]]` (samplers,
  set 1); in WGSL `@group(g) @binding(b)`. Group/set 0 holds sampled textures, 1
  samplers, 2 uniform buffers, 3 storage buffers, with the portable slot number as the
  binding (the table is in \ref mod_kaldivk). Nothing auto-shifts; the attribute is the
  contract. **A `cbuffer` must therefore declare `[[vk::binding(slot, 2)]]`** - an
  undeclared `register(bN)` compiles into set 0 at binding `N`, which is where the
  sampled textures live, so the descriptor a draw binds there is an image view: Vulkan
  reads the "uniform block" out of an image descriptor, the scene's transforms come out
  as zeroes and the frame is black (the driver-side symptom is an MMU fault at address 0,
  `Xid 31`). The whole tree carried that bug until the cbuffers were moved to set 2;
  `UnitTests "[embedded]"` plus a reflection check of the embedded modules is what keeps
  them there.
- **A framebuffer effect is a compute dispatch, not a fullscreen fragment pass.** Every effect
  whose vertex stage only emitted the full-screen triangle is now a compute shader: `blur.comp`,
  the three `bloom.*` stages, `grade.composite`, the three SMAA stages (`smaa.edge`, `smaa.weights`,
  `smaa.resolve`, sharing `smaa_common.hlsl`), the IBL prefilter stages (`ibl.irradiance`,
  `ibl.prefilter`, `ibl.brdf`, sharing `ibl_common.hlsl`), `fog.fill` (the cluster-grid 3D
  storage volume fill) and `fog.comp` (the bounded view-ray composite), `fxaa.resolve`, `taa.comp`,
  `dof.comp`, the four bokeh stages (`bokeh_coc.comp`, `bokeh_fill.comp`, `bokeh_gather.comp`,
  `bokeh_composite.comp`), the auto exposure stages (`exposure_histogram.comp` with a
  `groupshared` 256-bin histogram and `exposure_adapt.comp` with a 256-thread reduction),
  `motion_blur.comp`, `wboit.resolve`, `ssao.comp`, `fog.comp`, `transmission.resolve`, `ssr.comp`,
  `moment_emit.frag` / `moment_composite.frag` / `moment.resolve` (the moment-based OIT tier: the absorbance-moment emit, the transmittance-weighted composite that samples the moments, and the renormalising resolve), `wboit_accumulate.frag` and `wboit_accumulate_layered.frag` (the one-pass-per-layer WBOIT emit
  stage, sharing `wboit_common.hlsl` and `lambert.vert`; both are MRT writers - attachment 0 is the
  weighted colour with the coverage in `a`, attachment 1 the weight sum, and the layered variant
  adds attachment 2, the weighted depth moment), `wboit_resolve_layered.comp` (up to three
  stochastic layers sorted by mean depth), `outline.comp` (the selection-outline mask edge
  composite),
  `decal.comp` and `skybox.comp`. Shared includes hold the code the stages transcribe once:
  `luminance.hlsl` (the Rec. 709 dot product the grading, bloom, AA, bokeh and histogram stages
  use; CPU twin `Elv::Util::rec709Luminance`), `pbr_shading.hlsl` (the GGX/Lambert constants and
  functions shared by `lambert.frag` and the shell `shell.frag`), `ltc_quad.hlsl` (the 64 x 64
  Heitz LTC table lookup, edge polynomial, horizon clip and transformed-quad integral shared by
  `lambert.frag`; the table is the storage buffer at slot 3 of set 3, twin of
  `Material::LtcTable`/`LtcDetail::evaluateQuad`), `procedural_noise.hlsl` (the
  cell hash and `procInterleavedGradientNoise` the forward, grading and shell stages use), and
  `shell_common.hlsl` (`ShellConstants` plus the shell layer/coverage/AO formulas),
  `clip_volume.hlsl` (`procClipBoxVisible`, the GPU twin of `Elv::Util::clipBoxVisible`, shared
  by `gpu_cull.comp`), `frame_constants.hlsl` (the `FrameUniforms` block, included by
  `shell_common.hlsl`, `shadow_visibility.hlsl`, `ocean_common.hlsl`, `water_common.hlsl` and the
  grass stages), `grass_common.hlsl` (`GrassInstance`, `GrassConstants`, used by
  `grass.vert`/`grass.frag`), `wboit_common.hlsl` (the emit info block, the weight and stochastic
  layer twins, and the one-sun shade the two WBOIT emit fragments share),
  `instance_common.hlsl` (`InstanceTexel`/`instanceRecord`, the `Gfx::InstanceRecord` texel
  decode shared by `lambert_instanced.vert` and `shadow_instanced.vert`),
  `shadow_visibility.hlsl` (the cascade/spot/point shadow lookups
  shared by `lambert.frag` and `water.frag`), `ocean_common.hlsl` (`OceanFftBlock` and the JONSWAP
  / TMA / dispersion / evolve twins of `GFX/LteOcean.hpp`, used by the four `ocean_*.comp`
  modules) and `water_common.hlsl` (`WaterBlock` and the water normal/Fresnel/scatter twins of
  `Material/LteWater.hpp`). `pbr_shading.hlsl` also owns `shadeDirectionalPbr` - the one-sun core
  of `Material::shadePbr` that `shell.frag` and `grass.frag` share. The non-compute stages are
  the geometry/UI ones (`lambert.vert`/`lambert.frag`, the skinned, shadow (static, skinned and
  instanced), decal, occluder, bezier and particle pairs, `outline.frag` (the constant
  selection-mask fragment paired with `lambert.vert`/`lambert_instanced.vert`),
  `coverage_probe.frag` (the stochastic-transparency probe: a forward surface fragment on
  `lambert.vert` that runs per sample under `SV_SampleIndex` and writes the coverage mask
  through `SV_Coverage`), `gui.*`, `text.*`),
  the shell pair (`shell.vert`/`shell.frag`, draw
  attributes at locations 0..2 plus a per-instance attribute at location 3), the grass pair
  (`grass.vert`/`grass.frag`, blade mesh channels at locations 0..2, instanced over the
  `grass_scatter.comp` storage buffer with the `GpuCullPass` visibility buffer) and the water pair
  (`water.vert`/`water.frag`, one `POSITION` channel, sampling the cascade `Texture2DArray`s the
  ocean kernels write). The array-writing ocean stages (`ocean_fft.comp` is in-place over a
  storage buffer; `ocean_assemble.comp` writes layered `RWTexture2DArray` storage images). The compute
  module writes its
  destination through a storage image in **set 4**
  (`[[vk::binding(0, 4)]] RWTexture2D<float4>`) and dispatches an 8 x 8 grid; there is no
  `grade.fullscreen` vertex stage left. The old fullscreen triangle's attribute `uv` at memory
  texel `(x, y)` was `((x + 0.5) / W, 1 - (y + 0.5) / H)` on **both** APIs (its `+y` landed on
  the high row index on OpenGL and Vulkan alike), so each compute shader starts from that same
  `uv0` and keeps the pass's existing flip flag (`texelSize.z` / `flipV` / `skyParameters.y`, 1
  on the y-up backend) for the passes that unproject depth. That preserves the previous
  per-backend picture bit for bit; getting a flag wrong still shows up as a vertically inverted
  3D frame while the 2D interface stays upright, because the GUI draws in pixel space. A pass
  that writes into a caller-supplied target (`ColorGradingPass`, the two AA passes, SSAO, fog,
  transmission, SSR and the skybox) takes the storage-capable destination image as an explicit
  `record` argument; every `RenderTarget` colour attachment is created with
  `IMAGE_USAGE_STORAGE` (`GFX/LteRenderTarget.hpp`) so any colour target can be a dispatch
  destination, and `recordBindStorageImage` / `RenderTarget::bindStorage` are the two seams that
  bind it.
- **Locations are the vertex descriptor indices.** `@location(0)` / `TEXCOORD0` map to
  the first attribute of `Kld::VertexDescriptor::descriptors`, because the GL and
  Vulkan backends address attributes by location and only the Direct3D input layout
  uses `SemanticName`/`SemanticIndex`. A vertex input that numbers its locations
  differently silently reads the wrong bytes on GL and Vulkan.
- **`#include` is the compiler's job again.** HLSL has a real preprocessor, so
  `dxc -I <shader dir>` expands includes at build time; WGSL has none, so a WGSL
  module must be self-contained. Nothing expands includes in the engine any more -
  that was a run-time compensation for compiling WGSL in-process.
- **Coordinates are not flipped.** The engine flips clip space where it has to
  (`Gfx::ClipSpaceConventions`), and `ShaderGen` compiles with the same conventions:
  `naga --keep-coordinate-space` disables Naga's automatic negate, and `dxc`
  emits plain Vulkan clip space, which the CPU-side transform already matches. Both
  paths were verified pixel-identical (§6 of [`OFFLINE_SHADERS.md`](OFFLINE_SHADERS.md)).

### Low-level authoring habits

§1's rules are about *where* a shader is compiled and what it may declare; these are about the
arithmetic inside it. None of them is enforced by a test - they are the things a reviewer reads in
a diff, and the things that move a module's statistics line (§2.1). They are habits, not law: a
departure is fine when the comment says why.

- **MAD-form expressions.** Write `a * b + c` so the compiler can fuse it into one `FFma`
  (`OpFMAC`), and do not add parentheses that break the pattern - `a * (b + c)` is two operations
  where the hardware has one.
- **Scalar/vector split.** Keep the lane-wise work in `float3`/`float4` and the genuinely
  scalar work (a length, a threshold, a loop index) in scalars: a dot written as three scalar
  multiplies is three instructions and a shuffle instead of one.
- **Dependency trees.** Accumulate a long sum or product as a balanced tree (`((a+b)+(c+d))`),
  not a serial chain, so the scheduler has independent work to interleave and the critical path
  is `log2(n)` deep instead of `n`.
- **Explicit `[branch]`.** An `if` around a block that is not uniform across a quad - a `discard`
  path, a loop with a fetch, a sky-vs-surface split - is written `[branch]` in HLSL so `dxc`
  does not flatten both sides into selects and evaluate what the branch was there to skip.
- **`nointerpolation` on per-primitive data.** A value that is constant over the primitive (a
  shell layer index, an instance hash) is qualified `nointerpolation`, so it is not interpolated,
  costs no varying slot bits, and cannot be averaged across a triangle. The current audit is the
  table under "Interpolation qualifiers" below.
- **A conditional assignment instead of `sign`/`step`.** `x < 0 ? a : b` (or an `if` on a uniform
  condition) says what it does; `step(0, x)` and `sign(x)` are arithmetic shortcuts whose edge
  behaviour at exactly zero - and at NaN - is the part you did not want to rely on.
- **Explicit `w = 1`.** A point constructed into a `float4` is `float4(p, 1.0)`, never a defaulted
  component: the clip-space divide and a `lerp` of positions both read the fourth component, and
  "it was one" is the kind of fact that stops being true one refactor later.
- **Matrix chains merged on the CPU.** A per-frame chain (`view * projection`) is composed in the
  uniform block and read as one matrix; a per-object chain that repeats every vertex is a
  per-object matrix, not a multiply in the vertex stage. The frame block already carries
  `viewProjection` for exactly this reason.
- **Fetch near use, short lifetimes.** A texture sample sits where its value is consumed, not at
  the top of the function: a hoisted fetch holds a register - and the latency of its load - for
  everything in between.
- **The order of a float expression is part of the CPU-reference contract.** Every shader twin
  (`pbr_shading.hlsl`, `lambert.frag`, `bloom_prefilter.comp`, ...) transcribes a reference in
  `Lib/Lotte/Material`/`GFX` term for term, and `[shading]`, `[bloom]` and friends compare against
  it. Reassociating a sum or reordering a product in the HLSL is a change to the contract, not a
  refactor: change the twin in the same diff, or the two sides drift on the next rounding step.
- **NaN is guarded before the hazard, never clamped after it.** `saturate(NaN)` is not a clamp:
  `dxc` lowers it to `min(max(x, 0), 1)` (or a single `FClamp`), and both a target's min/max and a
  driver's GLSL `clamp()` leave a NaN's result to the implementation - 0 on some targets, 1 on
  others, NaN on others again - while the CPU twin `Elv::Util::clamp01` is
  `value < 0 ? 0 : (value > 1 ? 1 : value)`, which *propagates* the NaN. So a guard has to sit
  where the NaN would be created: a squared-length test with a documented fallback before
  `normalize`/`rsqrt` (`Material::normalizeOr` and its HLSL twin), an epsilon under a denominator,
  a stand-in for a vanished half vector. `normalize(0)`, `rsqrt(0)`, `0 / 0` and `inf * 0` are the
  four shapes to look for. `UnitTests "[shading][nan]"` pins both halves of the rule - the guarded
  helpers return their fallback, `clamp01` is shown to propagate a NaN, and a NaN that is *not* a
  degenerate direction (a NaN albedo) stays visible instead of being quietly sanitised.

### Interpolation qualifiers

An audit, because the qualifiers are invisible at the call site: a new `nointerpolation` or
`noperspective` varying is a row in this table, and a qualifier that is not here is a bug in the
stage pair that added it.

| Qualifier | Varying | Where | Why |
|---|---|---|---|
| `nointerpolation` | `shellLayer` | `shell_shadow.vert` → `shell_shadow.frag` (location 1) | the shell layer index is constant per shell primitive; interpolating it would blend two layers into a third that does not exist |
| `nointerpolation` | `instanceHash` | `grass.vert` → `grass.frag` (location 3), `grass_shadow.vert` → `grass_shadow.frag` (location 1) | the per-instance hash picks a blade's variation; an interpolated hash is a value no blade has |
| `noperspective` | *none* | - | every interpolated quantity the tree carries (UVs, normals, world position, depth) is perspective-correct by construction; an intentionally screen-linear value would be the first row here and would have to say so |

The vertex stage and the fragment stage must declare the same qualifier for the same location -
`flat` on one side only is undefined behaviour on every backend, and it is the vertex-side
declaration (`nointerpolation` in the vertex output, not just the fragment input) that makes the
pair agree.

### The rules a change has to keep

These are the invariants a reviewer checks, in the order they are usually broken:

1. **Nothing in a running process compiles a shader.** No WGSL→SPIR-V, no HLSL→SPIR-V and
   no shading-language compiler *library* in any runtime link line: `Lotte` depends on
   neither Naga nor SPIRV-Tools, and `compileShaderProgram()` no longer exists. If a
   feature seems to need a run-time compile, it needs the build instead.
2. **A new shader is a manifest line plus a source file** - never a string literal in C++,
   never a run-time compile, never a check-in of a `.spv`. A new *cached* artefact is a
   `ShaderGen` manifest column, not a cache key.
3. **Embedding is plain generated C++** (`LotteShaders.cpp` in the build tree). Qt's
   `qrc` is not an option in a non-Qt tree that is headed for CMake.
4. **No compiler is vendored, ever.** `dxc`, `naga` and `glslang` are host tools found on
   `PATH` (every rule has a `DXC=`/`NAGA=` override); the tree carries neither their
   sources nor a submodule, and there is no Rust anywhere. A build artefact a tool
   produces still goes into `build/`, and a new tool invocation is a line in `ShaderGen`
   or a `.pro` rule.
5. **`glslang` has exactly one future job**: GLSL → **OpenGL** SPIR-V for precaching on
   `GL_ARB_gl_spirv` (§5.1). Vulkan SPIR-V is not accepted there, it is documented and
   not wired up, and it must never appear as `-lglslang` on a runtime link line.
6. **The only other way to produce a module is assembling one**, and that route accepts
   no text at all ([`SPIRV_ASM.md`](SPIRV_ASM.md)). A module that needs a compiler belongs
   to `ShaderGen`; a module that needs a graph belongs to `SpirvAsm`.

## 2. The one compilation path

### 2.1 `ShaderGen`: the only program that runs a shader compiler

`ShaderGen` (a console qmake subproject, `Tools/ShaderGen/ShaderGen.cpp`) reads a
five-column manifest - `name language stage entry file` - and for each line:

1. runs `dxc` or `naga` (paths overridable with `qmake Tools/ShaderGen/ShaderGen.pro DXC=… NAGA=…`),
2. validates the module with the SPIRV-Tools **library** (`spvSoftwareVersionString()`
   is what the build reports; the host's `spirv-opt` binary may well be older),
3. optimizes it with `RegisterPerformancePasses()` (`-O`),
4. validates again, and keeps the `.spv` next to the generated sources for inspection,
5. writes `LotteShaders.cpp`/`.hpp` into the build directory,
6. and prints one **statistics line per module** for review: the optimized module's
   instruction count, its resource/binding and stage input/output counts, its length in words,
   and the size of the GLSL and HLSL text SPIRV-Cross produces from it (the two backend
   texts). `--write-stats <file>` saves the run and `--baseline <file>` prints the delta per
   module. The report is deliberately **not** a gate - `spirv-opt`, SPIRV-Cross and the driver
   each produce their own final mix - so only the six steps above can fail the build
   (`Tools/ShaderGen/README.md` §3.1, [`OFFLINE_SHADERS.md`](OFFLINE_SHADERS.md) §4).

It fails the build on the first compiler diagnostic, invalid module or refused
optimization, so a broken shader never reaches a binary.

Neither `dxc` nor `naga` is **vendored**: both are host tools looked up on `PATH`, and the
tree carries no copy, no submodule and no Rust subproject of them. That is a rule, not an
accident - it is rule 4 of §1, and `Tools/ShaderGen/README.md` documents the overrides.

### 2.2 The generated table

`LotteShaders.cpp` is plain generated C++: one `const std::uint32_t` array per module
and a `Lotte::Gfx::EmbeddedShader` table over them (name, stage, entry point,
language, words, word count) plus the toolchain tag. No Qt, no QRC, no file I/O, no
initializer that can throw; a module is read-only data of the library. `Lotte.pro`
compiles it in through a `QMAKE_EXTRA_TARGETS` rule whose stamp is the generated file,
so editing a `.hlsl` file or the manifest reruns `dxc` while an untouched tree does not.

### 2.3 What is still compiled at run time

Two things, both out of scope and both documented:

- **SPIR-V → GLSL / HLSL**, in the backends, because GL, GLES and D3D cannot consume
  Vulkan SPIR-V. The GL backends additionally keep the *driver's* linked program
  (`GlProgramCache`, `gl/*.bin`), which is the only artefact that removes the driver's
  own compile.
- **Pipeline objects**, by the driver, from the SPIR-V above. Nothing in this tree can
  avoid that.

## 3. History: the glslang era, then the Naga era

## 3. Rejected compiler paths

Earlier designs embedded a runtime shader compiler (first glslang's HLSL front end, then
Naga via a Rust C-ABI bridge). Both were dropped in favour of offline `dxc` / `naga`:

- **glslang's HLSL front end** is deprecated upstream
  ([issue #4210](https://github.com/KhronosGroup/glslang/issues/4210)); DXC (`dxc`) is
  its successor (`-HV 2016` for SM 4/5-level engine shaders).
- **Runtime compilation / vendored Rust (`NagaBridge`)** added `cargo` and network access to
  the build and pushed a ~3.6 MB shared library into `Lotte`. Keeping `naga` as an optional
  host CLI tool keeps the engine pure C++.
- **Naga coordinate-space trap:** `naga` flips `y` by default unless passed
  `--keep-coordinate-space`; `ShaderGen` and test rules always pass it.
- **Tint** (C++, WGSL → SPIR-V, ~5.3 MB) remains the fallback if a C++ WGSL compiler is
  ever needed; **Tinyshader** is incomplete and **Slang** (~32.3 MB) was not needed.

Invariants across all backends: one SPIR-V 1.0 / Vulkan 1.0 blob per stage, the Kaldi
descriptor-set table, and SPIRV-Cross translation in the GL/GLES/D3D backends.

## 4. Why `GL_ARB_gl_spirv` is not used

`GL_ARB_gl_spirv` lets desktop GL take a module through `glShaderBinary` +
`glSpecializeShader`, but **`ARB_gl_spirv` consumes OpenGL SPIR-V, not Vulkan SPIR-V**.
Passing our Vulkan SPIR-V module directly causes NVIDIA's driver to link without error
and render near-black rectangles (descriptor sets and clip-space origin differ between the
two profiles).

The desktop GL path therefore stays:

```text
HLSL / WGSL -> dxc / naga -> Vulkan SPIR-V -> SPIRV-Cross -> GLSL -> driver
```

SPIRV-Cross cannot be skipped, and a shader that links can still render garbage—verify
backend changes by comparing rendered frames (`Sandbox/README.md`).

## 5. Verification and future knobs

| Check | Proves |
|---|---|
| `UnitTests "[embedded]"` | every embedded module is valid Vulkan 1.0 SPIR-V, translates to GLSL via SPIRV-Cross, and all expected names exist |
| `UnitTests "[shader]"` | WGSL assets (when `naga` is installed) cross-compile through SPIRV-Cross |
| `UnitTests "[docs]"` | the note tree and module pages pass |
| `Sandbox --headless` | Vulkan, OpenGL, and OpenGL ES frames match |

Debug info is enabled via `ShaderGen --debug-info` (`dxc -Zi`) or `SHADER_DEBUG=1` in
qmake. Per-backend shader variants and a D3D program-binary cache (once
`OpGetPipelineBinary` exists in the HAL) remain future work.

## References

- \ref doc_offline_shaders — the experiment that removed the run-time compiler: what
  it measured, what it deleted, what it kept.
- [`../../Tools/ShaderGen/ShaderGen.cpp`](../../Tools/ShaderGen/ShaderGen.cpp) — the only program
  in the tree that runs a shader compiler.
- [`../../Lotte/Shaders/shaders.manifest`](../../Lib/Lotte/Shaders/shaders.manifest) — the
  modules a build contains, and their language.
- [`../../Lotte/GFX/LteEmbeddedShader.hpp`](../../Lib/Lotte/GFX/LteEmbeddedShader.hpp) —
  the lookup the renderers use.
- \ref mod_shadergen — the offline compiler and the tooling contract (`dxc` and
  `naga` are host tools; the tree vendors neither).
- [`../../UnitTests/UnitTests.pro`](../../UnitTests/UnitTests.pro) — the build-time
  `naga` rule and the `NAGA=` override.
- [`../../UnitTests/shaders`](../../UnitTests/shaders) and
  [`../../Sandbox/shaders`](../../Sandbox/shaders) — the assets the CLI compiles.
- \ref mod_lotte — the module that owns the embedded table and the pipelines.
- \ref doc_shader_cache — the per-driver program-binary cache.
- \ref mod_kaldivk — the backend that consumes SPIR-V directly, and the set table the
  bindings follow.
- \ref mod_kaldiglcommon and \ref mod_kaldid3dcommon — the SPIR-V → GLSL / HLSL
  translation every run still performs.
