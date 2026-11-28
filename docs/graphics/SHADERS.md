# Shader pipeline: WGSL → SPIR-V → every backend {#doc_shaders}

*What the engine authors, what compiles it, and the Naga experiment that replaced glslang*

Status: experiment note (revision 2 — 2026-11-28). The authoring language is now
**WGSL**, compiled by **Naga** through a hand-written C ABI (`NagaBridge`) at run
time and by **`naga-cli`** at build time. The previous revision of this note
documented HLSL compiled by glslang's HLSL front end and a deferred DXC migration;
that history is kept in §4 because it explains what the change cost. The branch
that carries the experiment is `naga-experiment`, and §7 says how to undo it.
Audience: anyone authoring a shader, touching `Lotte::Gfx::compileShaderProgram()`,
or changing a shader-asset rule.

## 1. The pipeline

| Stage | Where | What happens |
|---|---|---|
| Authoring | game / engine code | **WGSL**, one module per stage, written against the WebGPU Shading Language specification |
| Compilation (run time) | `Lotte::Gfx::compileShaderProgram()` → `libnaga_bridge` | WGSL or GLSL → **Vulkan SPIR-V 1.0**; Naga parses, validates, and writes one module per requested entry point |
| Compilation (build time) | `UnitTests/UnitTests.pro`, `Sandbox/Sandbox.pro` → `naga-cli` | the `.wgsl` assets → `.spv`, with the same target and the same coordinate-space choice as the runtime path |
| Vulkan | `KaldiVK` | consumes the SPIR-V words as-is (`Kld::ShaderBinaryDescriptor`), no cross-compiler |
| OpenGL / OpenGL ES | `KaldiGLCommon/GlSpirvShader` | SPIR-V → GLSL through SPIRV-Cross. Desktop GL could load the module directly through `GL_ARB_gl_spirv`; that was tried and the module rendered black, so the translation is still the only path (see the note on GL below) |
| Direct3D 11 / 12 | `KaldiD3DCommon/D3DSPirvShader` | SPIR-V → HLSL through SPIRV-Cross (Shader Model 5.0 / 5.1) |

The consequences that matter when authoring a shader:

- One blob per stage serves every backend, so a shader is still never written
  twice. Only the source language changed.
- **SPIR-V 1.0 / Vulkan 1.0 is the floor.** Both paths pin it: the bridge sets
  `lang_version = (1, 0)`, the CLI gets `--spirv-version 1.0`.
- The SPIR-V must stay lowerable by SPIRV-Cross to GLSL 4.x / ES 3.2 *and* to
  Shader Model 5.0/5.1. That still rules out Shader Model 6 / WebGPU extension
  features: bindless and descriptor-indexing resources, wave/subgroup intrinsics,
  16-bit types, dynamic resources. Naga's validator is run with
  `Capabilities::empty()`, so a module that needs an optional capability is
  rejected at compile time rather than by a driver later.
- **Bindings are explicit.** WGSL requires `@group(g) @binding(b)` on every
  resource, and those numbers *are* the Kaldi → Vulkan mapping: group 0 holds
  sampled textures, group 1 samplers, group 3 storage buffers, with the portable
  slot number as the binding (the table is in \ref mod_kaldivk). There is no
  `[[vk::binding(...)]]` and no auto-shifting any more; the attributes are the
  contract.
- **Locations are the vertex descriptor indices.** `@location(0)` is the first
  attribute of `Kld::VertexDescriptor::descriptors`, because the GL and Vulkan
  backends address attributes by location and only the Direct3D input layout uses
  `SemanticName`/`SemanticIndex`. A WGSL vertex input that numbers its locations
  differently silently reads the wrong bytes on GL and Vulkan.
- **`#include` is a Lotte extension, not a language feature.** WGSL has no
  preprocessor and Naga has no includer hook, so `compileShaderProgram()` expands
  `#include "name"` / `#include <name>` lines itself before Naga sees the source
  (`ShaderIncludeResolver`). The CLI does not expand anything: a build-time asset
  must be self-contained.
