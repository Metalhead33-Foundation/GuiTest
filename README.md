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
| `Tools/` | The offline tools (`ShaderGen`, and the asset converter); they are console programs, not libraries, and nothing the engine ships links them |
| `Lib/Elvavena/` | The foundational utility library: device abstraction, containers/allocators, serialization, scope guards, event loop, networking protocol foundation |
| `Lib/Euphemy/` | The media and platform layer: concrete devices and sockets, image/audio codecs, compression and crypto proxies, configuration, optional PMR arenas, CPU asset runtime |
| `Lib/Haruka/` | The pull-based audio graph: mixers, panners, resamplers, streamers, effect chain (biquad/echo/reverb/convolution), advanced spatial scene with Doppler, and the PortAudio output device |
| `Lib/Kaldi/` | The graphics HAL/RHI: the command vocabulary, HAL 1.0–1.2, the recording facade, the backend C ABI |
| `Lib/KaldiGL/`, `Lib/KaldiGLES/`, `Lib/KaldiVK/` | The OpenGL, OpenGL ES and Vulkan backends (complete executors) |
| `Lib/KaldiGLCommon/`, `Lib/KaldiD3DCommon/` | Shared sources compiled into the GL family and the D3D family (no library) |
| `Lib/KaldiD3D11/`, `Lib/KaldiD3D12/` | The Direct3D backends: device ownership, capability probes and the command executor, validated on Linux through DXVK Native and vkd3d-proton |
| `Lib/Lotte/` | The graphics/GUI layer above Kaldi: GPU asset streaming, font/vector formats, rich text, geometry batches, GUI base and the first renderer passes. Shaders are compiled offline by `ShaderGen` and embedded |
| `Lib/Sepha/` | The window layer: the abstract `Window` contract, the per-system backends, the null window and the factory - the hand-rolled replacement for a third-party windowing library |
| `Plugins/` | The plugins ([docs/PLUGINS.md](docs/PLUGINS.md)): optional shared libraries that link Lotte and converge on its own types - `Plugins/Gltf` (the glTF 2.0 importer), `Plugins/Assimp` (the Assimp bridge), `Plugins/Procedural` (the procedural-material recipe library) and `Plugins/Bsp` (the IBSP level reader). Lotte links none of them; the harnesses and the converter link the `.pri` they need |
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
| [Elvavena](Lib/Elvavena/README.md) | Implemented, networking M4 + M5 reference pipeline, minimal HTTP core, platform I/O seam | Device abstraction, containers/allocators, `DataStream`/schema with checked LEB128, bit-level packet codec, transport-agnostic session with reliable channels/fragmentation/heartbeats, deterministic loopback, clock sync, typed RPC, NetId/component schema/entity registry/interest hooks, snapshot/delta baselines, field-level deltas, interpolation/jitter, prediction/rollback and lockstep helpers, reference replication pipeline, HTTP parser/serializer, checksums/ring buffers, portable `EventPoller`/`EventLoopWakeup` seams, `EventLoop` and `PollingEventLoop`, contiguous streaming ring buffer, scope guards/defer stack, async I/O, thread pool, dynamic libraries, signals/slots | WinSock/IPv6 coverage, `select(2)` fallback, HTTP TLS/chunked/keep-alive, per-handle timers/poll cancellation |
| [Euphemy](Lib/Euphemy/README.md) | Implemented, small gaps | File/memory/socket/temp devices, UDP `DatagramTransport` over `EuphSocket`, minimal HTTP client/server over TCP/UDP, epoll/kqueue/WSAPoll pollers, eventfd/pipe/socket-pair wakeups, optional io_uring and IOCP completion wrappers (accept/connect/fixed buffers), zstd + crypto proxies, PNG/JPEG/TGA/WebP encode+decode, GIF/DDS decode, sound files, module rendering, resampling, convolution, config, optional PMR arenas, CPU asset runtime | `BufferDevice::isValid()` stub; GIF/DDS encoders; WinSock/IPv6/kqueue CI; `select(2)` fallback; `sendmsg` buffer rings |
| [Haruka](Lib/Haruka/README.md) | Implemented | Pull-based `Playable` graph, mixer, matrix/ambisonic panners, resampler, sound/module streamers (using Elvavena's `ContiguousRingBuffer`), in-memory sources, dry/wet effect chain (clamp, crush, biquads, modulated-delay chorus/flanger, compressor, 4-band equalizer, distortion, ring modulator, feedback echo with two-tap mode, algorithmic/convolution reverb, convolver, windowed impulse synthesis, wet ramps/automatic makeup), advanced listener/source scene with distance models, cones, Doppler, listener gain, source-relative/air/room controls, `.mhr` `MinPHR02`/`MinPHR03` HRTF loader + `HrtfRenderer`, host-supplied binaural/geometric-acoustics seams (`BinauralRenderer`/`BinauralPanner`, `GeometricAcoustics`), optional `AudioAccelerator` factory seam, optional PortAudio output device with verified routing and runtime reconnect, and the `Haruka.hpp` umbrella header | No bundled ray tracer (host DSP behind the seams); GPU acceleration deferred behind `AudioAccelerator`; HRTF renderer rejects sample-rate mismatches rather than resampling; a hot-unplug integration test is not part of CI; PortAudio is the deliberate platform backend and `Mixer` stays format-strict by design |
| [Kaldi](Lib/Kaldi/README.md) | Contract + facade implemented | HAL 1.0/1.1/1.2 contract, 98-opcode command vocabulary, header-only recording facade, merge/deferred-destroy helpers, `KldNativeWindow.hpp` (the `Kld::SystemWindowInfo` window descriptor every backend reads; Kaldi links no windowing library) and `KldConfig.hpp` (backend configuration contract) | Swapchain/render-pass RAII proxies; tests for the facade; a portable capability fallback |
| [KaldiGL](Lib/KaldiGL/README.md), [KaldiGLES](Lib/KaldiGLES/README.md), [KaldiVK](Lib/KaldiVK/README.md), [KaldiD3D11](Lib/KaldiD3D11/README.md), [KaldiD3D12](Lib/KaldiD3D12/README.md) | Complete executors; D3D11/D3D12 validated on Linux through DXVK Native and vkd3d-proton | Shared library target and C ABI exports; real context/device creation (GL/GLES: EGL or GLX, WGL on Windows; Vulkan: instance/surface/device/queues; D3D11/D3D12: device + swap chain); format/vertex-input/sampler translation tables (`Lib/KaldiGLCommon/GlUtil`, `Lib/KaldiVK/VkUtil`, `Lib/KaldiD3DCommon/D3DUtil`); SPIR-V → GLSL/HLSL cross-compilation; complete `processCommandQueue` implementations (GL names retired by the driver, Vulkan with three frames in flight, fence-driven retirement and a descriptor ring); explicit swapchain objects on GL/GLES and Vulkan; Vulkan debug labels via `VK_EXT_debug_utils` | Mesh shaders, VRS, ROV, sampler feedback, tile mapping and tiled resources (see [`docs/graphics/BACKEND_MATRIX.md`](docs/graphics/BACKEND_MATRIX.md)); Vulkan depth/stencil readback; verification on native Windows |
| [KaldiGLCommon](Lib/KaldiGLCommon/README.md), [KaldiD3DCommon](Lib/KaldiD3DCommon/README.md) | Shared sources (no library) | GL/GLES and D3D11/D3D12 common helpers: context layer (`Context`, `ContextConfig`, EGL/GLX), format tables, texture uploads, vertex layouts, SPIR-V cross-compilers, chained through a `.pri` | Nothing pending; grows with each backend |
| [Lotte](Lib/Lotte/README.md) | Partial | Kaldi facade aliases, GPU asset streaming, the FontPacker font/vector formats (WODF v1-5 with OpenType shaping tables), the rich-text pipeline (HarfBuzz shaping, SheenBidi bidi, libunibreak breaking), geometry batches, the GUI hierarchy, and the first renderer passes (camera, render target, Lambert forward pass). **No shader compiler**: its modules are compiled offline by [`ShaderGen`](Tools/ShaderGen/README.md) and embedded in the library (see [`docs/graphics/OFFLINE_SHADERS.md`](docs/graphics/OFFLINE_SHADERS.md)) | The forward pass's material texture bindings; a scene loop and the Sandbox frame that shows the 3D renderer; fixed-function state keyed on the material |
| [Sepha](Lib/Sepha/README.md) | Partial | The window layer: the abstract `Sph::Window` contract (drawable, events, keyboard/mouse/text input, fullscreen, cursor) with its input vocabulary, the platform-independent `NullWindow`, `createWindow()` picking native-else-null, and **five backends**: X11 (Xlib) and XCB validated against a live server including a `libKaldiGL` frame read back through X, plus Win32, Cocoa and Android written and reviewed. Produces the `Kld::SystemWindowInfo` a Kaldi backend is created from, and takes nothing else from Kaldi | Build Win32/Cocoa/Android on their own platforms; Wayland; X11 composition (XIM); physical-key scancodes; scripted input for the application headless mode |
| [Gltf](Plugins/Gltf/README.md) | Implemented (plugin) | The glTF 2.0 import plugin: `GltfAsset` from glTF/GLB and the accessor half that builds `Gfx::MeshData`, morph targets and skin palettes; links fastgltf/simdjson/simdutf itself | None known; the parser is private to one translation unit |
| [Assimp](Plugins/Assimp/README.md) | Implemented (plugin) | The Assimp bridge plugin: an `IOSystem` over Elvavena's device abstraction, the `AI_MATKEY_*` material bridge and the `aiMesh` to `Gfx::MeshData` builder; links `-lassimp` itself | Tooling-first replacement by the converter |
| [Procedural](Plugins/Procedural/README.md) | Implemented (plugin) | The procedural-material plugin: the world-material recipe library, the CPU evaluation of the packed block, the `MaterialDescription` bridge and the GPU pack pass | The shaders stay in Lotte's embedded table until ShaderGen can write a second one |
| [Bsp](Plugins/Bsp/README.md) | Implemented (plugin) | The IBSP level plugin: a clean-room reader for revisions 46 and 47, and `BspCuller` - the tree traversal that culls a frame against the frustum and the PVS and writes its index list in batch order | Patches, flares, submodels and lightmap binding; the sandbox does not mount a level archive yet |
| [AssetConverter](Tools/AssetConverter/README.md) | Implemented (meshes and materials) | The offline asset converter: glTF 2.0 (`.gltf`/`.glb`) and Assimp-readable files to `.lmesh`/`.lss`, and canonical files back to glTF or through Assimp's exporters. The material table is written through the `toMaterial` inverse; a lossy decision is reported, not hidden; skeletons, animations, morphs and skins wait for their canonical format | Textures as payloads, a manifest mode, and the skeleton/animation/morph records once they are frozen |
| [AssetPacker](Tools/AssetPacker/README.md) | Implemented | The offline packer of `.epak` archives: a directory, `.zip` or `.tar` to one container (Zstd chunks, embedded `ElvVersionedArchive` manifest), deterministic, `--verify` | Zip64 inputs, patch archives, compressed tar |
| [ShaderGen](Tools/ShaderGen/README.md) | Implemented (experiment) | The offline shader compiler: a console tool that drives `dxc` (HLSL) or `naga` (WGSL), validates and optimizes the modules with SPIRV-Tools, and generates the `const std::uint32_t` tables Lotte links. Build-time only; neither compiler is vendored | Nothing pending; a WGSL manifest entry needs `naga` on `PATH` |
| [SpirvAsm](Lib/SpirvAsm/README.md) | Implemented (experiment, milestones i-iv) | Programmatic SPIR-V assembly: modules built in `uint32_t` from code - no compiler, no text input - plus the node-graph model and its JSON round trip that a future editor and code generator will use (see [`docs/graphics/SPIRV_ASM.md`](docs/graphics/SPIRV_ASM.md)) | Milestone v (the editor itself) and the first shipped consumer outside the suite |
| [WasmJIT](WasmJIT/README.md) | Partial | The experimental WebAssembly runtime/JIT: the backend-neutral `WasmBase` core, `WasmStub` pretty-printer, GNU LibJIT/SLJIT/AsmJit code generators, the managed-WebAssembly and bindings tools, and the Catch2/spec test harness | Portability outside x86-64 Linux, a Wasm bridge into the Sandbox's QuickJS scripting layer, and integration with the MhLib asset/scripting roadmap |
| [UnitTests](UnitTests/README.md) | Working | Catch2 suite: asset runtime behaviour, zstd/Snappy round-trips, PNG/TGA round-trips, font `WODF`/`WODI` round-trips, configuration round-trip, shader compilation, Vulkan/DXGI format tables, the Kaldi window descriptor, backend config clamping, bit-stream/loopback/session netcode, clock/RPC/replication core, snapshot delta baselines and field deltas, interpolation/jitter, prediction/rollback, lockstep, reference pipeline, HTTP parser/TCP/UDP client-server, ring-buffer/event-loop/event-poller/io_uring paths, localhost UDP, and the `[docs]` note-tree checks | More codec and Kaldi backend coverage; WinSock/IPv6/kqueue paths |
| [Sandbox](Sandbox/README.md) | Manual playground | Ad-hoc scenarios: GPU asset streamer, async I/O, image dumps, audio effects, text pipeline, signals, geometry batches, netcode loopback replication | Grows as needed by hand; not part of the gate |


### Building

This is a qmake project. Makefiles are generated artifacts; keep every build product
inside `build/`.

```sh
cd build/Desktop-Debug
/usr/bin/qmake6 ../../Project.pro
env MAKE=/usr/bin/make /usr/bin/make -j16 QMAKE=/usr/bin/qmake6
LD_LIBRARY_PATH=Lib/Elvavena:Lib/Euphemy:Lib/Lotte:Plugins/Gltf:Plugins/Assimp:Plugins/Procedural:Plugins/Bsp:Lib/Haruka:Lib/Sepha:Lib/KaldiVK ./UnitTests/UnitTests
LD_LIBRARY_PATH=Lib/Elvavena:Lib/Euphemy:Lib/Lotte:Plugins/Gltf:Plugins/Assimp:Plugins/Procedural:Plugins/Bsp:Lib/Haruka ./Sandbox/Sandbox
```

The sibling shared libraries are not found through an rpath, so the `LD_LIBRARY_PATH`
prefix is required when running the test binaries from the shadow build tree - including
the plugin build directories (`Plugins/Gltf`, `Plugins/Assimp`, `Plugins/Procedural`, `Plugins/Bsp`),
which the harnesses link ([docs/PLUGINS.md](docs/PLUGINS.md)).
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
LD_LIBRARY_PATH=Lib/Elvavena:Lib/Euphemy:Lib/Lotte:Plugins/Gltf:Plugins/Assimp:Plugins/Procedural:Plugins/Bsp:Lib/Haruka:Lib/Sepha:Lib/KaldiVK ./UnitTests/UnitTests            # everything
LD_LIBRARY_PATH=Lib/Elvavena:Lib/Euphemy:Lib/Lotte:Plugins/Gltf:Plugins/Assimp:Plugins/Procedural:Plugins/Bsp:Lib/Haruka:Lib/Sepha:Lib/KaldiVK ./UnitTests/UnitTests "[net]"    # one tag
LD_LIBRARY_PATH=Lib/Elvavena:Lib/Euphemy:Lib/Lotte:Plugins/Gltf:Plugins/Assimp:Plugins/Procedural:Plugins/Bsp:Lib/Haruka:Lib/Sepha:Lib/KaldiVK ./UnitTests/UnitTests "[docs]"   # the note tree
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
- Eventual integration of [WasmJIT](https://github.com/Metalhead33-Foundation/Wasmjit/tree/master) into this project, to make it a first-class citizen of MhLib.

The project is intended as a spiritual successor of the original 1998 Unreal Engine and 1999 Quake 3 engine, albeit using modern graphics APIs (strictly programmable shaders, no fixed-function or immediate-mode hijinks), surrounded by a utility library loosely inspired by .NET and Qt. The Unreal Engine aspect is mainly manifested in the "rendering backends are dynamic linking libraries loaded at runtime, implementing an abstract interface: the engine itself is strictly backend-agnostic" philosophy, while the Quake 3 engine aspect is manifested in the long-term goal of integrating a spiritual successor of QVM: [WasmJIT](https://github.com/Metalhead33-Foundation/Wasmjit/), a WebAssembly engine that has Euphemy and Elvavena as its dependencies.

