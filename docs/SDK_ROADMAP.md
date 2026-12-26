# SDK roadmap {#doc_sdk_roadmap}

*What the five core libraries still need for a production-ready rendering and runtime SDK*

Status: roadmap - Inventories the production-readiness gaps across `Elvavena`, `Euphemy`,
`Sepha`, `Kaldi` (with its five backends) and `Lotte` that belong on the engine side of the
settled game-versus-engine boundary. Each module's own `README.md` remains the authoritative
per-module checklist ([`DOCUMENTATION.md`](DOCUMENTATION.md) §2–§3); this note provides the
cross-module architectural view and should be synced periodically as module checkboxes close.
Audience: contributors prioritising engine/SDK work or deciding whether a proposed feature
belongs in `Lib/` or in a game.

## 1. Document map

| Section | Question it answers |
|---|---|
| §2 | What kind of SDK is MhLib, what stays a game concern (including scripting), and how does this note sync with the module pages? |
| §3 | What does `Elvavena` still need for a production foundation, concurrency, spatial and netcode layer? |
| §4 | What does `Euphemy` still need for platform I/O, security, media, hot-reload and asset persistence? |
| §5 | What does `Sepha` still need for desktop/mobile windowing, raw 3D input, cursors and gamepads? |
| §6 | What does `Kaldi` (and its five backends) still need for PSO caching, pacing, VRAM telemetry and resilience? |
| §7 | What does `Lotte` still need across 3D character rendering, frame-graph execution, streaming, debug draw, text and GUI? |
| §8 | Which platform validations are deferred, and what are the active Linux/X11 execution batches? |
| §9 | References |

## 2. Scope: rendering and runtime SDK, not an all-in-one game engine

MhLib is shaped like a **rendering, platform and runtime SDK** — closer in spirit to
RenderWare or the engine half of Unreal Engine 1 and id Tech 3 before the game module than to
a monolithic modern editor suite. Everything that encodes one genre's rules stays above the
library wall so that games of different genres do not pay for schemas they do not use.

### 2.1 Settled boundaries (not reopened here)