- **Coordinates are not flipped.** Naga's writer flag `ADJUST_COORDINATE_SPACE`
  would negate the vertex position's `y` to bridge WGSL's y-up normalised device
  coordinates and Vulkan's y-down framebuffer. The engine already does that in
  `Gfx::ClipSpaceConventions`, so the bridge **clears** the flag and the CLI is
  given `--keep-coordinate-space`. Enabling it on one path only draws the GUI
  upside down - and it is on by default in `naga-cli`, which is exactly the kind
  of asymmetry the two call sites are commented to prevent.

## 2. The two compilation paths

### 2.1 Runtime: Lotte and NagaBridge

`Lotte/GFX/LtePipeline.cpp` is the only consumer. For every stage it expands
includes, fills a `NagaBridgeCompileRequest`, calls `naga_bridge_compile()` and
copies the returned words into a `Lotte::Gfx::ShaderBinary`. A non-OK status
becomes a `std::runtime_error` carrying Naga's diagnostic, so a broken shader
fails the constructor of the renderer that wanted it, with a source snippet.

Naga publishes no C or C++ bindings, so `NagaBridge` is a Rust `cdylib` behind a
hand-written header. That is the entire Rust footprint of the engine: Lotte,
Sandbox and UnitTests consume a `.so` with a C header, and only the `NagaBridge`
subproject is built with cargo. See \ref mod_nagabridge.

### 2.2 Build time: `naga-cli`

`UnitTests.pro` compiles `UnitTests/shaders/*.wgsl` to `.spv` with
`QMAKE_EXTRA_COMPILERS`, and `Sandbox.pro` does the same for its own smoke asset.
Both invocations are:

```sh
naga --keep-coordinate-space --spirv-version 1.0 input.wgsl output.spv
```

`--keep-coordinate-space` and `--spirv-version 1.0` are what make the offline
output equivalent to the runtime output; without them the CLI writes a different
shader than the engine would. The binary is built by the `NagaBridge` subproject
into `build/<config>/naga-cli/release/naga` and can be overridden with
`qmake UnitTests.pro NAGA=/usr/bin/naga`.

## 3. What the experiment changed

| Concern | glslang era (revision 1 of this note) | Naga era (this revision) |
|---|---|---|
| Authoring language | HLSL, Shader Model 4/5 semantics | WGSL |
| Runtime compiler | glslang's HLSL front end, linked (`-lglslang -lSPIRV -lglslang-default-resource-limits`) | Naga, through the `NagaBridge` C ABI |
| Build-time compiler | `/usr/bin/glslang` | `naga-cli`, built from the vendored submodule |
| Resource bindings | `[[vk::binding(slot, set)]]` plus `register(t0)` | `@group(set) @binding(slot)` only |
| Stage interface | one `TProgram` per pipeline, linked | independent modules, no linking |
| Includes | `glslang::TShader::Includer` | Lotte's textual expansion, same resolver |
| Debug info | `SpvOptions::generateDebugInfo` | `NAGA_BRIDGE_FLAG_DEBUG_INFO` (`OpSource`/`OpLine`) |
| Dependencies of Lotte | glslang + SPIRV-Tools | `libnaga_bridge.so` (Rust standard library included) |
| Languages in the build | C++ | C++ plus one cargo subproject |

Invariants that did not change: one SPIR-V blob per stage, SPIR-V 1.0 / Vulkan 1.0,
Vulkan as the only compile target, the Kaldi → Vulkan binding sets, and the
SPIRV-Cross step in the GL/GLES/D3D backends.

## 4. The compiler question (history)

Revision 1 chose glslang and documented a migration to DXC. That context is worth
keeping, because it is why a Rust compiler was considered at all:

- **glslang.** The repository used its HLSL front end for both the runtime and the
  build-time half. That front end is deprecated upstream — *"The HLSL front-end is
  deprecated as of April 2026 and will be removed at the next major version of
  glslang"* ([issue #4210](https://github.com/KhronosGroup/glslang/issues/4210)).
  The GLSL front end and the SPIR-V generator are unaffected. It is very lean
  (~2.1 MB), which is why the deprecation was regrettable.
- **DXC** is the intended successor for HLSL, but it targets Shader Model 6.x
  (the engine authors SM 4/5-level code, so it needed `-HV 2016` plus the legacy
  flags) and it is ~19.7 MB. It never became a dependency here.
