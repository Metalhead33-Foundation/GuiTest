# MhLib

![Elvavena Mascot](Lib/Elvavena/Elvavena.jpg)
![Euphemy Mascot](Lib/Euphemy/Euphemy.jpg)
![Lotte Mascot](Lib/Lotte/Lotte.jpg)
![Haruka Mascot](Lib/Haruka/Haruka.jpg)
![Kaldi Mascot](Lib/Kaldi/Kaldi.jpg)
![Sepha Mascot](Lib/Sepha/Sepha.jpg)

**All mascot art made by [Lori Hagami](https://www.deviantart.com/lorihagami)!**

--

**MhLib** is an experimental C++20 engine and utility library built as a spiritual successor
to the 1998 Unreal Engine and 1999 Quake 3 engine on modern programmable-shader APIs, paired
with a .NET/Qt-inspired foundation library:

- **Backend-agnostic 3D rendering engine** (`Lotte` over `Kaldi`): forward and clustered
  deferred rendering, strictly programmable shaders compiled offline, and runtime-loaded
  OpenGL 4.x, OpenGL ES 3.2, Vulkan, Direct3D 11, and Direct3D 12 backends.
- **Spatial audio engine** (`Haruka`): pull-based audio graph, effects, Doppler, and HRTF.
- **In-game GUI, rich text, and procedural assets** (`Lotte`, `Plugins/Procedural`).
- **Windowing, I/O, codecs, and networking** (`Sepha`, `Elvavena`, `Euphemy`).
- **Integrated scripting and WebAssembly JIT**: the Quake 3 QVM lineage is realized by
  [WasmJIT](https://github.com/Metalhead33-Foundation/Wasmjit/) (built in-tree on top of
  `Elvavena` and `Euphemy`) and wired into `Plugins/Scripting` alongside direct QuickJS.

The headers are the API reference, \subpage docs_index is the documentation tree, and
[`docs/tutorials/index.md`](docs/tutorials/index.md) is the best starting point for new
users. Each module's README (`Lib/<Module>/README.md`, `Plugins/<Module>/README.md`,
`Tools/<Module>/README.md`) is the source of truth for **what exists and what is still a
TODO**.

## Overview

### Repository layout

| Path | What it is |
|---|---|
| `Lib/` | Core libraries (`Elvavena`, `Euphemy`, `Haruka`, `Kaldi` + backends, `Lotte`, `Sepha`, `SpirvAsm`) plus generated loaders in `Lib/glad/` |
| `WasmJIT/` | Integrated WebAssembly runtime/JIT (`WasmBase`, `WasmStub`, LibJIT/SLJIT/AsmJit backends, tools, and its Catch2/spec harness) |
| `Plugins/` | Optional shared libraries ([`docs/PLUGINS.md`](docs/PLUGINS.md)); no core library links them |
| `Tools/` | Offline console tools (`ShaderGen`, `AssetConverter`, `AssetPacker`, `VoiceAnalyser`, `ScriptingGen`) |
| `UnitTests/` | Catch2 test suite and documentation gate (`[docs]`) |
| `Sandbox/` | Independent standalone QMake playground; not part of the automated gate |
| `cmake/` | Shared build options, vendored `extern/` helpers, `Find*.cmake` modules, `mhlib-consumer.pri.in` for `Sandbox/`, and the installed consumer files (`MhLibConfig.cmake.in`, `MhLibDeploy.cmake`, `MhLib.pri.in`, `mhlib.pc.in`) |
| `examples/consumer/` | Out-of-tree consumer template (CMake and QMake) against an installed MhLib; the packaging check `MhLib.consumer`; game-repository bootstrap script and agent rules (see `examples/consumer/README.md`) |
| `docs/` | Long-form note tree ([`docs/index.md`](docs/index.md)) and tutorials ([`docs/tutorials/index.md`](docs/tutorials/index.md)) |
| `extern/` | Third-party checkouts (never documented here). `netsurf/` (`libcss`) is built into `build/`; `SheenBidi` compiles into `libLotte`; `FontPacker` is tooling-only |
| `build/` | Shadow build output — **every** generated artefact lives here |

### Module status

