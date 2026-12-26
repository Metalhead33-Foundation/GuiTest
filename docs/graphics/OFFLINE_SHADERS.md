# Offline shaders {#doc_offline_shaders}

*No compiler in the frontend: what the experiment changed, measured and kept*

Status: **experiment, implemented and verified on `offline-shaders-experiment`**
(2026-11-28). This note records what the branch changed, what it measured, and what it
cost. The policy the tree follows afterwards is in [the shader pipeline](SHADERS.md);
this file is the experiment's own record.

## 1. The rule

There is **no shading-language compiler in any running process of this tree**.

- Lotte does not link Naga, does not link SPIRV-Tools, and has no
  `compileShaderProgram()`. `nm -D libLotte.so | grep -c naga_bridge` is `0`.
- A shader module is produced **once, at build time**, validated, optimized and then
  linked into the binary as a `const std::uint32_t` array.
- There is no canonical shading language. **HLSL is the primary authoring language**
  (compiled by `dxc`); WGSL is supported through the same offline step (`naga`).
  A single pipeline may mix them, because the artefact both produce is the same
  Vulkan SPIR-V 1.0.

This replaces the runtime half of the previous branch (`naga-experiment`), which
compiled WGSL to SPIR-V at start-up and cached the result. The compiled-shader cache
of that branch is gone with the compiler it existed to hide: a build-time artefact
cannot be missing, so there is nothing to hit or miss.

## 2. The pipeline

```text
Lib/Lotte/Shaders/shaders.manifest
        │  name  language  stage  entry  file
        ▼
   ShaderGen (build time, C++)
        ├─ hlsl → dxc -spirv -T <profile> -E main -fspv-target-env=vulkan1.0
        ├─ wgsl → naga --keep-coordinate-space
        ├─ spirv-val (SPIRV-Tools library, SPV_ENV_VULKAN_1_0)
        ├─ spirv-opt -O (performance pipeline)
        ▼
   build/…/LotteShaders.{hpp,cpp}      (generated, never in the source tree)
        ▼
   libLotte.so  ──  const std::uint32_t kModule0_gui_colour_vert[] = { … };
```

At run time the only thing left is a lookup:

```cpp
const Lotte::Gfx::EmbeddedShader& vs = Lotte::Gfx::embeddedShader("gui.colour.vert");
const Lotte::Gfx::EmbeddedShader& fs = Lotte::Gfx::embeddedShader("gui.colour.frag");
Lotte::Gfx::Pipeline pipeline({ Gfx::ShaderBinary(vs.stage, vs.wordSpan()),
                                Gfx::ShaderBinary(fs.stage, fs.wordSpan()) },
                              attributes, stride);
```

`KaldiGuiRenderer` and `TextRenderer` do exactly that; the six modules they need are
listed in `Lib/Lotte/Shaders/shaders.manifest` and their HLSL lives next to it.

## 3. Why embed, and why not Qt

An engine cannot assume it owns the working directory, that the `.spv` beside the
executable is the right one, or that an installer kept it. Compiling modules into the
binary removes all three questions: a module exists exactly when the code that needs
it exists, with no I/O, no search path and no failure mode.

Qt's `qrc` would do the same thing and is not an option: this is a non-Qt project
whose build system is scheduled to move to CMake. The embedder is therefore plain
generated C++ - a `const std::uint32_t` array per module plus one table of
`Lotte::Gfx::EmbeddedShader` records - which every toolchain and every build system
can consume. Nothing in the generated file knows about qmake; only the rule that runs
`ShaderGen` does, and that rule is one stanza in `Lib/Lotte/Lotte.pro`.

The generated files are written to the **build tree** (`$$OUT_PWD`), like every other
build product of this tree, so a checkout never contains generated code and `git status`
stays honest after a build.

## 4. What the generator does, measured

The first real run on this tree, six modules from five HLSL files:

```text
ShaderGen: 6 module(s) from Lib/Lotte/Shaders/shaders.manifest
  hlsl: libdxcompiler.so: 1.8(dev;4597-fd7e54bc); libdxil.so: 1.8
  spirv: spirv-opt v2026.4 -O
  gui.colour.vert  vertex      608 ->   608 bytes
  gui.colour.frag  fragment    368 ->   368 bytes
  gui.textured.vert vertex     780 ->   780 bytes
  gui.textured.frag fragment   876 ->   876 bytes
  text.vert        vertex      936 ->   936 bytes
  text.frag        fragment   2344 ->  2344 bytes
ShaderGen: 6 module(s), 5912 bytes embedded into build/.../Lotte/LotteShaders.cpp
```

Two observations that matter:

- **`dxc` output is already tight.** `spirv-opt -O` saved *nothing* on dxc's modules,
  where it saved 33 % on Naga's (868 → 580 bytes for the test triangle on the previous
  branch). The pass still runs - it is what guarantees the module meets the same
  validation the backends expect, and it costs milliseconds at build time - but the
  honest summary is that dxc does its own optimization.
- **The whole set is 5.9 KB** of read-only data in `libLotte.so`, against 4.7 KB for
  the Naga-produced set. 25 % larger and worth it: nothing has to run to obtain them.

The byte columns were the first line, not the right one: the optimizer's own comment says
the scarce resource is instruction count, so `ShaderGen` now prints a statistics line per
module as well - instructions (counted from the optimized word stream), resource/binding and
stage input/output counts (SPIRV-Cross reflection), the module length in words and the size
of the GLSL and HLSL text the two backends will compile. The tool links SPIRV-Cross for that
report only. `--write-stats <file>` saves a run and `--baseline <file>` prints each module's
delta; the numbers are a review signal and never a build condition, because `spirv-opt`,
SPIRV-Cross and the driver each produce their own final mix
(`Tools/ShaderGen/README.md` §3.1). At the time of that measurement the tree reported
**139 modules, 1 596 132 bytes, 87 171 instructions** (the current manifest embeds **154 modules**).

