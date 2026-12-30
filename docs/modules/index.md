# Modules {#docs_modules_index}

*One page per module: what it implements, what is still a TODO*

Status: index - Each module has exactly one document —
`<Module>/README.md` (under `Lib/` for the libraries, `Plugins/` for the plugins, `Tools/` for
the offline tools, the root for the harnesses) — and that file is also its Doxygen page. It is the source of truth
for **what exists and what is missing**; the headers are the API reference and
[`../index.md`](../index.md) is where the design reasoning lives. The status words are
fixed ([`../DOCUMENTATION.md`](../DOCUMENTATION.md) §3): **Implemented**, **Partial**,
**Stub**, **Planned**. "Implemented" does not imply "tested" — coverage is recorded on the
[`UnitTests`](../../UnitTests/README.md) page and in each module's own TODO list.

**The libraries**

| Module | Status | What it owns |
|---|---|---|
| \subpage mod_elvavena | Implemented | The foundational library: the device abstraction, containers/allocators, serialization primitives, scope guards, dynamic libraries, the event loop and the transport-agnostic networking protocol. |
| \subpage mod_euphemy | Implemented, small gaps | The media and platform layer: concrete devices, image/audio/WebM-video codecs, `.epak` archives and variant resolution, save storage, compression and crypto proxies, TLS/HTTPS/AEAD/STUN networking, platform event pollers/file watcher, localization, INI configuration, optional PMR arenas and the CPU asset runtime. |
| \subpage mod_haruka | Implemented | The pull-based audio graph: mixers, panners, resamplers, streamers, the effect chain (biquads, chorus/flanger, compressor, equalizer, distortion, ring modulator, echo, reverb), the listener/source scene with Doppler and HRTF, host-supplied binaural/geometric-acoustics seams, and an optional PortAudio output device. |
| \subpage mod_kaldi | Implemented (contract + facade) | The graphics HAL/RHI: the 104-opcode command vocabulary, re-baselined HAL 1.0–1.1, the header-only recording facade, and the C ABI the backends implement. |
| \subpage mod_lotte | Implemented (with deferred items) | The graphics/GUI layer above Kaldi: forward + Tier-5 clustered deferred 3D renderer, HDR post-chain, scene graph (animation, pose blending/IK, skinning, paging/streaming), GPU asset streaming, canonical asset formats, FontPacker font/vector formats (WODF v1-5), rich-text pipeline (HarfBuzz, SheenBidi, libunibreak), procedural/icon passes, and the full concrete GUI control/layout/model/theme/accessibility/`.lgui` suite. |
| \subpage mod_sepha | Partial | The window layer: one abstract `Window`, six platform backends (X11/Xlib and XCB validated, Wayland built/unexercised, Win32/Cocoa/Android compile-guarded), the null window, platform services, clipboard/drag-drop, IME, Linux `evdev` gamepads/haptics, relative pointer/hardware cursors, scripted input and AT-SPI accessibility. |
| \subpage mod_spirvasm | Implemented (experiment, milestones i-iv) | Programmatic SPIR-V assembly: a word-level module writer, three hand-built reference modules, the node-graph model with its registry and validation, and a JSON round trip. **No compiler and no text input**. |
| \subpage mod_wasmjit | Partial | The experimental WebAssembly runtime/JIT: the backend-neutral `WasmBase` core, the `WasmStub` pretty-printer, the GNU LibJIT, SLJIT and AsmJit code generators, the managed-WebAssembly and bindings tools, and its Catch2/spec test harness. |

**The tools**

