# SDK roadmap {#doc_sdk_roadmap}

*Completed Linux/X11 SDK baseline and remaining production-readiness gaps across the core libraries*

Status: roadmap - Tracks production-readiness across `Elvavena`, `Euphemy`, `Sepha`, `Kaldi`
(and its five backends) and `Lotte` on the engine side of the settled game-versus-engine
boundary. Each module's own `README.md` (\ref docs_modules_index) remains the authoritative
per-module checklist ([`DOCUMENTATION.md`](DOCUMENTATION.md) §2–§3).
Audience: contributors prioritising engine/SDK work or deciding whether a proposed feature
belongs in `Lib/` or in a game.

## 1. Document map

| Section | Question it answers |
|---|---|
| §2 | What kind of SDK is MhLib, what stays a game concern (including scripting), and how does this note sync with module pages? |
| §3 | What Linux/X11 SDK baseline has already landed across the five core libraries? |
| §4 | What SDK gaps and non-Linux platform validations remain open or deferred? |
| §5 | References |

## 2. Scope: rendering and runtime SDK, not an all-in-one game engine

MhLib is shaped like a **rendering, platform and runtime SDK** — closer in spirit to
RenderWare or the engine half of Unreal Engine 1 and id Tech 3 before the game module than to
a monolithic modern editor suite. Everything that encodes one genre's rules stays above the
library wall so that games of different genres do not pay for schemas they do not use.

### 2.1 Settled boundaries (not reopened here)

| Boundary | Owner | Governing note |
|---|---|---|
| World, level, map and cell formats; streaming policy; gameplay entities/ECS; quests; AI and navmeshes; save-game schemas | Game or optional plugin (`Plugins/`) | [`ASSET_STREAMING.md`](ASSET_STREAMING.md) §2, §6, §8; [`LEVEL_FORMATS.md`](LEVEL_FORMATS.md) §1 |
| Rigid-body physics, collision worlds, ragdolls and cloth/hair/fluid solvers | Game / external solver (for example Bullet) behind `Lotte::Scene::ScenePhysics` and dynamic GPU buffers | [`ASSET_PIPELINE.md`](ASSET_PIPELINE.md) §2.3; [`graphics/RENDERING_ROADMAP.md`](graphics/RENDERING_ROADMAP.md) §8 |
| Authoring rig constraints, DCC solvers and external interchange formats at runtime | Offline tooling (`Tools/AssetConverter`, `FontPacker`, `Tools/VoiceAnalyser`) or optional import plugins | [`ASSET_PIPELINE.md`](ASSET_PIPELINE.md) §1–§3 |
| Core scene-graph file serialisation | Deliberately deferred until a concrete consumer proves layer ownership | [`ASSET_STREAMING.md`](ASSET_STREAMING.md) §2, §6 |
| **Scripting runtime and bindings** | **Game / application concern** — **WasmJIT + QuickJS** is the canonical middleware stack (`Plugins/Scripting`, \ref mod_scripting, **Implemented** across `QuickJS/`, `Binary/` and `Wasm/`, paired with offline `mh.scripting/1` generator \ref mod_scriptinggen) without coupling `Lib/` to a script VM | [`SCRIPTING.md`](SCRIPTING.md); [`ASSET_PIPELINE.md`](ASSET_PIPELINE.md) §4; [`gui/DELEGATION.md`](gui/DELEGATION.md) §6 |
| **Non-Linux and non-X11 live validation** | **Deferred for the time being** — native Windows (`Win32`, `D3D11`/`D3D12`, `WinSock`, `WSAPoll`, `IOCP`), macOS (`Cocoa`), iOS, Android, BSD (`kqueue`), and non-X11 Linux (`Wayland`) live validation remain compile-guarded and deferred | §4; \ref mod_elvavena; \ref mod_euphemy; \ref mod_sepha; \ref mod_kaldi |
| Hardware ray tracing / path tracing, bindless descriptors, work graphs, full voxel GI, stereo VR and linked-list A-buffers | Refused by the baseline contract (Vulkan 1.0, OpenGL 4.3/4.5, OpenGL ES 3.2, Direct3D 11 SM 5.0, Direct3D 12) | [`graphics/RENDERING_ROADMAP.md`](graphics/RENDERING_ROADMAP.md) §8 |

### 2.2 Synchronisation with module pages

