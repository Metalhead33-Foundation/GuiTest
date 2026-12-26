# MhLib

![Elvavena Mascot](Lib/Elvavena/Elvavena.jpg)
![Euphemy Mascot](Lib/Euphemy/Euphemy.jpg)
![Lotte Mascot](Lib/Lotte/Lotte.jpg)
![Haruka Mascot](Lib/Haruka/Haruka.jpg)
![Kaldi Mascot](Lib/Kaldi/Kaldi.jpg)
![Sepha Mascot](Lib/Sepha/Sepha.jpg)

**All mascot art made by [Lori Hagami](https://www.deviantart.com/lorihagami)!**

--

**MhLib** is an experimental C++ library (hobby project) intended to have the following features:
- 3D rendering engine, abstracting around OpenGL 4.x (4.x, but with optional 4.6 things), OpenGL ES 3.2, Direct3D 11, Vulkan and Direct3D 12.
- Audio engine
- I/O abstractions
- Various convenient utility classes based off .NET and Qt

The documentation is a tree, not a pile of files. This page is the overview; the headers
are the API reference and \subpage docs_index is the documentation tree — the design notes,
one page per module, and the rules they are written under. A module page
(`Lib/<Module>/README.md`, `Tools/<Module>/README.md`) is the source of truth for **what exists
and what is still a TODO**.

## Overview

### Repository layout

| Path | What it is |
|---|---|
| `Lib/` | The engine libraries: every library module below plus `Lib/glad/` (the generated GL/Vulkan loader) is a subdirectory of this folder; `Project.pro` lists them by path |
| `Tools/` | The offline tools (`ShaderGen`, `AssetConverter`, `AssetPacker`, `VoiceAnalyser`, `ScriptingGen`); they are console programs, not libraries, and nothing the engine ships links them |
| `Lib/Elvavena/` | The foundational utility library: device abstraction, containers/allocators, serialization, scope guards, event loop, job graph, profiler, crash reporter, spatial math, networking protocol foundation |
| `Lib/Euphemy/` | The media and platform layer: concrete devices and sockets, `.epak` archives/variants, save storage, image/audio/WebM-video codecs, TLS/AEAD/STUN, compression and crypto proxies, config, optional PMR arenas, CPU asset runtime |
| `Lib/Haruka/` | The pull-based audio graph: mixers, panners, resamplers, streamers, effect chain (biquad/echo/reverb/convolution), advanced spatial scene with Doppler, and the PortAudio output device |
| `Lib/Kaldi/` | The graphics HAL/RHI: the 104-opcode command vocabulary, HAL 1.0–1.1, the recording facade, async upload scheduler, the backend C ABI |
| `Lib/KaldiGL/`, `Lib/KaldiGLES/`, `Lib/KaldiVK/` | The OpenGL, OpenGL ES and Vulkan backends (complete executors) |
| `Lib/KaldiGLCommon/`, `Lib/KaldiD3DCommon/` | Shared sources compiled into the GL family and the D3D family (no library) |
| `Lib/KaldiD3D11/`, `Lib/KaldiD3D12/` | The Direct3D backends: device ownership, capability probes and the command executor, validated on Linux through DXVK Native and vkd3d-proton |
| `Lib/Lotte/` | The graphics/GUI layer above Kaldi: forward + clustered deferred 3D renderer, scene graph (animation/pose/IK/skinning/streaming), GPU asset streaming, canonical asset/world/GUI formats, font/vector formats, rich text, geometry batches, concrete GUI controls and themes. Shaders are compiled offline by `ShaderGen` and embedded |
| `Lib/Sepha/` | The window layer: the abstract `Window` contract, six platform backends, platform services, IME, Linux `evdev` gamepads/haptics, relative pointer/hardware cursors, scripted input, the null window and factory |
| `Lib/SpirvAsm/` | Programmatic SPIR-V assembly library (word-level module writer, reference modules, node-graph model and JSON round trip) |
| `Plugins/` | Optional shared libraries ([docs/PLUGINS.md](docs/PLUGINS.md)): seven Lotte plugins (`Gltf`, `Assimp`, `Procedural`, `Bsp`, `Jkl`, `Build`, `Daggerfall`) and non-Lotte scripting middleware (`Scripting`). No core library links them |
| `WasmJIT/` | The WebAssembly runtime/JIT: the backend-neutral `WasmBase` core, the LibJIT, SLJIT and AsmJit code generators, the managed-WebAssembly and binding tools, and its own test harness |
| `UnitTests/` | The Catch2 suite — the automated gate, including the documentation-tree checks |
| `Sandbox/` | The manual playground; hardcoded paths and experiments are allowed here and it gates nothing |
| `docs/` | The note tree (`docs/index.md` is its root) |
| `extern/` | Submodules (doxygen-awesome-css theme, directx-headers, dxvk, vkd3d-proton, sljit, WasmTestsuite, component-model, SheenBidi, FontPacker, …); never documented by this project. `extern/netsurf/` holds the CSS engine (libcss + libparserutils + libwapcaplet) and is built by its own buildsystem into `build/`, so the engine is the pinned checkout rather than the host copy. `extern/SheenBidi` is vendored into `libLotte`; `extern/FontPacker` is **tooling only** and is not built or linked by `Project.pro` |
| `build/` | Shadow build output — **every** generated artefact goes here, never into the source tree |

### Module status

This is the short version; each module's page has the detailed "implemented vs TODO"
list, and the headers are the API reference.

| Module | Status | What works today | Main remaining work |
|---|---|---|---|
| [Elvavena](Lib/Elvavena/README.md) | Implemented | Device abstraction, containers/allocators, `DataStream`/schema with checked LEB128, bit-level packet codec, networking M4+M5 reference pipeline with adaptive congestion/telemetry and FIFO fragmented ordering, minimal HTTP core, `Obb`/`Capsule`/triangle ray tests & `Bvh`, `JobGraph`/`parallelFor`, `Profiler` + `trace_event` export, `CrashReporter`, event loops/pollers, dynamic libraries, signals/slots | WinSock/IPv6 live validation, `select(2)` fallback, per-handle timers/poll cancellation |
| [Euphemy](Lib/Euphemy/README.md) | Implemented, small gaps | Concrete file/memory/socket/temp devices, `.epak` v1/v2 archives + chunk dedupe + PhysFS archiver + variant resolver, atomic `SaveStorage`, `FileWatcher` + `AssetHotReloader`, UDP `DatagramTransport`, AEAD/X25519 security, RFC 5389 STUN, OpenSSL TLS + chunked/keep-alive HTTP(S), epoll/kqueue/WSAPoll/io_uring/IOCP, zstd/zlib/snappy + crypto proxies, PNG/JPEG/TGA/WebP encode+decode, GIF/DDS/KTX2(Basis seam) decode, WebM VP8/VP9 + Opus streaming, RIFF loop cues, audio/module/resample/convolver, config, optional PMR arenas, CPU asset runtime | `BufferDevice::isValid()` stub; GIF/DDS encoders; built-in Basis transcoder; PMR arena wiring; WinSock/IPv6/kqueue CI |
| [Haruka](Lib/Haruka/README.md) | Implemented | Pull-based `Playable` graph, mixer, matrix/ambisonic panners, resampler, sound/module streamers (`ContiguousRingBuffer`), dry/wet effect chain (biquads, chorus/flanger, compressor, 4-band EQ, distortion, ring mod, echo, reverb, convolver), spatial scene with Doppler, `.mhr` HRTF loader + `HrtfRenderer`, binaural/geometric-acoustics seams, optional `AudioAccelerator` seam, optional PortAudio output device with reconnect | No bundled ray tracer; GPU acceleration deferred; HRTF rejects sample-rate mismatches; hot-unplug test not in CI |
| [Kaldi](Lib/Kaldi/README.md) | Implemented (contract + facade) | HAL 1.0–1.1 contract (`timestampPeriodNs`, `GpuMemoryTelemetry`, `DeviceLost`, tile-local input attachments, `KldUploadScheduler`), 104-opcode command vocabulary, header-only recording facade, merge/deferred-destroy helpers, `KldNativeWindow.hpp` and `KldConfig.hpp` | Swapchain/render-pass RAII proxies; facade test expansion; portable capability fallback |
| [KaldiGL](Lib/KaldiGL/README.md), [KaldiGLES](Lib/KaldiGLES/README.md), [KaldiVK](Lib/KaldiVK/README.md), [KaldiD3D11](Lib/KaldiD3D11/README.md), [KaldiD3D12](Lib/KaldiD3D12/README.md) | Implemented; D3D11/D3D12 validated via DXVK Native / vkd3d-proton | Shared libraries with C ABI exports; real contexts/devices, format/sampler tables, SPIR-V → GLSL/HLSL cross-compilation, complete `processCommandQueue` executors, Vulkan `Vk::PipelineCacheStore` + frames in flight + dedicated transfer queue + set-5 input attachments + debug labels; `KaldiD3D12` adds mesh shaders, per-draw VRS, ROV and reserved tiled resources | `KaldiD3D11` mesh/VRS/ROV/sampler-feedback/tiled; `KaldiD3D12` sampler feedback, DXBC/DXIL & `ID3D12PipelineLibrary` disk caching; DXGI DRED and native Windows validation |
| [KaldiGLCommon](Lib/KaldiGLCommon/README.md), [KaldiD3DCommon](Lib/KaldiD3DCommon/README.md) | Shared sources (no library) | GL/GLES and D3D11/D3D12 common helpers: context layer (`Context`, `ContextConfig`, EGL/GLX), format tables, texture uploads, vertex layouts, SPIR-V cross-compilers, chained through a `.pri` | Nothing pending; grows with each backend |
| [Lotte](Lib/Lotte/README.md) | Implemented (with deferred items) | Forward + Tier-5 clustered deferred 3D renderer, `FrameGraphExecutor`, textured PBR GPU skinning (+ morph + instancing), dynamic motion vectors, `DebugDrawPass`, HDR post-chain, scene graph (`ScenePose`/IK/root-motion, `SceneStreaming`, paging), `GpuAssetStreamer`, canonical formats (`.lmesh`/`.lss`/`.lskel`/`.lskin`/`.lmorph`/`.lanim`/`.lvis`/`.lvmap`/`.lmodel`/`.lprobe`/`.lfog`/`.lsky`/`.lgui`), `WODF` v1–5 + `WODI`, rich text (HarfBuzz, SheenBidi, libunibreak, scissor clipping, LRU eviction), concrete GUI controls/models/themes/accessibility. **No shader compiler** (compiled offline by [`ShaderGen`](Tools/ShaderGen/README.md)) | Custom `SurfaceMaterial` GPU callbacks; scene serialization deliberately deferred; optional font/UI polish items tracked on module page |
| [Sepha](Lib/Sepha/README.md) | Partial | Abstract `Sph::Window` contract, `NullWindow`, `createWindow()`, and **six backends**: X11 (Xlib) and XCB validated live; Wayland built/unexercised; Win32, Cocoa and Android compile-guarded. Relative pointer lock, OS/custom hardware cursors, Linux `evdev` gamepads/hotplug/haptics, XRandR display modes, fullscreen/lifecycle/idle inhibition, XIM spot anchors, XKB `InputLanguageChanged`, physical-key scancodes, scripted input, clipboard/drag-drop, AT-SPI accessibility | Live validation of Wayland, Win32, Cocoa and Android on native hosts; Win32/Cocoa gamepad backends |
| [Gltf](Plugins/Gltf/README.md) | Implemented (plugin) | glTF 2.0 / GLB importer: `GltfAsset` (including `extras.targetNames`), `Gfx::MeshData`, morph targets and skin palettes; links fastgltf/simdjson/simdutf | None known; parser private to one translation unit |
| [Assimp](Plugins/Assimp/README.md) | Implemented (plugin) | Assimp bridge: `IOSystem` over Elvavena devices, `AI_MATKEY_*` material bridge, `aiMesh` to `Gfx::MeshData` builder; links `-lassimp` | Tooling-first replacement by `AssetConverter` |
| [Procedural](Plugins/Procedural/README.md) | Implemented (plugin) | Procedural world-material recipes, CPU evaluation of packed compute blocks, `MaterialDescription` bridge and GPU pack pass | Plugin-owned shader manifest once `ShaderGen` supports multiple tables |
| [Bsp](Plugins/Bsp/README.md) | Implemented (plugin) | Clean-room IBSP 46/47 level reader (Bezier patches, brush submodels `models[1..]`, entities, lightmaps, PVS) and `BspCuller`; wired into `Sandbox` live scenes | Flares and full `.shader` coverage |
| [Jkl](Plugins/Jkl/README.md) | Implemented (plugin) | Clean-room Sith-engine `.gob` 2.0 / `.cmp` / `.mat` / `.jkl` 3D sector-portal reader and `JklCuller` (recursive portal-frustum clipping) | Additional format variants as needed |
| [Build](Plugins/Build/README.md) | Implemented (plugin) | Clean-room Build Engine `.MAP` v7 / `.ART` v1 / `PALETTE.DAT` 2.5D sector-portal reader (concave/holed triangulation, slopes) and `BuildCuller` | Additional sector effects / lighting polish |
| [Daggerfall](Plugins/Daggerfall/README.md) | Implemented (plugin) | Clean-room `WOODS.WLD` / `PAL.PAL` / `TEXTURE.XXX` streaming 2D cell-grid plugin (`DaggerfallGrid`) integrated with `EuphAssetRuntime` and `GpuAssetStreamer` | Interior / dungeon records |
| [Scripting](Plugins/Scripting/README.md) | Implemented (plugin) | Non-Lotte `MhScripting` middleware: direct-QuickJS core & binding runtime (`QuickJS/`), endian-aware scalar/batch/schema binary I/O (`Binary/`), and all WasmJIT embedder seams (`Wasm/` incl. `WasmDelegate`, `WasmItemModel`, `WasmPhysFsIo`) | Optional binding adapters for `Haruka`, `Sepha` and `Lotte` |
| [AssetConverter](Tools/AssetConverter/README.md) | Implemented | Offline converter: glTF 2.0 / Assimp ↔ `.lmesh`/`.lss`/`.lskel`/`.lskin`/`.lmorph`/`.lanim`, material-script inverse, and `expand-visemes` (`.lvis` + `.lvmap` → `.lanim`) | Texture payloads and manifest mode |
| [AssetPacker](Tools/AssetPacker/README.md) | Implemented | Offline `.epak` packer: directory, `.zip`/zip64, `.tar`/`.tar.gz`/`.tar.zst` → deterministic `.epak` (`major = 1`, encrypted `major = 2`, chunk deduplication, `--verify`) | Patch archives |
| [VoiceAnalyser](Tools/VoiceAnalyser/README.md) | Implemented | Offline lip-sync analyser: MP3/WAV/OGG → canonical `.lvis` via `spectral`, `lpc`, `amplitude` or external `rhubarb` | Forced-alignment timings and per-voice formant charts |
| [ScriptingGen](Tools/ScriptingGen/README.md) | Implemented | Offline `mh.scripting/1` descriptor-driven binding generator: emits direct-QuickJS C++ wrappers, TypeScript `.d.ts` declarations, `wasmjit.binding/2` JSON schemas and WasmJIT host-glue scaffolds | Additional descriptors as APIs adopt it |
| [ShaderGen](Tools/ShaderGen/README.md) | Implemented (experiment) | Offline shader compiler driving `dxc` (HLSL) or `naga` (WGSL) + SPIRV-Tools to emit Lotte's embedded `uint32_t` tables | Multi-manifest output for plugins |
| [SpirvAsm](Lib/SpirvAsm/README.md) | Implemented (experiment, milestones i-iv) | Programmatic SPIR-V assembly: word-level module writer, reference modules, node-graph model and JSON round trip | Milestone v (editor UI) and first consumer outside tests |
| [WasmJIT](WasmJIT/README.md) | Partial | Integrated WebAssembly runtime/JIT: `WasmBase` core, `WasmStub`, GNU LibJIT/SLJIT/AsmJit backends, managed/bindings tools, Catch2/spec harness (wired into `Plugins/Scripting`) | Portability outside x86-64 Linux |
| [UnitTests](UnitTests/README.md) | Working | Catch2 suite covering core utilities, codecs, netcode, HAL/backend tables, renderer/GUI/text/record/streaming formats, plugins, scripting, and `[docs]`/`[docs][reuse]` checks | More codec and native non-Linux backend coverage |
| [Sandbox](Sandbox/README.md) | Manual playground | Interactive & `--headless` playground: 3D/level/glTF/lip-sync demos, procedural textures/icons, themes, audio, netcode, TypeScript/QuickJS UI with generated wrappers and `Binary` module | Grows as needed by hand; not part of the gate |


### Building

This is a qmake project. Makefiles are generated artifacts; keep every build product
inside `build/`.

```sh
cd build/Desktop-Debug
/usr/bin/qmake6 ../../Project.pro
env MAKE=/usr/bin/make /usr/bin/make -j16 QMAKE=/usr/bin/qmake6
LD_LIBRARY_PATH=Lib/Elvavena:Lib/Euphemy:Lib/Lotte:Plugins/Gltf:Plugins/Assimp:Plugins/Procedural:Plugins/Bsp:Plugins/Jkl:Plugins/Build:Plugins/Daggerfall:Plugins/Scripting:WasmJIT/WasmBase:Lib/Haruka:Lib/Sepha:Lib/KaldiVK ./UnitTests/UnitTests
LD_LIBRARY_PATH=Lib/Elvavena:Lib/Euphemy:Lib/Lotte:Plugins/Gltf:Plugins/Assimp:Plugins/Procedural:Plugins/Bsp:Plugins/Jkl:Plugins/Build:Plugins/Daggerfall:Plugins/Scripting:WasmJIT/WasmBase:Lib/Haruka:Lib/Sepha ./Sandbox/Sandbox
```

The sibling shared libraries are not found through an rpath, so the `LD_LIBRARY_PATH`
prefix is required when running the binaries from the shadow build tree - including all
eight plugin directories (`Plugins/*`) and `WasmJIT/WasmBase` (for `Plugins/Scripting`)
([docs/PLUGINS.md](docs/PLUGINS.md)).
`UnitTests` also carries `KaldiVK`, because it links the Vulkan backend's translation
layer (`VkUtil`) without creating a device.
`UnitTests` exits non-zero on a failed check; `Sandbox` is a manual playground and is
expected to be edited and run by hand.

Use the absolute `make`/`qmake6` paths: a terminal may rewrite `argv[0]`, and GNU make
then derives a wrong `MAKE` variable and spawns new IDE windows instead of recursive
builds. See `AGENTS.md` for the full rule.

`WasmJIT` is part of the same root build and lands under `build/<config>/WasmJIT/`. It
additionally expects GNU LibJIT, AsmJit, `libffi`, Highway, `nlohmann_json` and Catch2 3.x;
its own test target also needs `wasm-tools` and Node.js. See
[`WasmJIT/README.md`](WasmJIT/README.md) for its module-specific build notes.

The build also needs the **shader compilers the offline pipeline drives**, and vendors
none of them:

| Tool | Needed for | Where |
|---|---|---|
| `dxc` | HLSL → Vulkan SPIR-V (Lotte's own modules, the Sandbox smoke asset) | `ShaderGen`, `Sandbox.pro` |
| `naga` | WGSL → Vulkan SPIR-V (optional; only a `wgsl` manifest entry needs it) | `ShaderGen`, `UnitTests.pro` |
| SPIRV-Tools library | validation (`Validate()`) and optimization (`RegisterPerformancePasses()`) of every module | `ShaderGen`, linked in |
| `glslang` | GLSL → **OpenGL** SPIR-V, for precaching on `GL_ARB_gl_spirv` (documented option, not wired up) | none yet |

They are looked up on `PATH` and every build rule has an override
(`qmake <project>.pro DXC=… NAGA=…`). Nothing in the tree is Rust any more. The reason the
compilers are host tools rather than dependencies is in
[`docs/graphics/OFFLINE_SHADERS.md`](docs/graphics/OFFLINE_SHADERS.md).

### Testing

```sh
cd build/Desktop-Debug
LD_LIBRARY_PATH=Lib/Elvavena:Lib/Euphemy:Lib/Lotte:Plugins/Gltf:Plugins/Assimp:Plugins/Procedural:Plugins/Bsp:Plugins/Jkl:Plugins/Build:Plugins/Daggerfall:Plugins/Scripting:WasmJIT/WasmBase:Lib/Haruka:Lib/Sepha:Lib/KaldiVK ./UnitTests/UnitTests            # everything
LD_LIBRARY_PATH=Lib/Elvavena:Lib/Euphemy:Lib/Lotte:Plugins/Gltf:Plugins/Assimp:Plugins/Procedural:Plugins/Bsp:Plugins/Jkl:Plugins/Build:Plugins/Daggerfall:Plugins/Scripting:WasmJIT/WasmBase:Lib/Haruka:Lib/Sepha:Lib/KaldiVK ./UnitTests/UnitTests "[net]"    # one tag
LD_LIBRARY_PATH=Lib/Elvavena:Lib/Euphemy:Lib/Lotte:Plugins/Gltf:Plugins/Assimp:Plugins/Procedural:Plugins/Bsp:Plugins/Jkl:Plugins/Build:Plugins/Daggerfall:Plugins/Scripting:WasmJIT/WasmBase:Lib/Haruka:Lib/Sepha:Lib/KaldiVK ./UnitTests/UnitTests "[docs]"   # the note tree
```

The suite and its tags are described in [`UnitTests/README.md`](UnitTests/README.md).
The `[docs]` tag is the documentation gate: it checks that every note declares a page
id and is listed in its folder index, that every `\subpage` row resolves, that every
module README is a page listed in [`docs/modules/index.md`](docs/modules/index.md), and
that `## References` is the last section of every note
([`docs/DOCUMENTATION.md`](docs/DOCUMENTATION.md) §11). WasmJIT carries its own
Catch2/spec harness at `build/Desktop-Debug/WasmJIT/Test/WasmJit` (see
[`WasmJIT/docs/TESTING.md`](WasmJIT/docs/TESTING.md)).

### Rendering the documentation

Render the reference (headers plus every note) into the shadow build tree:

```sh
doxygen Doxyfile
$BROWSER build/doxygen/html/index.html
```

The output goes to `build/doxygen/`, never into the source tree. CI renders the same
site and publishes it in [`.github/workflows/doxygen.yml`](.github/workflows/doxygen.yml);
a Doxygen warning becomes an annotation on the run, because the default render is
expected to be warning-free ([`docs/DOCUMENTATION.md`](docs/DOCUMENTATION.md) §8).

### Long-term plans

- Developing Haruka
- Development of the various Kaldi backends
- More development on everything, until we have the foundations for a 3D engine (Lotte)
- Eventual conversion from QMake to CMake (QMake is convenient for usage in QtCreator and other IDEs, making the addition of new files trivial for human developers)
- Expanding [WasmJIT](https://github.com/Metalhead33-Foundation/Wasmjit/tree/master) portability beyond x86-64 Linux (already integrated in the root build and wired into `Plugins/Scripting`).

The project is intended as a spiritual successor of the original 1998 Unreal Engine and 1999 Quake 3 engine, albeit using modern graphics APIs (strictly programmable shaders, no fixed-function or immediate-mode hijinks), surrounded by a utility library loosely inspired by .NET and Qt. The Unreal Engine aspect is mainly manifested in the "rendering backends are dynamic linking libraries loaded at runtime, implementing an abstract interface: the engine itself is strictly backend-agnostic" philosophy, while the Quake 3 engine aspect is manifested in the long-term goal of integrating a spiritual successor of QVM: [WasmJIT](https://github.com/Metalhead33-Foundation/Wasmjit/), a WebAssembly engine that has Euphemy and Elvavena as its dependencies.