| Module | Status | What it owns |
|---|---|---|
| \subpage mod_assetpacker | Implemented | The packer half of the `.epak` container (`ASSET_STREAMING.md` §4): a directory, a `.zip` or a `.tar` in, one `.epak` out, with the `ElvVersionedArchive` manifest (package name, version, dependencies), a determinism guarantee and `--verify` |
| \subpage mod_assetconverter | Implemented (meshes, materials, records) | The offline asset converter: glTF 2.0 and Assimp-readable files to `.lmesh`/`.lss`/`.lskel`/`.lskin`/`.lmorph`/`.lanim` and back to glTF or an Assimp export format; the material-script inverse; `expand-visemes` turns a `.lvis` + `.lvmap` into a weights clip. |
| \subpage mod_voiceanalyser | Implemented (four paths) | The lip-sync analyser: a recorded voice line (MP3/WAV/OGG through libsndfile) to a canonical `.lvis` viseme track; the spectral (FFT formants) path by default, the lpc (LPC formants) and amplitude envelope paths, and Rhubarb Lip Sync run as an external tool. Speech timings and a chart per voice are the page's TODO list. |
| \subpage mod_scriptinggen | Implemented | Offline `mh.scripting/1` descriptor-driven binding generator (`Tools/ScriptingGen`): validates descriptors into a typed IR and emits direct-QuickJS C++ wrappers, TypeScript `.d.ts` declarations, lowered `wasmjit.binding/2` JSON schemas and WasmJIT host-glue scaffolds. |
| \subpage mod_shadergen | Implemented (experiment) | The offline shader compiler: a console tool that turns a manifest of HLSL/WGSL sources into `dxc`/`naga` SPIR-V, validates and optimizes it, and generates the byte arrays Lotte links. |
| \subpage mod_shadergrapheditor | Implemented | Standalone Qt6 GUI node-graph editor for `SpirvAsm` material graphs (`lotte-spirv-graph/1` JSON): palette, inspector, live SPIR-V validation, GLSL preview, templates and `.spv` export. |

**The graphics backends**

| Module | Status | What it owns |
|---|---|---|
| \subpage mod_kaldigl | Implemented | The OpenGL 4.3 core backend: EGL/GLX context, capability probe and the complete command executor. |
| \subpage mod_kaldigles | Implemented | The OpenGL ES 3.2 backend: EGL context, capability probe and the ES-specific answers of the shared executor. |
| \subpage mod_kaldivk | Implemented | The Vulkan backend: frames in flight, descriptor/staging rings, explicit swapchains and VMA-backed memory. |
| \subpage mod_kaldid3d11 | Implemented (runs under DXVK Native) | The Direct3D 11 backend: device/context ownership, probes, and a command executor covering the whole opcode vocabulary. Deliberate gaps: mesh shaders, VRS, ROV, sampler feedback, tile mapping. |
| \subpage mod_kaldid3d12 | Implemented (runs under vkd3d-proton) | The Direct3D 12 backend: device/queue ownership, an offscreen mode, probes, and a command executor with a four-range root signature, per-frame descriptor rings, PSO caching, barrier tracking, compute mip generation, mesh shaders, per-draw VRS, ROV and reserved tiled resources. Deliberate gaps: sampler feedback, native Windows SDK validation. |
| \subpage mod_kaldiglcommon | Implemented (shared sources) | Shared implementation of the GL family: context layer, format tables, SPIR-V → GLSL, capability probe and the command executor. No library. |
| \subpage mod_kaldid3dcommon | Implemented (shared sources) | Shared implementation of the D3D family: the DXGI format table, SPIR-V → HLSL, runtime DXBC/DXIL compiler bridge, feature-level table and Linux Win32 shim. No library. |

**The plugins**