Per [`DOCUMENTATION.md`](DOCUMENTATION.md) §2–§3, each module `README.md` owns the
ground-truth `Implemented` and `TODOs and known gaps` lists. This note groups the cross-module
picture across \ref mod_elvavena, \ref mod_euphemy, \ref mod_sepha, \ref mod_kaldi and
\ref mod_lotte (with \ref mod_haruka tracked on its own page). When a feature lands, update the
owning module `README.md` first and sync the two tables below.

## 3. Completed Linux/X11 SDK baseline

Batches 1–8E plus the `DataStream` reuse refactor are **landed** on Linux/X11/headless:

| Module | Landed capabilities | Key headers |
|---|---|---|
| \ref mod_elvavena | CPU `Profiler` + `trace_event` JSON export; `JobGraph`/`JobCounter`/`parallelFor` DAG executor with affinity pins; `CrashReporter` signal/SEH fatal diagnostics; `Obb`/`Capsule`/`intersectTriangle` and refittable `Bvh`; `AdaptiveCongestion`, `PeerTelemetry` and strict FIFO fragmented `ReliableOrdered` delivery; binary-I/O `DataStream` reuse gate (`[docs][reuse]`) | `ElvProfiler.hpp`, `ElvJobGraph.hpp`, `ElvCrashReport.hpp`, `ElvBounds.hpp`, `ElvRay.hpp`, `ElvBvh.hpp`, `ElvNetCongestion.hpp`, `ElvNetSession.hpp` |
| \ref mod_euphemy | OpenSSL 3.x `AeadSessionSecurity` (X25519 + HKDF-SHA256 + AEAD + `ReplayWindow`), RFC 5389 `StunNatTraversal` + hole-punching, `TlsDevice` + chunked/keep-alive `HttpBodyCodec` + HTTPS factories; `FileWatcher` + `AssetHotReloader`; `EuphWebmStream` (VP8/VP9 + Opus); atomic CRC-32C `SaveStorage`; RIFF `smpl`/`cue `/`adtl` metadata; `.epak` v1/v2 + dedupe + `EuphPackageVariant`; `EuphKTX2` Basis (`ETC1S`/`UASTC`) inspection + `BasisTranscoder` seam | `EuphNetSecurity.hpp`, `EuphStunNatTraversal.hpp`, `EuphTlsDevice.hpp`, `EuphHttpCodecs.hpp`, `EuphFileWatcher.hpp`, `EuphWebmStream.hpp`, `EuphSaveStorage.hpp`, `EuphWaveMetadata.hpp`, `EuphPackageArchive.hpp`, `EuphPackageVariant.hpp`, `EuphKTX2.hpp` |
| \ref mod_sepha | Linux X11/XCB + headless: relative pointer lock (`XI_RawMotion` + grab/warp), OS/custom ARGB32 hardware cursors, `evdev` gamepads (`inotify` hotplug, deadzones, `FF_RUMBLE`), XRandR display modes, fullscreen/maximize/occlusion lifecycle, idle inhibition, XIM spot anchors, XKB `InputLanguageChanged`, physical-key scancodes and scripted input | `SphWindow.hpp`, `SphPlatformAdapters.hpp`, `Platform/SphGamepad.hpp`, `Platform/SphPlatformServices.hpp`, `Platform/SphXcbXim.cpp` |
| \ref mod_kaldi | HAL 1.0 `timestampPeriodNs` + `GpuMemoryTelemetry` (`KaldiVK`, `KaldiGL`/`GLES`), present-mode/frame-pacing & zero-area swapchain resilience, `HalStatusCode::DeviceLost` + diagnostic breadcrumbs; `Vk::PipelineCacheStore`; HAL 1.1 tile-local input attachments (`RenderPassSubpass`, VK set-5, GL/GLES barrier) and `KldUploadScheduler` (time-sliced / VK dedicated transfer queue) | `KldHal.hpp`, `KaldiOperation.hpp`, `KldUploadScheduler.hpp`, `VkPipelineCache.hpp`, `VkMemory.hpp` |
| \ref mod_lotte | Textured PBR GPU skinning (+ morph + instancing + skinned `OutlinePass`); dynamic per-object/skinned/morphed motion vectors (`VelocityPass`); `ScenePose` (blending, bone masks, root motion, 2-bone IK, look-at); `FrameGraphExecutor` (barriers, transient aliasing); Tier-5 clustered deferred (`DeferredPass` + `recordWithWboit`); `.lmodel`, multi-LOD `.lmesh` crossfade, progressive mip streaming, async `SceneStreaming`, `.lprobe`/`.lfog`/`.lsky` codecs + GPU uploads; `DebugDrawPass`; `TextRenderer` scissor clipping, cross-run HarfBuzz shaping, BCP-47 tags, `.wodf` saver, `FontAtlas` LRU eviction; `WindowFrame`, `TextArea`, spatial gamepad `FocusRouter`, `Cursor` 3D hookup, declarative binary/text `.lgui` | `GFX/LteForwardPass.hpp`, `LteMotionBlurPass.hpp`, `LteFrameGraphExecutor.hpp`, `LteDeferredPass.hpp`, `LteLod.hpp`, `LteWorldDataFormat.hpp`, `LteDebugDraw.hpp`, `Scene/LteScenePose.hpp`, `LteSceneStreaming.hpp`, `Asset/LteModelFormat.hpp`, `Text/LteTextRenderer.hpp`, `LteFontAtlas.hpp`, `Gui/Core/LteGuiLayoutFormat.hpp` |

