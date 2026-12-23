\page mod_shadergen ShaderGen

# ShaderGen

`ShaderGen` is the **offline shader compiler**: the only program in the tree that runs
a shading-language compiler. It reads a five-column manifest
(`name language stage entry file`), compiles each entry with `dxc` (HLSL) or
`naga` (WGSL) to Vulkan SPIR-V 1.0, validates it with SPIRV-Tools, optimizes it
with `spirv-opt -O`, and writes `LotteShaders.cpp`/`.hpp` into the build tree, where
Lotte links the modules as `const std::uint32_t` arrays.

**Status: Implemented (experiment).** The branch that introduced it is
`offline-shaders-experiment`; [`docs/graphics/OFFLINE_SHADERS.md`](../../docs/graphics/OFFLINE_SHADERS.md)
records why, what it measured and what was deleted with it.

## 1. What it owns

| File | Role |
|---|---|
| `ShaderGen.pro` | A console qmake project: `CONFIG += console c++2a`, `PKGCONFIG += SPIRV-Tools`, and the `DXC=`/`NAGA=` overrides that become `SHADERGEN_DXC`/`SHADERGEN_NAGA` |
| `ShaderGen.cpp` | The whole tool: manifest parsing, compiler invocation, validation, optimization and code emission |

It links **SPIRV-Tools** because the validator and the optimizer have to be the same
version that the backends were validated against, and because a host's `spirv-opt`
binary may be far older than its library (it was: a 2018 build next to the 2026 one).

## 2. What it is not

- It is not a library: nothing in the runtime links it.
- It does not own the shader sources. `Lib/Lotte/Shaders/` holds Lotte's own HLSL and the
  manifest; a game that ships shaders of its own runs the same tool with its own
  manifest (the tool takes the manifest and the output directory as arguments).
- It does not embed anything into a Qt resource. The generated file is plain C++ so
  the tree can move to CMake without revisiting the pipeline.

## 3. The generated output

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

## 4. Build integration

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

## 5. TODO

- **Windows is unverified.** The tool shells out with `system()`/`popen()`, which is
  POSIX-flavoured; an MSVC port wants `_popen` and a quoting strategy for `cmd.exe`.
- **No per-backend variants.** One manifest entry produces one module for every
  backend. A GL-only or D3D-only module would need a `target` column and a second
  table, not a second pipeline.
- **No debug-info switch.** `dxc -Zi` and `--keep-debug` for naga are a manifest column
  away, but nothing asks for them yet.
- **Entry points are pinned to `main`** because `Kld::ShaderBinaryDescriptor` carries
  no entry-point name. Renaming one would mean extending the HAL contract first.

## References

- [`../docs/graphics/OFFLINE_SHADERS.md`](../../docs/graphics/OFFLINE_SHADERS.md) — the
  experiment: measured output, deleted code, verification.
- [`../docs/graphics/SHADERS.md`](../../docs/graphics/SHADERS.md) — the policy this tool
  implements.
- [`../Lotte/Shaders/shaders.manifest`](../../Lib/Lotte/Shaders/shaders.manifest) — the list a
  build consumes.
- [`../Lotte/GFX/LteEmbeddedShader.hpp`](../../Lib/Lotte/GFX/LteEmbeddedShader.hpp) — the API
  the generated table feeds.
- [`docs/graphics/SHADERS.md`](../../docs/graphics/SHADERS.md) §1 — the rule that a
  shading-language compiler is a host tool, never vendored (rule 4).