## 5. What was removed, what stayed

| Removed from the runtime | Where it went |
|---|---|
| `Gfx::compileShaderProgram()` | `ShaderGen` (build time) |
| `Gfx::ShaderStageSource`, `ShaderCompileOptions`, `ShaderSourceLanguage` | the manifest's `language`/`stage` columns |
| `Gfx::ShaderIncludeResolver`, `IoShaderIncludeResolver` | `dxc -I` / `naga`, resolved by the build |
| `Gfx::ShaderCache`, `computeShaderId`, `shaderToolchainTag()` | deleted; nothing left to key |
| `Gfx::optimizeSpirv()`, `spirvOptimizerTag()` | `ShaderGen` (SPIRV-Tools library) |
| `-lnaga_bridge`, `-lSPIRV-Tools*` in `Lotte.pro` | gone from the link line |

| Kept, deliberately | Why |
|---|---|
| the *idea* of WGSL support | a `wgsl` manifest entry is compiled by `naga` - but as a **host tool on `PATH`**, not as a vendored crate. `NagaBridge`, the Rust subproject that used to wrap Naga, was deleted in the follow-up cleanup together with the `extern/wgpu` submodule |
| `Gfx::ShaderBinary`, `Gfx::Pipeline` | they own data, not compilation; `Pipeline` is still the thing a material layer will produce |
| SPIR-V → GLSL/HLSL translation | GL, GLES and D3D cannot consume Vulkan SPIR-V; this is the one compile that must stay in the process |
| `GlProgramCache` (backend) | a *driver's* linked program is worth keeping and Lotte can never produce it |

## 6. Verification

Xvfb with software drivers (lavapipe for Vulkan, llvmpipe for GL/GLES), one frame per
backend, compared pixel by pixel against the same frame from the previous branch:

| Capture | Distinct colours | Difference |
|---|---|---|
| offline Vulkan (dxc) | 4226 | **0 px** against `naga-experiment`'s Vulkan frame |
| offline OpenGL | 4218 | 8 px against offline Vulkan (the cursor scanline, as before) |
| offline OpenGL ES | 4218 | 8 px against offline Vulkan |

The Vulkan frame being *identical* is the important number: HLSL through dxc
reproduces WGSL through Naga exactly, including the MSDF text path and the textured
quad, so the authoring language really is interchangeable.

In-process evidence, from the sandbox log:

```text
[shaders] 6 module(s) embedded at build time by libdxcompiler.so: 1.8(...) + spirv-opt v2026.4 -O
[shaders]   gui.colour.vert    vertex      608 bytes (hlsl)
...
[shadercache] 3 count(s) served from the driver cache     (GL/GLES, unchanged)
```

Tests at the end of this experiment: **281 cases / 13,244 assertions** (four new
`[shader][embedded]` cases validate every module with SPIRV-Tools, cross-compile every
module to GLSL, and pin that the six names the renderers ask for exist).
`spirv-asm-experiment` later added ten more cases: **291 / 13,373**.
`doxygen Doxyfile` reports nothing in either state.

## 7. Costs and open questions

- **A shader edit needs a rebuild**, and a rebuild runs `dxc` for every module. The
  generator's dependency list is the manifest plus every `*.hlsl`/`*.wgsl`, so an
  untouched tree does not recompile any of them.
- **`dxc` is a build dependency now** - and, like `naga` and `glslang`, deliberately not
  a *vendored* one: it is looked up on `PATH` and overridable
  (`qmake Tools/ShaderGen/ShaderGen.pro DXC=/path/to/dxc`). Windows is unverified on this branch: the
  generator shells out with `system()`/`popen()`, which is POSIX-flavoured.
- **No per-backend shader variants** and no hot reload. Both become possible again by
  adding manifest columns and a second table; neither is needed for the GUI and text
  pipelines.
- **The entry point must be `main`**, because `Kld::ShaderBinaryDescriptor` has no
  field for another name. `ShaderGen` rejects a manifest that says otherwise.
- Deleted tests are not free: the shader-cache suite (12 cases) and the runtime
  compile suite went with the code they tested. What replaced them is smaller but
  checks the properties that now exist - validity, translatability, completeness.

## References

- [`SHADERS.md`](SHADERS.md) — the policy this experiment produced.
- [`SHADER_PROVENANCE.md`](SHADER_PROVENANCE.md) — the measured survey of the host
  compilers this pipeline drives.
- [`SPIRV_ASM.md`](SPIRV_ASM.md) — the complement: modules built from a graph, with no
  compiler and no source at all.
- [`SHADER_CACHE.md`](SHADER_CACHE.md) — the cache this experiment removed, kept as a
  record of what it measured and why the backend half survives.
- [`../../Tools/ShaderGen/ShaderGen.cpp`](../../Tools/ShaderGen/ShaderGen.cpp) — the tool.
- [`../../Lib/Lotte/Shaders/shaders.manifest`](../../Lib/Lotte/Shaders/shaders.manifest) — the
  list of modules a build contains.
- [`../../Lib/Lotte/GFX/LteEmbeddedShader.hpp`](../../Lib/Lotte/GFX/LteEmbeddedShader.hpp) —
  the lookup API.
