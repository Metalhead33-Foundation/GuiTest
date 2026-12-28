\page mod_shadergen ShaderGen

# ShaderGen

`ShaderGen` is the **offline shader compiler**: the only program in the tree that runs
a shading-language compiler. It reads a five-column manifest
(`name language stage entry file`), compiles each entry with `dxc` (HLSL) or
`naga` (WGSL) to Vulkan SPIR-V 1.0, validates it with SPIRV-Tools, optimizes it
with `spirv-opt -O`, and writes `LotteShaders.cpp`/`.hpp` into the build tree, where
Lotte links the modules as `const std::uint32_t` arrays.

**Status: Implemented.** [`docs/graphics/OFFLINE_SHADERS.md`](../../docs/graphics/OFFLINE_SHADERS.md)
records why offline compilation replaced the run-time compilers, what it measured, and what was
deleted with it.

## 1. CLI usage

```text
ShaderGen <manifest> <output-dir> [--dxc <path>] [--naga <path>] [--debug-info]
          [--baseline <stats-file>] [--write-stats <stats-file>]
          [--spv-only] [--output-stem <name>]
          [--namespace <ns>] [--symbol-prefix <prefix>]
```

For custom game shaders, `--spv-only` emits standalone `.spv` files suitable for loading through
`Elv::Io::System` (`PhysFS::System`) and `Lotte::Gfx::ShaderLibrary`, while `--output-stem`,
`--namespace`, and `--symbol-prefix` emit a standalone C++ table with an inline
`embeddedShaders()` helper that games can register via
`ShaderLibrary::registerEmbeddedTable()`.

## 2. What it owns

| File | Role |
|---|---|
| `ShaderGen.pro` | A console qmake project: `CONFIG += console c++2a`, `PKGCONFIG += SPIRV-Tools`, and the `DXC=`/`NAGA=` overrides that become `SHADERGEN_DXC`/`SHADERGEN_NAGA` |
| `ShaderGen.cpp` | The whole tool: manifest parsing, compiler invocation, validation, optimization and code emission |

It links **SPIRV-Tools** because the validator and the optimizer have to be the same
version that the backends were validated against, and because a host's `spirv-opt`
binary may be far older than its library (it was: a 2018 build next to the 2026 one).

It also links **SPIRV-Cross** (`-lspirv-cross-core -lspirv-cross-glsl -lspirv-cross-hlsl`),
which is the same library the GL and D3D backends translate through at run time. That link
is for the *report* only: the statistics line measures the GLSL and HLSL text the two
backends will compile, and the resource and interface counts come from the same reflection
they use. Nothing the tool embeds depends on it.

## 3. What it is not

- It is not a library: nothing in the runtime links it.
- It does not own the shader sources. `Lib/Lotte/Shaders/` holds Lotte's own HLSL and the
  manifest; a game that ships shaders of its own runs the same tool with its own
  manifest (the tool takes the manifest and the output directory as arguments).
- It does not embed anything into a Qt resource. The generated file is plain C++ so
  the tree can move to CMake without revisiting the pipeline.

## 4. The generated output

```cpp
// generated, build tree only
const std::uint32_t kModule0_gui_colour_vert[] = { 0x07230203u, … };
extern const Lotte::Gfx::EmbeddedShader kEmbeddedShaders[] = {
	{ "gui.colour.vert", Kld::ShaderStage::Vertex, "main", "hlsl",
	  kModule0_gui_colour_vert, sizeof(kModule0_gui_colour_vert) / sizeof(std::uint32_t) },
	…
};
extern const char kEmbeddedShaderToolchainTag[] = "… + spirv-opt v2026.4 -O";
```

The intermediate `.spv` files are kept next to it under `spirv/`, so a disassembly of
what actually shipped is one `spirv-dis` away.

### 4.1 The statistics line

Bytes are not the scarce resource - the optimizer's own comment says instructions are - so
every module also prints one review line, analysed from the *optimized* SPIR-V:

```text
  lambert.frag     fragment 189944 -> 189912 bytes  47478 w  10326 instr   56 res   7 in   5 out  252542 glsl  254427 hlsl
```

| Field | Meaning |
|---|---|
| `w` | module length in 32-bit words |
| `instr` | SPIR-V instruction count, counted from the module's word stream |
| `res` | resources: sampled/separate images, samplers, uniform and storage buffers, storage images |
| `in` / `out` | stage input / output variables |
| `glsl` / `hlsl` | byte size of the SPIRV-Cross translation (GLSL as `GlSpirvShader` builds it; HLSL at Shader Model 5.0); `0` when SPIRV-Cross refuses the module, as it does for the tessellation stages |

The summary line carries the totals (`… bytes, … instructions embedded into …`).

`--write-stats <file>` saves the numbers (`name instructions words glsl-bytes hlsl-bytes`, one
module a line) and `--baseline <file>` prints each module's delta against a saved file:

```text
  lambert.frag     fragment 189944 -> 189912 bytes  47478 w  10326 instr ...  252542 glsl  254427 hlsl  (+14 instr, +96 glsl, +0 hlsl)
```

**The report is never a gate.** `spirv-opt`, SPIRV-Cross and the driver each produce their
own final mix, so a number here is a signal to look at a diff, not a build condition: the
tool fails only on a compiler diagnostic, an invalid module or a refused optimization
([`docs/graphics/OFFLINE_SHADERS.md`](../../docs/graphics/OFFLINE_SHADERS.md) §4).

## 5. Build integration

`Lotte.pro` owns the rule (the generated file is a source of that library):

```qmake
shadergen.target = LotteShaders.cpp
shadergen.commands = $$SHADERGEN $$PWD/Shaders/shaders.manifest $$OUT_PWD --naga $$NAGA_CLI
shadergen.depends = $$SHADERGEN $$PWD/Shaders/shaders.manifest $$files($$PWD/Shaders/*.hlsl) …
QMAKE_EXTRA_TARGETS += shadergen
PRE_TARGETDEPS += $$SHADER_STAMP
```

`Project.pro` builds `ShaderGen` before `Lotte` (`Lotte.depends = ShaderGen …`), so the tool
exists when the rule first runs.

## 6. TODO

- **Windows is unverified.** The tool shells out with `system()`/`popen()`, which is
  POSIX-flavoured; an MSVC port wants `_popen` and a quoting strategy for `cmd.exe`.
- **No per-backend variants.** One manifest entry produces one module for every
  backend. A GL-only or D3D-only module would need a `target` column and a second
  table, not a second pipeline.
- **Debug info is a flag, not a manifest column.** `--debug-info` appends `dxc -Zi` and
  records `+ debug-info` in the toolchain tag (`SHADER_DEBUG=1` on the qmake side); a
  per-module choice would be a manifest column away.
- **Entry points are pinned to `main`** because `Kld::ShaderBinaryDescriptor` carries
  no entry-point name. Renaming one would mean extending the HAL contract first.

## References

- [`docs/graphics/OFFLINE_SHADERS.md`](../../docs/graphics/OFFLINE_SHADERS.md) — measured output,
  deleted code, verification.
- [`docs/graphics/SHADERS.md`](../../docs/graphics/SHADERS.md) — offline shader policy, including
  rule 4 (host compiler tools are never vendored).
- [`Lib/Lotte/Shaders/shaders.manifest`](../../Lib/Lotte/Shaders/shaders.manifest) — the list a
  build consumes.
- [`Lib/Lotte/GFX/LteEmbeddedShader.hpp`](../../Lib/Lotte/GFX/LteEmbeddedShader.hpp) — the API
  the generated table feeds.