Short summary; see each module page (or [`docs/modules/index.md`](docs/modules/index.md)) for
the full implemented-vs-TODO breakdown.

| Module | Status | What works today | Main remaining work |
|---|---|---|---|
| [Elvavena](Lib/Elvavena/README.md) | Implemented | Device abstraction, containers/allocators, `DataStream`/schema (checked LEB128), bit-level codecs, M4+M5 networking pipeline (congestion/telemetry, ordered fragments), minimal HTTP core, `Obb`/`Capsule`/ray tests & `Bvh`, `JobGraph`/`parallelFor`, `Profiler`, `CrashReporter`, event loops/pollers, dynamic libs, signals/slots | WinSock/IPv6 live validation, `select(2)` fallback, per-handle timers/poll cancellation |
| [Euphemy](Lib/Euphemy/README.md) | Implemented, small gaps | Concrete file/memory/socket/temp devices, `.epak` v1/v2 archives + PhysFS + variant resolver, atomic `SaveStorage`, `FileWatcher` + hot reload, UDP transport, AEAD/X25519, STUN, OpenSSL TLS + HTTP(S), epoll/kqueue/WSAPoll/io_uring/IOCP, zstd/zlib/snappy + crypto proxies, PNG/JPEG/TGA/WebP, GIF/DDS/KTX2 decode, WebM VP8/VP9 + Opus, audio/module/resample/convolver, config, PMR arenas, CPU asset runtime | `BufferDevice::isValid()` stub; GIF/DDS encoders; built-in Basis transcoder; PMR wiring; WinSock/IPv6/kqueue CI |
| [Haruka](Lib/Haruka/README.md) | Implemented | Pull-based `Playable` graph, mixer, matrix/ambisonic panners, resampler, sound/module streamers, dry/wet FX chain (biquads, chorus/flanger, compressor, EQ, distortion, ring mod, echo, reverb, convolver), spatial scene with Doppler, `.mhr` HRTF + `HrtfRenderer`, binaural/acoustics seams, optional PortAudio output with reconnect | No bundled ray tracer; GPU acceleration deferred; HRTF sample-rate conversion; hot-unplug CI |
| [Kaldi](Lib/Kaldi/README.md) | Implemented (contract + facade) | HAL 1.0–1.1 contract (`timestampPeriodNs`, `GpuMemoryTelemetry`, `DeviceLost`, input attachments, `KldUploadScheduler`), 104-opcode command vocabulary, header-only recording facade, deferred-destroy helpers, `KldNativeWindow.hpp`, `KldConfig.hpp` | Swapchain/render-pass RAII proxies; facade test expansion; portable capability fallback |
| [KaldiGL](Lib/KaldiGL/README.md), [KaldiGLES](Lib/KaldiGLES/README.md), [KaldiVK](Lib/KaldiVK/README.md), [KaldiD3D11](Lib/KaldiD3D11/README.md), [KaldiD3D12](Lib/KaldiD3D12/README.md) | Implemented; D3D11/12 validated via DXVK Native / vkd3d-proton | Runtime-loaded shared libraries with C ABI exports; contexts/devices, format/sampler tables, SPIR-V → GLSL/HLSL, complete command executors; Vulkan pipeline cache, frames in flight, transfer queue, input attachments, debug labels; D3D12 adds mesh shaders, VRS, ROV, reserved tiled resources | D3D11 mesh/VRS/ROV/sampler-feedback/tiled; D3D12 sampler feedback, DXBC/DXIL & `ID3D12PipelineLibrary` disk caching; DXGI DRED & native Windows validation |
| [KaldiGLCommon](Lib/KaldiGLCommon/README.md), [KaldiD3DCommon](Lib/KaldiD3DCommon/README.md) | Shared sources (no library) | Common GL/GLES and D3D11/D3D12 context, format, upload, layout, and SPIR-V cross-compilation helpers compiled directly by each backend's `CMakeLists.txt` | Grows with each backend |
| [Lotte](Lib/Lotte/README.md) | Implemented (with deferred items) | Forward + clustered deferred 3D renderer, `FrameGraphExecutor`, occlusion/Hi-Z/sector-portal culling, PBR GPU skinning/morph/instancing, motion vectors, `DebugDrawPass`, HDR post-chain, scene graph (pose/IK/root-motion, streaming/paging), `GpuAssetStreamer`, canonical asset/world/GUI formats (`WODF` v1–5), rich text (HarfBuzz, SheenBidi, libunibreak), concrete in-game GUI/models/themes/accessibility. Shaders compiled offline by [`ShaderGen`](Tools/ShaderGen/README.md) | Custom `SurfaceMaterial` GPU callbacks; scene serialization deliberately deferred; optional UI polish tracked on module page |
| [Sepha](Lib/Sepha/README.md) | Partial | Abstract `Sph::Window`, `NullWindow`, `createWindow()`, six backends (X11/XCB validated live; Wayland built; Win32/Cocoa/Android compile-guarded), relative pointer, hardware cursors, Linux `evdev` gamepads/haptics, XRandR modes, fullscreen/lifecycle/idle inhibition, IME/XIM, XKB layout changes, scripted input, clipboard/DND, AT-SPI accessibility | Live validation on Wayland, Win32, Cocoa, Android; Win32/Cocoa gamepad backends |
| [Gltf](Plugins/Gltf/README.md) | Implemented (plugin) | glTF 2.0 / GLB importer (`GltfAsset`, `Gfx::MeshData`, morph targets, skin palettes) over `fastgltf`/`simdjson`/`simdutf` | None known |
| [Assimp](Plugins/Assimp/README.md) | Implemented (plugin) | Assimp bridge (`IOSystem` over Elvavena devices, material bridge, `aiMesh` → `Gfx::MeshData`) | Tooling-first replacement by `AssetConverter` |
| [Procedural](Plugins/Procedural/README.md) | Implemented (plugin) | Procedural world-material recipes, CPU compute-block evaluation, `MaterialDescription` bridge, and GPU pack pass | Plugin-owned shader manifest once `ShaderGen` supports multiple tables |
| [Bsp](Plugins/Bsp/README.md) | Implemented (plugin) | Clean-room IBSP 46/47 reader (patches, brush submodels, entities, lightmaps, PVS, `.shader` alpha/decal/`polygonOffset`) and `BspCuller`; feeds `SceneGraph` in `Sandbox` | Flares and full `.shader` coverage |
| [Jkl](Plugins/Jkl/README.md) | Implemented (plugin) | Clean-room Sith `.gob` 2.0 / `.cmp` / `.mat` / `.jkl` sector-portal reader (including translucent water/adjoin handling) and `JklCuller`; feeds `SceneGraph` in `Sandbox` | Additional format variants as needed |
| [Build](Plugins/Build/README.md) | Implemented (plugin) | Clean-room Build `.MAP` v7 / `.ART` v1 / `PALETTE.DAT` 2.5D sector-portal reader (concave/holed triangulation, slopes) and `BuildCuller`; feeds `SceneGraph` in `Sandbox` | Additional sector effects / lighting polish |
| [Daggerfall](Plugins/Daggerfall/README.md) | Implemented (plugin) | Clean-room `WOODS.WLD` / `PAL.PAL` / `TEXTURE.XXX` streaming 2D cell-grid (`DaggerfallGrid`) with `EuphAssetRuntime` + `GpuAssetStreamer`; feeds `SceneGraph` in `Sandbox` | Interior / dungeon records |
| [Scripting](Plugins/Scripting/README.md) | Implemented (plugin) | `MhScripting` middleware: direct QuickJS runtime & bindings (`QuickJS/`), endian-aware binary I/O (`Binary/`), and WasmJIT embedder seams (`Wasm/`, incl. `WasmDelegate`, `WasmItemModel`, `WasmPhysFsIo`) | Optional binding adapters for `Haruka`, `Sepha`, and `Lotte` |
| [AssetConverter](Tools/AssetConverter/README.md) | Implemented | glTF 2.0 / Assimp ↔ `.lmesh`/`.lss`/`.lskel`/`.lskin`/`.lmorph`/`.lanim`, material-script inverse, `expand-visemes` | Texture payloads and manifest mode |
| [AssetPacker](Tools/AssetPacker/README.md) | Implemented | Deterministic `.epak` packer (dir, `.zip`/zip64, `.tar`/`.gz`/`.zst`; v1 / encrypted v2, chunk dedupe, `--verify`) | Patch archives |
| [VoiceAnalyser](Tools/VoiceAnalyser/README.md) | Implemented | Lip-sync analyser: MP3/WAV/OGG → `.lvis` via `spectral`, `lpc`, `amplitude`, or external `rhubarb` | Forced-alignment timings and per-voice formant charts |
| [ScriptingGen](Tools/ScriptingGen/README.md) | Implemented | `mh.scripting/1` descriptor-driven generator: emits QuickJS C++ wrappers, TypeScript `.d.ts`, `wasmjit.binding/2` schemas, and WasmJIT host glue | Additional descriptors as APIs adopt it |
| [ShaderGen](Tools/ShaderGen/README.md) | Implemented (experiment) | Offline shader compiler driving `dxc` (HLSL) or `naga` (WGSL) + SPIRV-Tools to emit Lotte's embedded `uint32_t` tables | Multi-manifest output for plugins |
| [SpirvAsm](Lib/SpirvAsm/README.md) | Implemented (experiment, milestones i–iv) | Programmatic SPIR-V assembly: word-level writer, reference modules, node-graph model, and JSON round trip | Milestone v (editor UI) and first non-test consumer |
| [WasmJIT](WasmJIT/README.md) | Partial | Integrated WebAssembly runtime/JIT (`WasmBase`, `WasmStub`, LibJIT/SLJIT/AsmJit backends, tools, Catch2/spec harness) wired into `Plugins/Scripting` | Portability beyond x86-64 Linux |
| [UnitTests](UnitTests/README.md) | Working | Catch2 suite covering utilities, codecs, netcode, HAL/backend tables, renderer/GUI/text/asset formats, plugins, scripting, and `[docs]`/`[docs][reuse]` gates | More codec and native non-Linux backend coverage |
| [Sandbox](Sandbox/README.md) | Manual playground | Interactive & `--headless` playground: 3D/level/glTF/lip-sync demos, procedural textures/icons, themes, audio, netcode, QuickJS/TypeScript UI | Grows by hand as needed; not part of the gate |