- **Slang** (~32.3 MB) was named as worth examining and was never evaluated.
- **Tinyshader** (~200 KB, C99) is smaller than glslang but
  [incomplete](https://github.com/felipeagc/tinyshader/issues/1).
- **Naga** is WGSL-first, and validates more than glslang did. Upstream quotes
  ~2.2 MB stripped; the `libnaga_bridge` cdylib of this branch is ~3.6 MB
  (Rust standard library included, `wgsl-in` + `glsl-in` + `spv-out`). Its flaw
  is the one this note is about: it is a Rust crate with no C bindings, and the
  project owner has political objections to Rust. Its licensing is Apache-2.0 /
  MIT, which is compatible with this repository.
- **Tint** (Google, part of Dawn) is the C++ counterpart: WGSL → SPIR-V, ~5.3 MB,
  and slower than Naga according to
  [Branimir Karadžić's survey](https://bkaradzic.github.io/posts/ideal-shader-compiler/).
  It remains the obvious fallback if Rust is rejected on principle rather than on
  evidence.

The experiment answers the empirical half: whether a thin C ABI makes Naga usable
from this C++ tree without the Rust toolchain leaking into the libraries. It
cannot answer the political half, and does not try to.

## 5. What was gained and what was lost

Gained:

- One shading language for every target the project cares about, and a compiler
  that is actively developed instead of deprecated.
- Stronger static checking: Naga validates types, resource bindings and uniformity
  (`ValidationFlags::all()`), and rejects anything outside the
  `Capabilities::empty()` set, which is closer to the Vulkan 1.0 floor than
  glslang's HLSL front end was.
- Bindings and locations are part of the source instead of a decoration and a
  register-naming convention, so the Kaldi mapping is visible where the shader is
  written.
- No `-lglslang -lSPIRV -lglslang-default-resource-limits` in Lotte's link line,
  and no system `glslang` binary in the test build.

Lost or made worse:

- **A Rust dependency in the build graph.** It is contained in one subproject and
  crosses the boundary as a `.so` plus a C header, but `cargo` is now a build
  requirement and the first build needs network access.
- **No cross-stage linking.** glslang could report a vertex/fragment interface
  mismatch while compiling the program; Naga compiles one module per stage, so the
  mismatch surfaces at pipeline creation.
- **No geometry or tessellation stages.** Naga's WGSL front end has neither, and
  the C ABI rejects them explicitly.
- **`#include` is Lotte's code**, not the compiler's, and the offline CLI does not
  support it at all.
- **The coordinate-space flag is a trap.** Naga flips `y` by default and the CLI
  enables the flip unless told not to; the engine must never let that happen on
  either path.
- **Shaders had to be rewritten.** Every HLSL source in the tree (the GUI and text
  pipelines, three test assets) became WGSL, which is the bulk of the diff.

### 5.1 A rejected shortcut: feeding the Vulkan module to `GL_ARB_gl_spirv`

`GL_ARB_gl_spirv` lets a desktop GL driver take a module through `glShaderBinary` +
`glSpecializeShader`, and it is tempting to hand it the blob this pipeline already
has. That is wrong, and it was tried before the reason was written down here:

| Observation | Result |
|---|---|
| GLAD regenerated with the extension; six Sandbox stages passed to `glShaderBinary` | **no error**: every stage specialized and the program linked |
| What the GL window showed | near-black rectangles: no atlas texture, no glyphs |
| The same build with the extension path removed (SPIRV-Cross again) | identical to the Vulkan frame, 8 pixels of cursor rounding apart |

**`ARB_gl_spirv` consumes OpenGL SPIR-V, not Vulkan SPIR-V.** They are two
environment profiles of the same binary format: an OpenGL module has to satisfy the
OpenGL rules (`spirv-val --target-env opengl4.3`), where the descriptor set carries
no meaning, the clip-space origin is the other one, and the interface rules are
different. A Vulkan module is not a legal input, and a driver is not obliged to
reject it - NVIDIA's did not, which is why the failure looked like a rendering bug
instead of a load error.

So the desktop GL chain is, and stays:

```text
WGSL -> Naga -> Vulkan SPIR-V -> SPIRV-Cross -> GLSL -> glslang (OpenGL profile)
     -> OpenGL SPIR-V -> glShaderBinary + glSpecializeShader -> driver
```

**SPIRV-Cross cannot be skipped.** It is what turns the one blob every backend
shares into the GLSL that glslang needs, and glslang is what produces a module the
GL driver may legally consume. Adding glslang back would make the desktop path
*longer* than the translation it replaces, to save the driver's own GLSL compile -
for work that measures at about a millisecond per start-up on this tree (§5). The
extension is therefore not in the committed loader, the code was reverted, and
`GlSpirvShader` remains the only desktop path.

The lasting lesson is the verification one: a shader that *links* can still render
garbage, so a backend change is done when the pixels have been compared. That is what
`Sandbox/README.md` documents for Vulkan, OpenGL and OpenGL ES.


## 6. Acceptance gate and result

The gate is a set of existing, runnable checks plus their new members:

| Check | Proves |
|---|---|
| `UnitTests "[naga]"` | the C ABI: status codes, the SPIR-V 1.0 header, entry-point and parse diagnostics, null handling, ownership of the returned buffers |
| `UnitTests "[shader]"` | Lotte compiles WGSL and GLSL, the GUI/text WGSL sources compile at run time, Naga's SPIR-V cross-compiles to GLSL through SPIRV-Cross, `#include` expansion, and the build-time `naga-cli` assets |
| `UnitTests "[docs]"` | the note tree and the module pages, this note included |
| `Sandbox` startup | prints the size and magic of the `naga-cli`-produced blob, so the offline path is exercised on every manual run |

**Result: the experiment succeeds on the runtime and build-time translation
paths.** The `[naga]` and `[shader]` suites pass with Naga (SPIR-V 1.0 modules
that SPIRV-Cross lowers to GLSL 4.30), and the build emits every asset through
`naga-cli`. What is *not* verified is a live device: no Vulkan or OpenGL context
was created on this branch, so "Naga's blob actually draws the GUI" rests on the
existing Vulkan triangle smoke, which was not re-run. That is the next step before
the experiment could be called a replacement rather than a prototype.

## 7. If the experiment is reverted

The branch is the unit: `git switch master` restores glslang, HLSL and the whole
previous pipeline, and nothing on `master` depends on this note's decisions. A
partial keep is also possible — `NagaBridge` is self-contained, so it can be
dropped (delete the module, `-lnaga_bridge` from `Lotte.pro`, the `naga.pri`
includes and the CLI rules) while the WGSL shaders stay, if another WGSL compiler
is chosen. Reverting only the shaders (WGSL → HLSL) while keeping Naga is *not*
possible: Naga has no HLSL front end.

## References

- \ref mod_nagabridge — the C ABI, its build rules and the flags both paths share.
- [`../../Lotte/GFX/LtePipeline.cpp`](../../Lotte/GFX/LtePipeline.cpp) — the
  runtime consumer.
- [`../../Lotte/GFX/LtePipeline.hpp`](../../Lotte/GFX/LtePipeline.hpp) — the
  compile API, the options and what changed in their contract.
- [`../../UnitTests/UnitTests.pro`](../../UnitTests/UnitTests.pro) — the
  build-time `naga-cli` rule and the `NAGA=` override.
- [`../../UnitTests/shaders`](../../UnitTests/shaders) and
  [`../../Sandbox/shaders`](../../Sandbox/shaders) — the assets the CLI compiles.
- \ref mod_lotte — the module that owns the compiler call.
- \ref doc_shader_cache — where the compiled stages of this pipeline are kept
  between launches, and the measured cost of the compiler this note describes.
- \ref mod_kaldivk — the backend that consumes SPIR-V directly, and the set table
  the WGSL groups follow.
- \ref mod_kaldiglcommon and \ref mod_kaldid3dcommon — the SPIR-V → GLSL / HLSL
  steps that did not change.
- [Naga](https://github.com/gfx-rs/wgpu/tree/trunk/naga) — the vendored compiler.
- [KhronosGroup/glslang issue 4210](https://github.com/KhronosGroup/glslang/issues/4210)
  — the HLSL front-end deprecation that started the search.
- [Branimir Karadžić's shader-compiler survey](https://bkaradzic.github.io/posts/ideal-shader-compiler/)
  — the size and speed comparison quoted in §4.

