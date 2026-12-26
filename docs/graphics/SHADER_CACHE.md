# Shader caching {#doc_shader_cache}

*What is cached today, in the OpenGL backends, and what the retired front-end cache taught*

Status: note - the per-driver caches for OpenGL (`gl/`), OpenGL ES (`gles/`), and Vulkan
(`vk/`) are active through `kld_attach_shader_cache`; the earlier runtime-compiler cache was
retired with runtime compilation (`offline-shaders-experiment`, see
[`OFFLINE_SHADERS.md`](OFFLINE_SHADERS.md)). §5 keeps the retired front-end cache record
because it answers whether start-up is slow due to shader compilation.
Audience: anyone touching `Lib/KaldiGLCommon/GlProgramCache.*` or `Lib/KaldiVK/VkPipelineCache.*`,
profiling a start-up, or wondering where a `.bin` under `overwrite/shadercache/` comes from.

## 1. What is cached today

```text
<write dir>/shadercache/gl/<key>.bin      desktop GL: the driver's linked program
<write dir>/shadercache/gles/<key>.bin    OpenGL ES: the same, through the OES entry points
<write dir>/shadercache/vk/<key>.bin      Vulkan: the driver's VkPipelineCache blob
```

| Piece | Where |
|---|---|
| `glGetProgramBinary` / `glProgramBinary` (core GL 4.1) | `GlExecutorPipelines::linkProgram` |
| `glGetProgramBinaryOES` / `glProgramBinaryOES` (ES) | the same function under `KALDIGL_IS_GLES` |
| GL store, keys, entry format, counters | `Lib/KaldiGLCommon/GlProgramCache.{hpp,cpp}` |
| Vulkan pipeline cache (`vk/<key>.bin`, header `'K','V','K','P'`) | `Lib/KaldiVK/VkPipelineCache.{hpp,cpp}` (keyed on `vendorID`, `deviceID`, `driverVersion`, `pipelineCacheUUID`) |
| The seam the host attaches it through | optional `kld_attach_shader_cache` export, probed by `Lotte::Gfx::KaldiContext`, fed from `KaldiContextSettings::shaderCacheSystem`/`-Directory`/`-Log` |
| The switch | `[Graphics] bShaderCache` in the Sandbox's `config.ini` |

A program binary is the strongest artefact the GL family has. Installing one skips
SPIRV-Cross, `glShaderSource`, the driver's GLSL compile **and** the link. Measured on
this tree (llvmpipe under Xvfb, three pipelines):

```text
cold: [shadercache] stored linked program (4932 bytes) as 69ae0a37-…
      [shadercache] stored linked program (5437 bytes) as c95a2690-…
      [shadercache] stored linked program (6445 bytes) as 69f56027-…
warm: [shadercache] linked program served from the cache        (×3)
      [shadercache] 6 hit(s), 0 miss(es); compiler ran 0.00 ms, cache I/O 0.21 ms
```

The warm frame is pixel-identical to the Vulkan one (the known 8-pixel cursor scanline
aside), which is the check that matters: `glProgramBinary` can "succeed" and still draw
wrong (`GL_LINK_STATUS` is re-read after installing, and a refusal compiles instead).

## 2. The key, and why it is not the shader id

A program binary is **driver-specific**: it is that driver's own IR for one program on
one GPU with one build. The key is therefore a 128-bit FNV-1a hash
(`Elv::Util::Fnv1a128`) over:

1. a format tag, `kaldigl-program-cache/1`;
2. the dialect (`gl` or `gles`) - the two libraries must not share entries;
3. `GL_VENDOR`, `GL_RENDERER`, `GL_VERSION` - copying the directory to another machine
   must miss, not serve a foreign blob;
4. for every stage, in order: its `Kld::ShaderStage`, its word count, and every SPIR-V
   word.

The last item is why this key cannot merge with Lotte's old `computeShaderId`: a backend
never sees the WGSL/HLSL source or its id, only `Kld::ShaderBinaryDescriptor`. The two are
content-addressed in two namespaces, and that was a deliberate trade - making them one
would mean a HAL field for the caller's key and a HAL opcode that returns a linked
program, which is a contract change nobody needs while the entries are per driver anyway.

The entry on disk is `'K','G','L','P'`, a version, the driver's `GLenum` format token, the
byte count, then the blob - so a truncated, foreign or stale file is *detected*, not
trusted.

Three rules follow, and they are what a new cache has to keep:

- **Key on what can change the bytes.** Not the file name, the modification time, the mount
  point or the window size: those are the values that make a cache look useless after a
  refactor that changed nothing.
- **Let a miss recompute; do not add an invalidation knob.** A version bump in the entry
  header and a content key are the whole mechanism - there is no "clear the cache" flag
  anywhere in this tree.
- **An artefact only one driver can use is keyed on that driver and lives in its own
  namespace** (`gl/`, `gles/`), instead of pretending a program binary travels between
  machines.

## 3. Failure rules

A cache must never be able to break rendering, so every failure falls through to the
normal compile:

| Situation | What happens |
|---|---|
| No store attached, or `bShaderCache = false` | no lookup, no store; the driver compiles |
| No `gl`/`gles` directory yet | one `isDirectory` probe and no per-file probe - which matters on a PhysFS search path that reaches a slow mount |
| Entry missing | `miss` counter, compile, store |
| Entry corrupt (magic, version, length) | `miss`, recompile, overwrite |
| Driver rejects the blob | `glDeleteProgram`, log `cached program binary rejected; compiling`, recompile |
| Driver has no binary entry points | no lookup at all (`canMoveProgramBinaries()`), everything compiles |
| Store fails (read-only mount) | counted, ignored; the frame is unaffected |

## 4. The other precache option for OpenGL, and one rejected shortcut

The GL family has two ways to avoid compiling GLSL in-process, and they are not
interchangeable:

| Route | Artefact | Status |
|---|---|---|
| `glGetProgramBinary` / `glProgramBinary` | the driver's own linked program | **implemented** (§1). Per driver, so the key carries the driver identity |
| `GL_ARB_gl_spirv` | **OpenGL** SPIR-V, built offline from the GLSL SPIRV-Cross emits, by `glslang` with the OpenGL target | documented, **not implemented**. Portable across drivers of the same GL version, which is its whole appeal |

OpenGL ES has no SPIR-V loader at all, so `glProgramBinaryOES` is the only precache it
gets. That asymmetry is why the program binary is the implemented route: one mechanism
covers both dialects.

The rejected shortcut is worth repeating here, because it looks like it should work:
**Vulkan SPIR-V is not OpenGL SPIR-V.** `glShaderBinary` only accepts modules built for
the `opengl4.3` environment (different memory model, entry-point and built-in handling).
Feeding it the module Lotte embeds was tried on this tree: the driver's link reported
success and the frame came out near black. A legal chain would be Vulkan SPIR-V →
SPIRV-Cross → GLSL → **glslang** → OpenGL SPIR-V, which does not skip the translation at
all - which is why the program binary, that does skip it, won.
[`SHADERS.md`](SHADERS.md) §4 keeps the measurement.

## 5. History: the run-time SPIR-V cache (retired)

### 5.1 What it was

On `naga-experiment`, WGSL was compiled to SPIR-V at start-up by Naga, and
`Lotte::Gfx::ShaderCache` kept the result per shader identity under
`<root>/<target>/<id>.<ext>`: `vulkan/<id>.spv` for the module itself, and reserved
directories for the GL/D3D artefacts. The identity was `computeShaderId()`, a 128-bit
FNV-1a over a format tag, the toolchain tag (`spirv-opt` included), the source language,
the stage, the entry point, the debug flags and the fully include-expanded source - and
nothing environmental, so renaming a file or moving a mount point kept the entry while a
compiler upgrade dropped it.

### 5.2 What it measured

| Measurement | Result |
|---|---|
| Six Naga stages, cold | under 3 ms of compiler time |
| The same six, warm | ~0.1 ms of I/O, `compileNanos == 0` |
| The compile it replaced | 1.2-1.5 ms for six stages, `spirv-opt -O` included |
| The start-up it was blamed for | **not the compiler**: a 2.87 s start-up was a PhysFS search-path walk reaching a sleeping USB mount |

That last row is the useful conclusion and the reason the note survives: a cache can be
perfectly built and still not be the thing on the profile.

### 5.3 Why it went away

Because the compiler did. `offline-shaders-experiment` compiles the modules once, at build
time, and links them into the library, so a warm start and a cold start are the same
start: nothing to look up, nothing to invalidate, nothing to keep in sync with a compiler
version. `LteShaderCache`, `computeShaderId`, `shaderToolchainTag()` and their twelve test
cases were deleted with it. What remained useful was the part about a driver's artefact,
which became §1.

## 6. What is *not* cached, and why

- **D3D pipeline libraries / DXIL.** Both D3D11 and D3D12 now have full command executors
  (\ref mod_kaldid3d11, \ref mod_kaldid3d12), but disk PSO/shader caching is still deferred
  until native Windows validation (`ID3D12PipelineLibrary`).
- **Cross-compiled GLSL and HLSL.** `SPIRV-Cross` costs microseconds for these shaders and
  its output changes with the library version, so caching it would add a key dimension to
  save nothing measurable.

## References

- [`OFFLINE_SHADERS.md`](OFFLINE_SHADERS.md) - the experiment that removed the run-time
  compiler and left the driver caches as the only live ones.
- [`SHADERS.md`](SHADERS.md) - the shader pipeline, and §4's record of the
  `GL_ARB_gl_spirv` attempt.
- [`../../Lib/KaldiGLCommon/GlProgramCache.hpp`](../../Lib/KaldiGLCommon/GlProgramCache.hpp) -
  the GL/GLES store, documented where it lives.
- [`../../Lib/KaldiGLCommon/GlExecutorPipelines.cpp`](../../Lib/KaldiGLCommon/GlExecutorPipelines.cpp) -
  `linkProgram()`, the GL/GLES caller.
- [`../../Lib/KaldiVK/VkPipelineCache.hpp`](../../Lib/KaldiVK/VkPipelineCache.hpp) -
  the Vulkan `VkPipelineCache` store.
- [`../../Lib/Kaldi/KaldiLib.h`](../../Lib/Kaldi/KaldiLib.h) - `MhShaderCacheBinding` and the
  optional `kld_attach_shader_cache` export.
- [`../../Lib/Lotte/GFX/LteKaldiContext.hpp`](../../Lib/Lotte/GFX/LteKaldiContext.hpp) - the host
  half of that seam.