| Module | Status | What it owns |
|---|---|---|
| \subpage mod_gltf | Implemented | The glTF 2.0 import plugin (`Plugins/Gltf`): `GltfAsset` from glTF/GLB - materials, textures, geometry metadata, cameras, skins, animation channel metadata, scenes - and the accessor half that builds `Gfx::MeshData`, morph targets and skin palettes. Links fastgltf/simdjson/simdutf itself; Lotte links none of them. |
| \subpage mod_assimp | Implemented | The Assimp bridge plugin (`Plugins/Assimp`): an `IOSystem` over Elvavena's device abstraction, the `AI_MATKEY_*` material bridge and the `aiMesh` to `Gfx::MeshData` builder. Links `-lassimp` itself; Lotte links none. |
| \subpage mod_procedural | Implemented | The procedural-material plugin (`Plugins/Procedural`): the world-material recipe library, the CPU evaluation of the packed compute block (`proceduralParams`, `evaluateProceduralMaterial`, the terrain pair), the `MaterialDescription` bridge and the GPU pack pass. Lotte keeps the atlas helpers, SDF, surface canvas, GUI palette, icon pipeline and the packed block with its passes. |
| \subpage mod_bsp | Implemented | The IBSP level plugin (`Plugins/Bsp`): a clean-room reader for revisions 46 and 47 (lumps, entities, lightmaps, the visibility matrix), and `BspCuller`: the BSP-tree traversal that culls a frame against the frustum and the PVS and writes the frame's index list in `(texture, lightmap)` batch order. No third-party dependency. |
| \subpage mod_jkl | Implemented | The Sith-engine 3D sector-portal level plugin (`Plugins/Jkl`): clean-room readers for `.gob` 2.0 archives, `.cmp` palettes, `.mat` textures and `.jkl` ASCII levels, plus `JklCuller` — recursive 3D portal-frustum clipping emitting material-sorted batches. No third-party dependency. |
| \subpage mod_build | Implemented | The Build Engine 2.5D sector-portal level plugin (`Plugins/Build`): clean-room readers for `.MAP` v7, `.ART` v1 (column-major transpose) and `PALETTE.DAT`, concave/holed sector triangulation with slopes, and `BuildCuller` — recursive portal-frustum clipping emitting `picnum`-sorted batches. No third-party dependency. |
| \subpage mod_daggerfall | Implemented | The Elder Scrolls II: Daggerfall streaming 2D cell-grid plugin (`Plugins/Daggerfall`): clean-room readers for `WOODS.WLD`, `PAL.PAL` and `TEXTURE.XXX`, plus `DaggerfallGrid` — disk-backed on-demand cell streaming, eviction and per-cell frustum culling. No third-party dependency. |
| \subpage mod_scripting | Implemented | Canonical scripting middleware plugin (`MhScripting`, `Plugins/Scripting`): direct-QuickJS core and binding runtime (`QuickJS/{JsCore,JsException,JsDelegate,JsBindingCommon,JsBindingRuntime}`), endian-aware scalar/batch/schema binary I/O (`Binary/{BinaryIo,BinaryQuickJs,SandboxIoGuard}`), and all WasmJIT embedder seams (`Wasm/` incl. `WasmQuickJsBridge`, `WasmContinuationBridge`, `WasmJsBuiltins`, `WasmAgentScheduler`, `WasmComponentExecutorImpl`, `WasmDelegate`, `WasmItemModel`, `WasmHostObjectRegistry`, `WasmDiagnosticsBridge`, `WasmRuntimeHostConfig`, `WasmPhysFsIo`). |

**The harnesses**

| Module | Status | What it owns |
|---|---|---|
| \subpage mod_unittests | Implemented | The Catch2 suite: round-trips, format tables, netcode, the HAL facade, the text pipeline, and the documentation-tree checks. The automated gate. |
| \subpage mod_sandbox | Implemented (scratch) | The manual playground: hardcoded paths and work-in-progress scenarios. Not part of the gate. |

Doxygen 1.18 renders a subdirectory `README.md` as *directory documentation*, which cannot
be the target of a `\subpage`. Each module README therefore opens with one
`\page mod_<module> <Title>` line, which makes the same file a page with a stable id —
exactly once, with no duplicated content ([`../DOCUMENTATION.md`](../DOCUMENTATION.md) §11).
**Adding a module** takes three steps: create `<Module>/README.md` (in `Lib/`, `Plugins/`, `Tools/` or the
root) in the shape of §3, put
the `\page` line at its top, and add one row to the tables above. The `[docs]` test fails
until all three are done. The module list as the build sees it is `CMakeLists.txt`.