### Building

Core libraries (`Lib/`), `WasmJIT/`, `Plugins/`, `Tools/`, and `UnitTests/` build with
**CMake + Ninja** via `CMakePresets.json`. External dependencies are resolved through
upstream `*Config.cmake` packages, `pkg-config`, and the targeted modules under `cmake/`.
`Sandbox/` stays an independent standalone **QMake** project (`Sandbox/Sandbox.pro`)
consuming `build/cmake-release/mhlib-consumer.pri`.

```sh
# 1. Configure and build core, WasmJIT, plugins, tools, and UnitTests (Release -O3 default)
cmake --preset release
cmake --build build/cmake-release -j16

# 2. Build standalone QMake Sandbox against the CMake build tree
mkdir -p build/Sandbox && cd build/Sandbox
/usr/bin/qmake6 ../../Sandbox/Sandbox.pro MHLIB_BUILD_DIR="$PWD/../cmake-release"
env MAKE=/usr/bin/make /usr/bin/make -j16

# 3. Run directly (BUILD_RPATH / QMAKE_RPATHDIR resolves every .so — no LD_LIBRARY_PATH needed)
./Sandbox
```

The `debug` preset remains available (`cmake --preset debug && cmake --build build/cmake-debug -j16`).

### Using MhLib from another repository

