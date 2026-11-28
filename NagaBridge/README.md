\page mod_nagabridge NagaBridge

# NagaBridge

`NagaBridge` is the **C ABI over Naga**, the WGSL/GLSL → SPIR-V compiler from the
wgpu project. Naga is a Rust crate with no C or C++ bindings, so this module is a
small `cdylib` (`src/lib.rs`) behind a hand-written header
(`include/NagaBridge.h`), plus the cargo rules that build it and `naga-cli`. Lotte
links the library and calls it from `Lotte::Gfx::compileShaderProgram()`; the
UnitTests shader-asset rule and the Sandbox's offline-shader smoke invoke the CLI.

**Status: Implemented (experiment).** The branch that introduced this module is
`naga-experiment`, and the experiment may be reverted: see
[`docs/graphics/SHADERS.md`](../docs/graphics/SHADERS.md) for what was gained,
what was lost and what was verified. Nothing else in the tree depends on Rust;
only this subproject is built with cargo.

## What it is

| Piece | Purpose |
|---|---|
| `include/NagaBridge.h` | The whole public contract: two enums, one request/result struct pair, one compile function, two free functions, a version query. Bilingual C/C++, no Rust type in the ABI. |
| `src/lib.rs` | The implementation. Parses (WGSL or GLSL), validates, and writes **Vulkan SPIR-V 1.0** for one entry point. Panics are caught and become `NAGA_BRIDGE_STATUS_INTERNAL_ERROR`. |
| `Cargo.toml` | Depends on the vendored `extern/wgpu/naga` by path with `wgsl-in`, `glsl-in` and `spv-out`; `crate-type = ["cdylib"]`. |
| `NagaBridge.pro` | The cargo build (`TEMPLATE = aux`): `libnaga_bridge.so` into `build/<config>/naga-bridge/`, `naga` into `build/<config>/naga-cli/`. |
| `naga.pri` | The consumer side: include path, `-lnaga_bridge`, rpath, and the `NAGA_CLI` variable the shader-asset rules use. |

## Design rules

- **Vulkan SPIR-V 1.0 only.** One blob has to serve the Vulkan backend unchanged
  and the GL/GLES/D3D backends through SPIRV-Cross, so the target is pinned both
  in the bridge (`lang_version = (1, 0)`) and on the CLI (`--spirv-version 1.0`).
- **The coordinate space is not adjusted.** Naga's writer flag
  `ADJUST_COORDINATE_SPACE` is cleared, and the CLI is given
  `--keep-coordinate-space`. `Gfx::ClipSpaceConventions` already maps the engine's
  top-left pixel space onto each backend; letting Naga flip `y` as well draws the
  GUI upside down on Vulkan. This is the one flag a future change is most likely
  to break silently, which is why both call sites say so in a comment.
- **Bindings are explicit.** `fake_missing_bindings` is off: a module without
  `@group`/`@binding` is an authoring error, not something to invent descriptor
  slots for. WGSL requires them anyway.
- **Validation is part of compiling.** Naga's SPIR-V writer consumes `ModuleInfo`,
  so the bridge validates with `ValidationFlags::all()` and
  `Capabilities::empty()` (no optional capabilities, no Shader Model 6 features
  beyond the Vulkan 1.0 floor).
- **One stage per call.** WGSL has no linker and Naga's writer selects one entry
  point, so the bridge takes a stage and an entry point. Lotte compiles stages
  independently; a cross-stage mismatch is caught at pipeline creation instead of
  at compile time.

## Build and consumption

```sh
# Built by the NagaBridge subproject (cargo), always into the build tree:
cd build/Desktop-Debug
/usr/bin/qmake6 ../../Project.pro
env MAKE=/usr/bin/make /usr/bin/make -j16 QMAKE=/usr/bin/qmake6
# artefacts: naga-bridge/release/libnaga_bridge.so
#            naga-cli/release/naga
```

`cargo` must be on `PATH` (or passed as `qmake NAGA_CARGO=/path/to/cargo`), and
the first build needs network access for Naga's dependencies. Projects link the
bridge by including `naga.pri`; `QMAKE_RPATHDIR` points at the build-tree
directory, so the `LD_LIBRARY_PATH` recipe does not have to grow.

## Implemented surface

- WGSL and GLSL input, vertex/fragment/compute stages, a named entry point.
- SPIR-V 1.0 output with `DescriptorSet`/`Binding` and `Location` decorations
  taken from WGSL attributes.
- Optional `OpSource`/`OpLine` debug information.
- Diagnostics from Naga's own emitters (`ParseError`, validation errors) with the
  source snippet, surfaced as `message` and turned into `std::runtime_error` by
  Lotte.
- `naga_bridge_version()` for a log line, and an ABI revision that a consumer can
  compare against its header.

## TODOs and known gaps

- **Windows and macOS are unverified.** The `.pro` file names the `.dll`/`.dylib`
  and the link rule is written for them, but only Linux was built. On Windows the
  cdylib produces no import library, so the DLL has to be copied next to the
  executables.
- **No cross-stage linking.** That is a Naga property, not a TODO; the cost is
  documented in `docs/graphics/SHADERS.md`.
- **No geometry or tessellation stages.** Naga's WGSL front end does not have
  them; the bridge rejects them with `NAGA_BRIDGE_STATUS_INVALID_ARGUMENT` and
  Lotte throws `std::invalid_argument` before the call.
- **`NAGA_VERSION` in `src/lib.rs` is a hand-maintained copy** of the vendored
  workspace version (`extern/wgpu/Cargo.toml`). It only feeds the version string;
  nothing branches on it.
- **A panic is reported, not diagnosed.** The message is the panic payload;
  no backtrace is captured.

## References

- [`../docs/graphics/SHADERS.md`](../docs/graphics/SHADERS.md) — the experiment
  record: why Naga, what replaced what, the two paths (runtime bridge and
  offline CLI) and the acceptance gate.
- [`../Lotte/GFX/LtePipeline.cpp`](../Lotte/GFX/LtePipeline.cpp) — the only
  consumer of the compile function.
- [`../UnitTests/shaders`](../UnitTests/shaders) and
  [`../Sandbox/shaders`](../Sandbox/shaders) — the assets the CLI compiles.
- [Naga](https://github.com/gfx-rs/wgpu/tree/trunk/naga) and
  [wgpu](https://github.com/gfx-rs/wgpu) — the vendored `extern/wgpu` submodule.
- \ref mod_lotte — the library that links the bridge.
- \ref mod_unittests — the suite that checks the ABI directly.