| Boundary | Owner | Governing note |
|---|---|---|
| World, level, map and cell formats; streaming policy; gameplay entities/ECS; quests; AI and navmeshes; save-game schemas | Game or optional plugin (`Plugins/`) | [`ASSET_STREAMING.md`](ASSET_STREAMING.md) §2, §6, §8; [`LEVEL_FORMATS.md`](LEVEL_FORMATS.md) §1 |
| Rigid-body physics, collision worlds, ragdolls and cloth/hair/fluid solvers | Game / external solver (for example Bullet) behind `Lotte::Scene::ScenePhysics` and dynamic GPU buffers | [`ASSET_PIPELINE.md`](ASSET_PIPELINE.md) §2.3.3; [`graphics/RENDERING_ROADMAP.md`](graphics/RENDERING_ROADMAP.md) §8 |
| Authoring rig constraints, DCC solvers and external interchange formats at runtime | Offline tooling (`Tools/AssetConverter`, `FontPacker`, `Tools/VoiceAnalyser`) or optional import plugins | [`ASSET_PIPELINE.md`](ASSET_PIPELINE.md) §1–§3 |
| Core scene-graph file serialisation | Deliberately deferred until a concrete consumer proves layer ownership | [`ASSET_STREAMING.md`](ASSET_STREAMING.md) §2, §6 |
| **Scripting runtime and bindings** | **Game / application concern** — **WasmJIT + QuickJS** is the canonical recommended middleware stack (QuickJS for TypeScript/ES-module UI and glue; \ref mod_wasmjit as the spiritual successor to Quake 3's QVM for sandboxed compiled game and mod logic), without coupling `Lib/` to a script VM. \ref mod_scripting (`Plugins/Scripting/`) holds the stub plugin and automated binding-generator design notes | [`SCRIPTING.md`](SCRIPTING.md) §5; [`ASSET_PIPELINE.md`](ASSET_PIPELINE.md) §4; [`gui/DELEGATION.md`](gui/DELEGATION.md) §6 |
| **Non-Linux and non-X11 live validation** | **Deferred for the time being** — native Windows (`Win32`, `D3D11`/`D3D12`, `WinSock`, `WSAPoll`, `IOCP`), macOS (`Cocoa`), iOS, Android, BSD (`kqueue`), and non-X11 Linux (`Wayland`) live validation remain compile-guarded and deferred. Active SDK work targets Linux + X11/XCB + Vulkan/OpenGL/GLES + headless-testable paths | §8; \ref mod_elvavena; \ref mod_euphemy; \ref mod_sepha; \ref mod_kaldi |
| Hardware ray tracing / path tracing, mesh shaders, bindless descriptors, VRS, work graphs, sparse resources, full voxel GI, stereo VR and linked-list A-buffers | Refused by the five-target baseline (Vulkan 1.0, OpenGL 4.5, OpenGL ES 3.2, Direct3D 11 SM 5.0, Direct3D 12) | [`graphics/RENDERING_ROADMAP.md`](graphics/RENDERING_ROADMAP.md) §8 |

### 2.2 Synchronisation with module pages

Per [`DOCUMENTATION.md`](DOCUMENTATION.md) §2–§3, each `Lib/<Module>/README.md` owns the
ground-truth `Implemented` and `TODOs and known gaps` lists for its module. The sections below
group those open SDK deliverables across \ref mod_elvavena, \ref mod_euphemy, \ref mod_sepha,
\ref mod_kaldi and \ref mod_lotte (while \ref mod_haruka already covers the pull-based audio
graph, DSP effect chain, spatial/HRTF scene, PMR audio budget and PortAudio reconnect path,
with its remaining optional items tracked on its module page). When a feature lands, tick or
remove its checkbox in the owning module `README.md` first and sync this roadmap periodically.

## 3. Elvavena — foundation, concurrency, geometry and netcode protocol

Module page: \ref mod_elvavena.

| Area | Missing SDK capability | Existing seam to build on |
|---|---|---|
| CPU profiler and telemetry (`Util/Runtime/`) | **Landed:** `Profiler`, `ProfileZone`, `ProfileSink`, `ELV_PROFILE_ZONE*` macros, bounded `RingBuffer` frame history, numeric counters and Chrome `trace_event` JSON export (`ElvProfiler.hpp`, `[elvavena][profiler]`). GPU timestamp correlation waits on Kaldi `timestampPeriod` (§6). | `Util/Runtime/ElvProfiler.hpp`, `Util/Runtime/ElvLogging.hpp` |
| DAG task / job graph (`Util/Concurrency/`) | **Landed:** `JobGraph`, `JobCounter`, `JobAffinityRunners` and `parallelFor` over `ThreadPool` (`ElvJobGraph.hpp`, `[elvavena][jobs]`) with dependency fences, cycle validation, configurable grain-size batching and main/render-thread affinity pins. | `Util/Concurrency/ElvJobGraph.hpp`, `ElvThreadPool.hpp`, `ElvAsyncExecutor.hpp` |
| Crash and fatal-diagnostic seam (`Util/Runtime/`) | **Landed:** `CrashReporter` and `CrashContext` (`ElvCrashReport.hpp`, `[elvavena][crash]`) with POSIX signal / Win32 SEH handlers, stack-trace capture, `LogBus` fatal posting, `MemoryLogSink` tail capture, and `RuntimeSettings`/`PackageManifest`/metadata dumps over `Elv::Io::Device`. | `Util/Runtime/ElvCrashReport.hpp`, `ElvLogging.hpp`, `ElvSettings.hpp`, `Io/ElvPackageManifest.hpp` |
| Narrow-phase and dynamic spatial math (`Util/Math/`) | **Landed:** `Obb` and `Capsule` alongside `Aabb`/`Sphere` (`ElvBounds.hpp`), Möller–Trumbore `intersectTriangle` plus `Obb`/`Capsule` ray tests (`ElvRay.hpp`), and rebuildable/refittable `Bvh` alongside `SpatialHash` (`ElvBvh.hpp`, `[bounds][ray][bvh]`) | `Util/Math/ElvBounds.hpp`, `ElvRay.hpp`, `ElvBvh.hpp`, `ElvFrustum.hpp`, `ElvSpatialHash.hpp` |
| Netcode production hardening (`Net/`) | **Partial (adaptive congestion, telemetry & fragmented ordering landed):** `AdaptiveCongestion` (`ElvNetCongestion.hpp`), `Session::peerTelemetry()`/`resetTelemetry()` (`ElvNetSession.hpp`, `[net][congestion][telemetry]`) and strict FIFO ordering across fragmented `ReliableOrdered` messages (`ElvNetSession.cpp`, `[net][session][fragment]`). Deferred: live CI execution of WinSock/IPv6 socket paths (non-Linux validation deferred, §8). | `Net/ElvNetCongestion.hpp`, `ElvNetClockSync.hpp`, `ElvNetFragment.hpp`, `ElvNetSession.hpp` |

## 4. Euphemy — platform I/O, security, media, VFS and CPU asset runtime

Module page: \ref mod_euphemy.

| Area | Missing SDK capability | Existing seam to build on |
|---|---|---|
| Concrete netcode security, STUN and HTTPS/TLS (`Net/`, `Io/`) | **Landed:** OpenSSL 3.x `AeadSessionSecurity` + `makeAeadUdpSecurityPolicy` (X25519, HKDF-SHA256, ChaCha20-Poly1305/AES-256-GCM, 64-bit `ReplayWindow`, `[net][security][euphemy]`), RFC 5389 `StunNatTraversal` over `Elv::Io::DataStream` with UDP hole-punching `probeCandidate` (`[net][stun][euphemy]`), and `TlsDevice` + `makeChunkedHttpBodyCodec` / `makeKeepAliveHook` / HTTPS client & server factories (`[net][http][tls][euphemy]`). | `EuphNetSecurity.hpp`, `EuphStunNatTraversal.hpp`, `EuphTlsDevice.hpp`, `EuphHttpCodecs.hpp` |
| Filesystem watcher and asset hot-reload (`Io/`, `Platform/`) | **Landed:** `FileWatcher` (`inotify` / `kqueue` / `ReadDirectoryChangesW`) and `AssetHotReloader` (`EuphFileWatcher.hpp`, `[euphemy][platform][watcher]`) expose an `Elv::Io::NativeHandle` for `EventPoller` and map changed files back to `AssetCatalog` IDs. | `Platform/EuphFileWatcher.hpp`, `Platform/EuphEventPollerFactory.hpp`, `Asset/EuphAssetRuntime.hpp` |
| Streaming video demux and decode (`Media/`) | **Landed:** `EuphWebmStream.hpp` / `.cpp` (`WebmDemuxer`, `VideoStreamDecoder` over `libvpx` VP8/VP9 + `libopus`, I420 `VideoFrame` → `RGBA8U` `DecodeTarget`, Opus float PCM for Haruka, `VideoSyncClock`, `writeWebmStream`; `[video][webm]`). | `Media/Video/EuphWebmStream.hpp`, `Io/ElvIoDevice.hpp`, `Media/Image/EuphImageDecodeTarget.hpp` |
| Atomic user-data and save-slot persistence (`Io/`) | **Landed:** `resolveUserDataDirectory` and `SaveStorage` (`EuphSaveStorage.hpp`, `[euphemy][save]`) with XDG/macOS/Windows/Android base-dir resolution, atomic temp-file + `fsync` + rename commit, `ESAV` CRC-32C corruption checks, quotas, and `ElvVersionedArchive` helpers (save-game schemas remain game-owned). | `Io/EuphSaveStorage.hpp`, `Io/EuphFile.hpp`, `ElvVersionedArchive.hpp` |
| Multi-target texture compression, audio loop cues, arenas and platform CI | **Landed (Linux):** `EuphWaveMetadata.hpp` RIFF loop cues (`[euphemy][audio][riff]`), `EuphPackageVariant.hpp` platform/API/texture-profile `.epak` resolution (`[epak][variant]`), and `EuphKTX2` Basis Universal (`ETC1S`/`UASTC`) container inspection + pluggable `BasisTranscoder` seam (`[ktx2][basis]`). Deferred: `Euph::Memory::MemoryManager` PMR arena wiring (until memory/fragmentation profiling proves necessary); Windows (`WSAPoll`/`IOCP`/WinSock), macOS/BSD (`kqueue`), and IPv6 CI runs (§8). | `Io/EuphPackageVariant.hpp`, `Media/Image/EuphKTX2.hpp`, `Media/Audio/EuphWaveMetadata.hpp`, `Memory/EuphMemory.hpp`, `.github/workflows/platform-ci.yml` |

## 5. Sepha — windowing, input devices and OS desktop/mobile integration

Module page: \ref mod_sepha.

| Area | Missing SDK capability | Existing seam to build on |
|---|---|---|
| Relative mouse capture and pointer lock | **Landed (X11/XCB + headless):** `MouseMoveEvent` `raw`/`rawDx`/`rawDy`, `Window::isRelativePointerMode()`, `RelativePointerAccumulator`, `rawmove` script command, and X11/XCB `XGrabPointer`/`xcb_grab_pointer` + XInput2 `XI_RawMotion` (warp fallback). **Deferred (§8):** Wayland, Win32, Cocoa. | `SphWindow.hpp`, `SphPlatformAdapters.hpp`, `SphX11Window.cpp`, `SphXcbWindow.cpp` |
| OS hardware cursor shapes and custom bitmaps | **Landed (X11/XCB + headless):** `PointerCursorShape`, `CursorBitmap`, `setCursorShape`/`setCustomCursor`/`clearCustomCursor`/`hasCustomCursor`, `Xcursor` on X11, `xcb-cursor` + XRender ARGB32 on XCB, and `premultiplyCursorArgb32`/`clampedCursorHotspot`. **Deferred (§8):** live Wayland/Win32/Cocoa/Android backends. | `SphWindow.hpp`, `SphPlatformAdapters.hpp`, `SphX11Window.cpp`, `SphXcbWindow.cpp` |
| Desktop gamepad backends, hotplug and haptics | **Landed (Linux `evdev` + headless):** `GamepadManager` (`inotify` hotplug, `EventKind::GamepadDevice`, `FF_RUMBLE`), `GamepadTranslator`, radial/trigger deadzones, `ABS_HAT0X`/`ABS_HAT0Y` D-pad mapping, and `gamepad connect`/`disconnect` scripts. **Deferred (§8):** Win32 (XInput/GameInput) and Cocoa (`GCController`) backends. | `Platform/SphGamepad.hpp`, `SphWindow.hpp`, `SphInputScript.cpp` |
| Display modes, window lifecycle and idle inhibition | **Landed (Linux X11/XCB + headless):** `DisplayMode` + `PlatformServices::displayModes()` (XRandR), `FullscreenMode` (`_NET_WM_BYPASS_COMPOSITOR`), `Maximized`/`Occluded` lifecycle events, and ref-counted idle inhibition (D-Bus `org.freedesktop.ScreenSaver` + `XScreenSaverSuspend`). **Deferred (§8):** Wayland/Win32/Cocoa/Android live verification. | `SphWindow.hpp`, `Platform/SphPlatformServices.hpp`, `Platform/SphLinuxPlatformServices.cpp` |
| Multi-platform verification and IME anchors | **Landed (X11/XCB):** XIM spot-location anchor (`setTextInputCursor` on `X11Window` and `XcbXim`) and live XKB `InputLanguageChanged` notifications (`bcp47FromXkbGroupName`). **Deferred (§8):** live Wayland (`set_cursor_rectangle`), Win32 IME, Cocoa, and Android host verification and activity integration docs. | `Platform/SphX11Window.cpp`, `Platform/SphXcbWindow.cpp`, `Platform/SphXcbXim.cpp` |

## 6. Kaldi — graphics HAL and the five rendering backends

Module pages: \ref mod_kaldi, \ref mod_kaldigl, \ref mod_kaldigles, \ref mod_kaldivk,
\ref mod_kaldid3d11, \ref mod_kaldid3d12.

| Area | Missing SDK capability | Existing seam to build on |
|---|---|---|
| Vulkan and Direct3D PSO / shader-binary disk caching | **Partial (Vulkan landed):** `Vk::PipelineCacheStore` (`VkPipelineCache.hpp`, `[kaldi][vk][cache]`) persists `VkPipelineCache` blobs under `<dir>/vk/<key>.bin` through `kld_attach_shader_cache`. **Deferred (§8):** cached DXBC/DXIL bytecode and `ID3D12PipelineLibrary` PSOs on Direct3D 11/12 (native Windows validation deferred). | `KaldiLib.h` (`MhShaderCacheBinding`, `kld_attach_shader_cache`), `GlProgramCache.hpp`, `VkPipelineCache.hpp`, [`graphics/SHADER_CACHE.md`](graphics/SHADER_CACHE.md) |
| Present modes, frame pacing and swapchain resilience | **Landed (core/VK/GL/GLES):** `PresentModeFlags` / `supportedPresentModes`, `MhRenderingDeviceCreationInfo::presentMode` & `maxFramesInFlight`, Vulkan present-mode selection and frame-slot clamping, and zero-area minimized `SwapchainLost` handling (`[kaldi][capabilities]`). | `KaldiLib.h`, `KldHal.hpp`, `VkExecutorFrames.cpp`, `VkExecutorSwapchains.cpp`, `GlCommandExecutor.cpp` |
| GPU memory telemetry and calibrated timestamps | **Landed (HAL 1.0):** `HalCapabilities::timestampPeriodNs` (`timestampTicksToNanoseconds`) and `Device::queryMemoryTelemetry()` (`GpuMemoryTelemetry`) across `KaldiVK` (VMA `vmaGetHeapBudgets` + `limits.timestampPeriod`) and `KaldiGL`/`KaldiGLES` (`GL_NVX_gpu_memory_info` + `1.0f` ns timer queries) (`[kaldi][capabilities]`). | `KldHal.hpp` (`HalCapabilities`, `GpuMemoryTelemetry`), `KldDevice.hpp`, `VkMemory.hpp` |
| Device-lost diagnostics, input attachments, async uploads and native Windows runs | **Landed (Linux/HAL 1.1):** `HalStatusCode::DeviceLost` and `Device::lastDiagnosticBreadcrumb()`; tile-local input attachments within `RenderPassSubpass` (`InputAttachmentBindingLayout`, `KaldiVK` set-5 `VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT` + by-region dependency, `KaldiGL`/`GLES` `glMemoryBarrier`, `Lotte::Gfx::RenderTarget`); and time-sliced/transfer-queue async upload staging (`KldUploadScheduler.hpp`, `StagingUploadBudget`, `StagingUploadStats`, `KaldiVK` dedicated transfer queue; `[kaldi][subpass][upload]`). **Deferred (§8):** DXGI DRED / `GetDeviceRemovedReason` and native Windows SDK validation of `KaldiD3D11`/`KaldiD3D12`. | `KaldiOperation.hpp` (`RenderPassSubpass`), `KldHal.hpp` (`KaldiHalVersion1_1`), `KldUploadScheduler.hpp`, [`graphics/DIRECT3D_NATIVE.md`](graphics/DIRECT3D_NATIVE.md) |

## 7. Lotte — 3D renderer, asset bridges, scene middleware, text and GUI

Module page: \ref mod_lotte.

| Area | Missing SDK capability | Existing seam to build on |
|---|---|---|
| Full textured PBR GPU skinning (+ morph + instancing) | **Landed:** Canonical 8-channel PBR skinned layout (UV0, UV1, cofactor normal & tangent) across `lambert_skinned*.vert` and `lambert_morph_skinned*.vert`, new `lambert_instanced_skinned.vert` / `lambert_instanced_morph_skinned.vert` / `shadow_instanced_skinned.vert`, textured+shadowed skinned `ForwardPass::record`, `ShadowPass::createInstancedSkinned`, and skinned `OutlinePass::setSkinnedMaskPipeline` (`[forwardpass][skin][outline][lotte]`). | `GFX/LteSkinPalette.hpp`, `GFX/LteForwardPass.hpp`, `GFX/LteShadowMap.hpp`, `GFX/LteOutlinePass.hpp`, [`ASSET_PIPELINE.md`](ASSET_PIPELINE.md) §2.3.5 |
| Dynamic per-object, skinned and morphed motion vectors | **Landed:** `velocity_dynamic.vert`, `velocity_dynamic_skinned.vert` and `velocity_dynamic.frag`, CPU `dynamicScreenVelocity`, `SceneSkinNode::previousPalette()`/`rememberPreviousPalette()`, and `VelocityPass::setDynamicPipelines`/`recordDynamic` overlaying rigid, skinned and morphed-skinned motion vectors onto the camera velocity target (`[motionblur][velocity][lotte]`). | `GFX/LteMotionBlurPass.hpp`, `Scene/LteSceneSkin.hpp`, `GFX/LteMorphUpload.hpp` |
| Runtime pose blending and local rig modifiers (`Scene/`) | **Landed:** `Scene/LteScenePose.hpp` (`RigPose`, `BoneMask::fromBranch`, `blendPoses` with shortest-arc slerp and additive mode, `PoseCrossfade`, `extractRootMotion` with loop wrap-around, analytic `solveTwoBoneIk`, and clamped `solveLookAt`) above `.lanim` clips (`[scene][pose][lotte]`). | `Scene/LteScenePose.hpp`, `Scene/LteSceneAnimation.hpp`, `Scene/LteSceneSkin.hpp` |
| Frame-graph command execution and Tier-5 Clustered Deferred path (`GFX/`) | **Landed:** `GFX/LteFrameGraphExecutor.hpp` (executes compiled `LinearFrameGraph` plans into `Kld::GfxOp` streams with derived `OpImageBarrier`/`OpBufferBarrier` emission, debug labels, dead-pass skipping and physical transient aliasing) and `GFX/LteDeferredPass.hpp` + offline-compiled `gbuffer.frag`/`deferred_lighting.comp` (4-MRT G-buffer, clustered punctual + directional lighting sharing `pbr_shading.hlsl`, CPU `packGBuffer`/`unpackGBuffer`/`shadeDeferredSample`, and `recordWithWboit` composition; `[framegraph][executor],[deferred][batch8c]`). | `GFX/LteFrameGraph.hpp`, `GFX/LteFrameGraphExecutor.hpp`, `GFX/LteDeferredPass.hpp`, `GFX/LteDeferredDetail.hpp`, [`graphics/FRAME_GRAPH.md`](graphics/FRAME_GRAPH.md) §5, [`graphics/TEXTURE_SLOTS.md`](graphics/TEXTURE_SLOTS.md) |
| Asset assembly, LOD chains, mip streaming and renderer payloads (`Asset/`, `GFX/`, `Scene/`) | **Landed:** Transform-free `.lmodel` descriptor (`Asset/LteModelFormat.hpp`), multi-LOD `.lmesh` loader + dithered crossfade (`GFX/LteLod.hpp`), progressive per-mip streaming in `GpuAssetStreamer` (`buildMipPyramidDecodeTarget`, `requestTextureMipLevel`, rollback), async `ScenePager` ↔ `StreamingScheduler`/`GpuAssetStreamer` wiring (`Scene/LteSceneStreaming.hpp`), and `.lprobe`/`.lfog`/`.lsky` codecs + GPU uploads (`GFX/LteWorldDataFormat.hpp`, `[batch8d]`). | `Asset/LteModelFormat.hpp`, `Asset/LteGpuAssetStreamer.hpp`, `GFX/LteLod.hpp`, `GFX/LteWorldDataFormat.hpp`, `Scene/LteScenePaging.hpp`, `Scene/LteSceneStreaming.hpp` |
| Immediate 3D debug draw (`GFX/`) | **Landed:** `GFX/LteDebugDraw.hpp` (`DebugDrawBuffer`, `DebugDrawPass`, `debug_line.vert`/`debug_line.frag`, depth-tested and overlay/x-ray `OpDrawLines` buckets, projected world-space labels, and `Elv::Util::RuntimeSettings` toggles, `[debugdraw][lotte]`). | `GFX/LteDebugDraw.hpp`, `GFX/LteCamera.hpp`, `Lib/Elvavena/Util/Runtime/ElvSettings.hpp` |
| Text and GUI production polish (`Text/`, `Gui/`) | **Landed:** Per-draw scissor clipping in `TextRenderer` (`pushClip`/`popClip`/`clipRect`, per-run `OpSetScissor`), cross-run HarfBuzz shaping context (`shapeTextInContext`, `layoutRunInContext`, RTL logical-order grouping), BCP-47 language tags (`TextAttributes::language`, `TextLayoutOptions::language`), `saveFontFace()` `.wodf` saver wrapper, and `FontAtlas` LRU page eviction (`evictLruPage`); `WindowFrame` movable/resizable inner frames, multi-line `TextArea` (wrapping, scrollbars, undo/redo, clipboard), gamepad/D-pad spatial `FocusRouter` navigation (`focusDirection`, `directionFromAxis`, `gamepadAction`), `Cursor` parsers + 3D model pass hookup (`buildModelDraw`/`recordModelDraw`, `Sandbox/CursorJson`), and declarative `.lgui` binary/text layout format (`LteGuiLayoutFormat`, `[text][clip],[gui][batch8]`). | `Text/LteTextRenderer.hpp`, `LteFontAtlas.hpp`, `LteShaping.hpp`, `Gui/Core/LteFocusRouter.hpp`, `LteCursor.hpp`, `Gui/Controls/LteWindowFrame.hpp`, `LteTextArea.hpp`, `Gui/Core/LteGuiLayoutFormat.hpp`, [`gui/DELEGATION.md`](gui/DELEGATION.md) §3, [`ASSET_PIPELINE.md`](ASSET_PIPELINE.md) §4–§5 |

## 8. Active execution batches (Linux / X11 scope)

**Platform validation boundary:** Native Windows (`Win32`, `D3D11`/`D3D12`, `WinSock`, `WSAPoll`,
`IOCP`, DXGI DRED, `ID3D12PipelineLibrary`), macOS (`Cocoa`), iOS, Android, BSD (`kqueue`), and
non-X11 Linux (`Wayland`) live validation remain **deferred for the time being**. Portable
interfaces and compile-guarded backend branches remain in place so later CI hosts can exercise
them, while active implementation batches focus on Linux + X11/XCB + Vulkan/OpenGL/GLES +
headless-testable paths.

| Batch | Status | Module(s) | Scope |
|---|---|---|---|
| Batch 1 | **Landed** | `Elvavena` | `Obb`/`Capsule`/triangle ray tests and `Bvh`; CPU `Profiler` and `trace_event` export; `AdaptiveCongestion` and `PeerTelemetry` |
| Batch 2 | **Landed** | `Elvavena` | `JobGraph`/`JobCounter`/`parallelFor`; `CrashReporter` fatal-diagnostic seam; strict FIFO ordering across fragmented `ReliableOrdered` packets |
| Batch 3 | **Landed** | `Euphemy` | `SaveStorage` + `resolveUserDataDirectory`; RIFF `smpl`/`cue `/`LIST` `adtl` parser (`SoundFile` + `Haruka`); `FileWatcher` + `AssetHotReloader` |
| Batch 4 | **Landed** | `Kaldi` | Re-baselined HAL 1.0 `timestampPeriodNs` + `GpuMemoryTelemetry`; `Vk::PipelineCacheStore` persistence; present-mode/pacing options, zero-area swapchain handling and device-lost breadcrumbs |
| Refactor + Guard | **Landed** | `Lib/`, `UnitTests/`, docs | Replaced all hand-rolled binary/endian helpers with `Elv::Io::DataStream` and enforced reuse via `AGENTS.md`, `REUSE.md` §5.5, `.agents/skills/mhlib-reuse-and-binary-io/SKILL.md`, and `UnitTests "[docs][reuse]"` |
| **Batch 5** | **Landed** | `Sepha` | Linux X11/XCB + headless: relative mouse capture / pointer lock (XInput2 `XI_RawMotion` + grab/confine), OS hardware cursor shapes and custom RGBA bitmaps, Linux `evdev` gamepads/hotplug/layout/deadzones/haptics, display mode enumeration, borderless vs. exclusive fullscreen, focus/minimize/maximize/occlusion lifecycle, idle inhibition, and XIM spot anchors + XKB `InputLanguageChanged` |
| **Batch 6** | **Landed** | `Euphemy` | Linux-executable networking and TLS: OpenSSL `AeadSessionSecurity`/`makeAeadUdpSecurityPolicy` (X25519 + HKDF-SHA256 + AEAD + 64-bit `ReplayWindow`), RFC 5389 `StunNatTraversal` (built with `Elv::Io::DataStream`) + UDP hole-punching, and OpenSSL `TlsDevice` + chunked/keep-alive `HttpBodyCodec` + HTTPS factories (`MemoryManager` PMR arena wiring deferred until memory/fragmentation profiling proves necessary) |
| **Batch 7** | **Landed** | `Lotte` | Immediate 3D debug draw (`GFX/LteDebugDraw`); full textured PBR GPU skinning (+ morph + instancing + skinned `OutlinePass`, offline shaders regenerated with `dxc`); dynamic per-object/skinned/morphed motion vectors in `VelocityPass` + `SceneSkinNode::previousPalette()`; runtime pose blending, bone masks, root-motion delta extraction, and two-bone analytic IK / look-at modifiers (`Scene/LteScenePose`) |
| **Batch 8A** | **Landed** | `Lotte` (`Text/`) | `TextRenderer` per-draw scissor clipping (`pushClip`/`popClip`/`clipRect`, per-run `OpSetScissor`), cross-run HarfBuzz shaping context (`shapeTextInContext`, `layoutRunInContext`), BCP-47 language tag plumbing, `saveFontFace()` `.wodf` saver wrapper, and `FontAtlas` LRU glyph-page eviction (`evictLruPage`) |
| **Batch 8B** | **Landed** | `Lotte` (`Gui/`), `Sandbox` | Movable/resizable `WindowFrame`, multi-line wrapped/scrollable `TextArea`, spatial gamepad/D-pad `FocusRouter` navigation, `Cursor` parsers + 3D model draw hookup + `Sandbox/CursorJson`, and declarative `.lgui` binary/text layout format (`LteGuiLayoutFormat`) |
| **Batch 8C** | **Landed** | `Lotte` (`GFX/`, `Shaders/`) | `FrameGraphExecutor` (`LinearFrameGraph` command recording, derived image/buffer barriers, physical transient aliasing), and Tier-5 Clustered Deferred (`gbuffer.frag`/`deferred_lighting.comp` compiled with `dxc`, `DeferredPass` + `recordWithWboit`) |
| **Batch 8D** | **Landed** | `Lotte` (`Asset/`, `GFX/`, `Scene/`) | Transform-free `.lmodel` descriptor (`LteModelFormat`), multi-LOD `.lmesh` loader + dithered crossfade (`LteLod`), progressive per-mip texture streaming (`GpuAssetStreamer`), async `ScenePager` ↔ `StreamingScheduler`/`GpuAssetStreamer` wiring (`LteSceneStreaming`), and `.lprobe`/`.lfog`/`.lsky` codecs + GPU upload helpers (`LteWorldDataFormat`) |
| **Batch 8E** | **Landed** | `Euphemy`, `Kaldi` | `Euphemy` variant `.epak` resolver (`EuphPackageVariant`), KTX2 Basis (`ETC1S`/`UASTC`) transcoder seam (`EuphKTX2`), and WebM VP8/VP9 + Opus streaming video (`EuphWebmStream`); `Kaldi` HAL 1.1 tile-local input attachments (`RenderPassSubpass`, `KaldiVK` set-5, `KaldiGL`/`GLES` barrier, `Lotte::Gfx::RenderTarget`) and time-sliced/transfer-queue async upload staging (`KldUploadScheduler`, `KaldiVK` dedicated transfer queue) |

## 9. References

- [`index.md`](index.md) — the documentation root this note belongs to.
- [`DOCUMENTATION.md`](DOCUMENTATION.md) — the ownership rule separating headers, module
  `README.md` status/TODO checklists and cross-cutting `docs/` notes.
- [`ASSET_PIPELINE.md`](ASSET_PIPELINE.md) — canonical runtime formats, offline conversion
  tooling, the master-skeleton/skin/morph/clip freeze and the declarative GUI/scripting
  directions.
- [`ASSET_STREAMING.md`](ASSET_STREAMING.md) — the engine-versus-game world boundary, the
  deferred scene-serialisation decision and the `.epak` package archive container.
- [`LEVEL_FORMATS.md`](LEVEL_FORMATS.md) — spatial-partitioning lessons from the four clean-room
  level plugins and why level formats stay outside core libraries.
- [`REUSE.md`](REUSE.md) — the reuse-before-invention policy and the foundation header inventory.
- [`SCRIPTING.md`](SCRIPTING.md) and \ref mod_wasmjit — the canonical recommended QuickJS +
  WasmJIT scripting stack kept on the application side of the boundary.
- [`graphics/RENDERING_ROADMAP.md`](graphics/RENDERING_ROADMAP.md) — the rendering tiers, the
  refused feature table (§8) and the renderer pickup ledger (§10).
- [`graphics/FRAME_GRAPH.md`](graphics/FRAME_GRAPH.md),
  [`graphics/SHADER_CACHE.md`](graphics/SHADER_CACHE.md) and
  [`graphics/TEXTURE_SLOTS.md`](graphics/TEXTURE_SLOTS.md) — the frame-graph execution seam, the
  backend shader/PSO cache policy and the forward sampler budget.
- [`networking/NETCODE.md`](networking/NETCODE.md) — the Elvavena/Euphemy netcode split and
  session/security/NAT-traversal seams.
- [`gui/CONTROL_MODEL.md`](gui/CONTROL_MODEL.md) and [`gui/DELEGATION.md`](gui/DELEGATION.md) —
  the Lotte GUI widget tree, focus router, item models and script delegation seam.
- \ref mod_elvavena, \ref mod_euphemy, \ref mod_sepha, \ref mod_kaldi, \ref mod_lotte and
  \ref mod_haruka — the per-module status and TODO pages synced with this roadmap.