`cmake --install build/cmake-release --prefix <prefix>` produces a relocatable prefix with
headers under `include/MhLib/`, libraries and backends under `<libdir>/MhLib/`, and three consumer
entry points: `find_package(MhLib CONFIG)` (`MhLib::*` targets plus `mhlib_deploy_runtime()`),
`<libdir>/qmake/MhLib.pri` for QMake, and `<libdir>/pkgconfig/mhlib.pc`. A shipped game keeps
every engine shared object beside its executable (the Unreal 1998 layout); backends named by a
bare soname are loaded from there first. The recommended game setup - MhLib as a pinned, editable
submodule built into a project-local prefix - and a ready template live in
`examples/consumer/` (start with its `README.md`); CTest `MhLib.consumer` (label `packaging`)
checks the whole path end to end.

Keep the absolute `/usr/bin/qmake6` and `env MAKE=/usr/bin/make /usr/bin/make` paths for
`Sandbox`: some terminals rewrite `argv[0]` and break recursive `make`. See `AGENTS.md`.

`WasmJIT` expects GNU LibJIT, AsmJit, `libffi`, Highway, `nlohmann_json`, and Catch2 3.x;
its test target optionally uses `wasm-tools` and Node.js. See
[`WasmJIT/README.md`](WasmJIT/README.md) for backend details.