## 4. Remaining / deferred SDK gaps

Non-Linux and non-X11 live validation remains **deferred**; portable interfaces and
compile-guarded backend branches stay in place for future CI hosts.

| Module | Gap | Status |
|---|---|---|
| \ref mod_elvavena | WinSock/IPv6 socket CI runs; `select(2)` fallback parity; HTTP keep-alive/per-handle timer cancellation | Deferred (non-Linux / low priority) |
| \ref mod_euphemy | `Euph::Memory::MemoryManager` PMR arena wiring (wait until profiling justifies it); built-in Basis Universal transcoder; GIF/DDS encoders; `BufferDevice::isValid()` stub; Windows (`WSAPoll`/`IOCP`/WinSock), BSD/macOS (`kqueue`) and IPv6 CI | Deferred / open |
| \ref mod_sepha | Live native verification of `Wayland` (incl. `set_cursor_rectangle`), `Win32` (IME + XInput/GameInput), `Cocoa` (IME + `GCController`) and `Android` activity integration | Deferred (non-Linux / non-X11) |
| \ref mod_kaldi | DXBC/DXIL bytecode and `ID3D12PipelineLibrary` disk caching; DXGI DRED / `GetDeviceRemovedReason`; `KaldiD3D11` mesh/VRS/ROV/sampler-feedback/tiled gaps; `KaldiD3D12` sampler feedback; native Windows SDK validation of D3D11/D3D12 | Deferred (non-Linux / backend matrix) |
| \ref mod_lotte | Custom `SurfaceMaterial` GPU callbacks (built-in `IconMaterial` recipes already run in compute); Sandbox velocity-buffer capture wiring; optional font/UI/rendering items tracked on \ref mod_lotte | Open / incremental |

## 5. References

- [`index.md`](index.md) — documentation root.
- [`DOCUMENTATION.md`](DOCUMENTATION.md) — ownership rules across headers, module pages and `docs/`.
- [`ASSET_PIPELINE.md`](ASSET_PIPELINE.md) — canonical runtime formats, offline tooling and asset records.
- [`ASSET_STREAMING.md`](ASSET_STREAMING.md) — engine-versus-game world boundary and `.epak` archives.
- [`LEVEL_FORMATS.md`](LEVEL_FORMATS.md) — spatial-partitioning lessons from the four clean-room level plugins.
- [`REUSE.md`](REUSE.md) — reuse-before-invention policy and foundation header inventory.
- [`SCRIPTING.md`](SCRIPTING.md), \ref mod_scripting, \ref mod_scriptinggen and \ref mod_wasmjit — canonical QuickJS + WasmJIT middleware stack.
- [`graphics/RENDERING_ROADMAP.md`](graphics/RENDERING_ROADMAP.md), [`graphics/FRAME_GRAPH.md`](graphics/FRAME_GRAPH.md), [`graphics/SHADER_CACHE.md`](graphics/SHADER_CACHE.md), [`graphics/TEXTURE_SLOTS.md`](graphics/TEXTURE_SLOTS.md) — rendering tiers, frame graph, shader caching and sampler budget.
- [`networking/NETCODE.md`](networking/NETCODE.md) — netcode split and security/NAT-traversal seams.
- [`gui/CONTROL_MODEL.md`](gui/CONTROL_MODEL.md) and [`gui/DELEGATION.md`](gui/DELEGATION.md) — GUI widget tree, focus routing and delegation.
- \ref mod_elvavena, \ref mod_euphemy, \ref mod_sepha, \ref mod_kaldi, \ref mod_lotte and \ref mod_haruka — authoritative module status pages.