The offline shader pipeline uses **host shader compilers** and vendors none:

| Tool | Needed for | Where |
|---|---|---|
| `dxc` | HLSL → Vulkan SPIR-V (Lotte modules, Sandbox smoke asset) | `ShaderGen`, `Sandbox/Sandbox.pro` |
| `naga` | WGSL → Vulkan SPIR-V (optional; only `wgsl` manifest entries) | `ShaderGen`, `UnitTests/CMakeLists.txt` |
| SPIRV-Tools | validation (`Validate()`) and optimization (`RegisterPerformancePasses()`) | `ShaderGen`, linked in |
| `glslang` | GLSL → **OpenGL** SPIR-V (`GL_ARB_gl_spirv` precaching; optional) | not wired yet |

Override discovery with `-DMHLIB_DXC=... -DMHLIB_NAGA=...` in CMake or `DXC=...` in
`Sandbox.pro`. See [`docs/graphics/OFFLINE_SHADERS.md`](docs/graphics/OFFLINE_SHADERS.md).

### Testing

```sh
ctest --test-dir build/cmake-release --output-on-failure    # focused CTest suites
./build/cmake-release/UnitTests/UnitTests "[net]"           # one Catch2 tag
./build/cmake-release/UnitTests/UnitTests "[docs]"          # documentation gate
./build/cmake-release/WasmJIT/Test/WasmJit "[layering]"     # WasmJIT harness
```

Tags are listed in [`UnitTests/README.md`](UnitTests/README.md); WasmJIT's Catch2/spec
harness lives at `build/cmake-release/WasmJIT/Test/WasmJit` (see
[`WasmJIT/docs/TESTING.md`](WasmJIT/docs/TESTING.md)). The `[docs]` tag enforces page ids,
folder indexes, `\subpage` rows, module README registration in
[`docs/modules/index.md`](docs/modules/index.md), and trailing `## References` sections
([`docs/DOCUMENTATION.md`](docs/DOCUMENTATION.md) §11).

### Rendering the documentation

```sh
doxygen Doxyfile
$BROWSER build/doxygen/html/index.html
```

Output lands in `build/doxygen/`, never the source tree. CI renders the same site via
[`.github/workflows/doxygen.yml`](.github/workflows/doxygen.yml), where the default render
is expected to be warning-free ([`docs/DOCUMENTATION.md`](docs/DOCUMENTATION.md) §8).

### Remaining work

The original milestones — `Haruka`, all five `Kaldi` backends, the `Lotte` 3D engine, the
CMake migration, and `WasmJIT` integration — are complete. What remains is tracked by
domain:

- **Platform validation beyond Linux x86-64:** live testing of Wayland, Win32, Cocoa, and
  Android in `Sepha`; native Windows validation and `DXBC`/`DXIL` + `ID3D12PipelineLibrary`
  disk caching in `KaldiD3D11`/`KaldiD3D12`; WinSock/IPv6/kqueue CI in `Elvavena`/`Euphemy`.
- **WasmJIT portability:** expanding codegen and runtime support beyond x86-64 Linux.
- **Tooling & scripting extensions:** multi-manifest `ShaderGen` for plugins, texture
  payloads and manifest mode in `AssetConverter`, patch archives in `AssetPacker`, and
  optional binding adapters for `Haruka`, `Sepha`, and `Lotte`.
- **Deferred roadmap items:** tracked in
  [`docs/graphics/RENDERING_ROADMAP.md`](docs/graphics/RENDERING_ROADMAP.md),
  [`docs/gui/GUI_ROADMAP.md`](docs/gui/GUI_ROADMAP.md), and
  [`docs/SDK_ROADMAP.md`](docs/SDK_ROADMAP.md).
