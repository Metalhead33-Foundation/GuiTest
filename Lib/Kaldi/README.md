\page mod_kaldi Kaldi

# Kaldi

![Mascot](Kaldi.jpg)

Kaldi is the graphics abstraction layer (RHI/HAL) that Lotte is built on. It defines a
backend-agnostic, VM-like command vocabulary and the object-oriented facade that records
it. The rendering backends are separate shared libraries: \ref mod_kaldigl,
\ref mod_kaldigles, \ref mod_kaldivk, \ref mod_kaldid3d11 and \ref mod_kaldid3d12.

**New here? Read [docs/graphics/KALDI_TUTORIAL.md](../../docs/graphics/KALDI_TUTORIAL.md).** It walks through
the raw tagged-union API and the object-oriented facade side by side, with a complete
textured triangle, and explains the retirement, lifetime and threading contracts.

**Status: implemented (contract + facade).** The command vocabulary (104 opcodes), the
re-baselined HAL 1.0/1.1 contract, and the header-only recording facade are usable today.
`KaldiGL`, `KaldiGLES`, `KaldiVK`, `KaldiD3D11` and `KaldiD3D12` implement
`processCommandQueue()` and probe `HalCapabilities`: all five satisfy the unified **HAL 1.0**
baseline, and `KaldiGL`, `KaldiGLES` and `KaldiVK` additionally report **HAL 1.1** (tile-local
subpass input attachments and time-sliced/transfer-queue async staging uploads). The GL family and
Vulkan backends are validated on this host, and the Direct3D 11/12 executors are compiled and
exercised on Linux through DXVK Native / vkd3d-proton as documented in
[`docs/graphics/DIRECT3D_NATIVE.md`](../../docs/graphics/DIRECT3D_NATIVE.md). The Direct3D
translation units compile inside both the `win32` scope and the Linux DXVK Native /
vkd3d-proton blocks of their `.pro` files pending a native Windows SDK/hardware run.

## Build and consumption

| Item | Value |
|---|---|
| CMake target | `Kaldi` (`MhLib::Kaldi`, `INTERFACE` header-only contract + facade) |
| Consumer link | `target_link_libraries(<app> PRIVATE MhLib::Kaldi)` (adds include path; no `-lKaldi`) |
| Depends on | C++20 standard library (links no windowing library and no graphics API) |

## Implemented

| File | Contents |
|---|---|
| `KaldiOperation.hpp` | The command vocabulary: 104 `Opcode` values (ending with `Opcode::NextSubpass`), their POD payload structs, and the `GfxOp` tagged union |
| `KldHal.hpp` | `HalVersion`/`KaldiHalVersion1_0`/`KaldiHalVersion1_1`, `HalCapabilities`, `StagingUploadBudget`, `StagingUploadStats`, `GpuMemoryTelemetry`, `HalStatusCode`, `HalStatus` |
| `KldDevice.hpp` | The abstract backend submission interface `Device` (command queue submission, `queryMemoryTelemetry()`, `lastDiagnosticBreadcrumb()`, and HAL 1.1 async upload controls) |
| `KldDispatch.hpp` | Backend-side dispatch layer: `KLD_OPCODE_LIST` X-macro (`kOpcodeCount == 104`), `opcodeName()`/`isKnownOpcode()`, and computed-goto/`switch` `KLD_DISPATCH_*` macros |
| `KldRenderPassPlan.hpp` | Multi-subpass / tile-local input-attachment render-pass plan (`RenderPassPlan`, `inputAttachmentIndices()`; HAL 1.1) |
| `KldUploadScheduler.hpp` | Time-sliced staging upload queue (`TimeSlicedUploadQueue`, `StagedUploadRequest`; HAL 1.1) |
| `KldCommandBuffer.hpp` | Header-only recording facade: `HandleStorage` (one id pool for every kind), `CommandDispatcher`, `OopFacade` proxies, `mergeCommandBuffers`, `DeferredDestroyQueue`; documented in [docs/graphics/KALDI_TUTORIAL.md](../../docs/graphics/KALDI_TUTORIAL.md) |
| `KldVertexFormat.hpp` | `PrimitiveType`, `VertexStepMode`, `AttributeDescriptor`, `VertexDescriptor` (two streams: per-vertex binding 0 with `stride`, per-instance binding 1 with `instanceStride`) |
| `KldNativeWindow.hpp` | `WindowSystem` (X11, Xcb, Wayland, Win32, Android, Cocoa), `SystemWindowInfo` - the backend-neutral window descriptor a *host* fills and every backend (EGL/GLX/WGL/D3D/Vulkan) reads. Kaldi links no windowing library of any kind |
| `KldConfig.hpp` | Configuration contract: `ContextPurpose`, `DeviceConfig`, `ConfigField`, `ConfigReader`, `ConfigProvider`, and the field-reading helpers that clamp values |
| `KaldiLib.h` | C ABI shared with dynamically loaded backends (device creation, renderer name, version, last error) |

## Macro collisions with platform headers

Kaldi headers are included in the same translation unit as `<X11/Xlib.h>` by the GLX and
Vulkan backends, and Xlib is generous with short, attractive macro names. These
identifiers were therefore renamed, and the reason is recorded on each declaration:

| Was | Is | Because `<X11/X.h>`/`Xdefs.h` defines |
|---|---|---|
| `CompareOp::Always` | `CompareOp::AlwaysPass` | `#define Always 2` |
| `CullMode::None` | `CullMode::NoCulling` | `#define None 0L` |
| `HalStatusCode::Success` | `HalStatusCode::Succeeded` | `#define Success 0` |
| `ConfigValueType::Bool/Integer/Float/String` | `...::BoolValue/IntegerValue/FloatValue/StringValue` | `typedef int Bool;` (and similar typedefs elsewhere) |

When adding enumerators or field names to Kaldi, keep them long enough not to collide with
`None`, `Always`, `Success`, `Bool`, `True`, `False`, `Status`, `Window` or `Display`.

## Window handles and configuration

`KldNativeWindow.hpp` is the one place that describes a window to a backend, and the
**host** fills it: `Kld::SystemWindowInfo` is a `WindowSystem` tag plus the display, window
and (Wayland-only) EGL-wrapper pointers, so whatever created the window writes down what it
has once and every backend reads the same struct. Kaldi performs no window-system query of
its own and links no windowing library - the struct is the whole contract, and it is a plain
aggregate so the backend C ABI can carry it across `dlopen`.

That is a change from the earlier shape, which took the windowing library's own
window-manager struct and translated it inside Kaldi. It made the translation free, but it
also meant the *library* could only ever see the systems the host's windowing library had
been built with, and that any consumer had to have that library's headers installed to
compile a Kaldi backend at all. Both costs are gone; the host-side translation no longer exists -
whoever creates the window produces the descriptor (`Lib/Sepha/SphWindow.hpp`), and
`Sandbox/AppSystem.cpp` simply calls `nativeWindowInfo()` on it.

`KldConfig.hpp` is the configuration contract: a backend describes the settings it exposes
(`ConfigField` with key, type, range, default, choices, help) and applies them from a
`ConfigReader`. The GL provider lives in `Lib/KaldiGLCommon/GlContextConfig.hpp`, and the
`.ini` persistence (`Euph::Conf::Configuration`) lives in
`Lib/Lotte/Conf/LteBackendConfig.hpp`.



## Current command model

`KaldiOperation.hpp` is the canonical example for the new VM-like API shape. It uses a single `HandleId` namespace for backend-preallocated resources, an `Opcode` enum to identify commands, and small POD payload structs inside `GfxOp`.

`KldHal.hpp` defines the public HAL contract: `HalVersion`, `HalCapabilities`, `HalStatusCode`, and `HalStatus`. Backend-specific probing stays inside backend initialization. Higher layers consume the resulting portable capabilities and status codes instead of depending on backend-specific extension or feature details.

Capability probing lives next to each backend's context layer: `Lib/KaldiGLCommon/GlCapabilities.*` (shared by OpenGL and OpenGL ES), `Lib/KaldiVK/VkCapabilities.*`, and `D3D11Capabilities.*` / `D3D12Capabilities.*` (built under `win32` and the Linux DXVK Native / vkd3d-proton blocks). A probe fills `HalCapabilities` from the queries the API actually offers, gates optional features on the *actual* context/device version and extensions rather than on what was requested, and reports `Kld::halCapabilitiesNone()` when no device exists (a detached backend, or a probe running without a current context). Every field has a portable zero/false default initializer, so a default-constructed `HalCapabilities` is the same safe fallback even when a backend cannot probe a particular limit. `GL::Device`, `GLES::Device`, `Vk::Device`, `D3D11::Device` and `D3D12::Device` run their probe during construction and return the stored snapshot from `capabilities()`.

`KldDispatch.hpp` is the backend-side half of the submission boundary. It provides the `KLD_OPCODE_LIST` X-macro (the single source of truth for opcode names and `Kld::kOpcodeCount`), `Kld::opcodeName()` / `Kld::isKnownOpcode()` diagnostics, and the structure-shifting `KLD_DISPATCH_*` macros that turn one flat command span into a tag dispatch. On GCC and Clang the macros expand to direct threading (computed goto with one dispatch jump per handler); on MSVC and other compilers they expand to an equivalent `switch`, so a backend writes its handlers once. The layer is header-only, contains no backend API calls, and therefore serves every backend - the dispatch table lives entirely inside each backend's own `processCommandQueue` implementation. See @ref KldDispatch.hpp for the usage contract and the handler-termination rules.

Command payloads may reference externally owned data by pointer. As with the existing texture upload commands, callers must keep pointed-to data alive until the backend has processed the command queue. That rule covers upload/readback memory, shader words, vertex descriptors, framebuffer attachment arrays, pipeline binding layouts, swapchain descriptors/image bindings/native surface pointers, render-pass descriptors/attachment arrays, debug strings, optional pipeline names, callbacks, and callback `userData`.

`processCommandQueue()` is implemented for all five backends. `Lib/KaldiGLCommon/GlCommandExecutor.*` is a complete OpenGL 4.3 / OpenGL ES 3.2 executor shared by both backends (resource registries, the `KLD_DISPATCH_*` structure, pipeline variants from SPIR-V, every draw/state/transfer/query handler, the default frame path and explicit swapchain objects as a validated view of the drawable). Its destroy commands delete GL names immediately, which satisfies the retirement contract because the GL driver keeps an object alive until the last referencing command has executed. `Lib/KaldiVK/VkCommandExecutor.*` is a frames-in-flight executor (three slots, fence-driven retirement, a per-slot descriptor ring and staging ring, allocation through VulkanMemoryAllocator) that implements the whole opcode set: device-local static buffers with host-visible ones for per-frame data, 1D/2D/3D/array/cube textures, 2D/multisampled/depth images, samplers, framebuffers with a render pass each, SPIR-V graphics and compute pipelines with one descriptor set per binding kind, every draw/dispatch/copy/query form, debug labels through `VK_EXT_debug_utils`, explicit swapchain objects, and the default swapchain path. Its remaining `UnsupportedBaseline` answers name Vulkan 1.0 limitations precisely (base-instance draws, vertex instance divisors, per-sampler LOD bias, compressed readback, explicit swapchains with a depth attachment; depth/stencil readback is implemented in `VkExecutorTransfer.cpp`). `Lib/KaldiD3D11/D3D11CommandExecutor.*` is an immediate-context executor with cached immutable state objects, SPIR-V -> HLSL -> DXBC compilation, every draw/state/query/transfer handler, explicit swapchain views over the context's real DXGI swap chain, and Direct3D's driver-managed retirement. `Lib/KaldiD3D12/D3D12CommandExecutor.*` is an explicit command-list executor with a four-range root signature, per-frame descriptor/upload rings, tracked barriers, PSO variants, SPIR-V -> HLSL -> DXIL compilation, compute mip generation, pipeline-state-stream mesh/amplification PSOs, per-draw VRS, reserved tiled resources with tile mapping, explicit swapchain views, and fence-checked deferred COM retirement. Both Direct3D executors are compiled and exercised on Linux through DXVK Native / vkd3d-proton; the remaining module-level refusal (D3D11 tile mapping) is listed in its module README.

Readback commands use POD callbacks plus `void* userData`, matching the buffer mapping command style. Backend-provided callback data is valid only for the duration of the callback; callers must copy anything they need after the callback returns. The callback pointer and `userData` must remain valid until the backend has processed the command queue.

Pipeline shader binaries are SPIR-V word arrays. `ShaderBinaryDescriptor` stores the shader stage, a `const uint32_t*` pointer, and a word count; the pointed-to words must outlive command processing. `VertexDescriptor` remains the vertex input contract. `PipelineBindingLayout` can optionally describe sampled texture, sampler, uniform buffer, storage buffer, and storage image slots when a backend needs explicit shader resource layout metadata. There are still no built-in pipelines; engines provide their own shader binaries, vertex input, and binding layout declarations. A graphics pipeline may also carry fixed-function state from creation: `OpCreatePipeline::state` points at a `GraphicsPipelineState` (the `OpSetBlendState`, `OpSetDepthStencilState` and `OpSetRasterizerState` blocks), and a backend applies it as if those three operations had been recorded right before the bind; a null pointer keeps the dynamic state. The field is additive and carries no `HalVersion` tag - a stream that leaves it zero behaves exactly as before.

Compressed texture commands treat payload bytes as opaque backend-facing block-compressed data. The command includes explicit block width, block height, and bytes-per-block metadata so DDS-style mip payloads can be passed through without CPU decompression.

Texture creation from `const Euph::Media::Image::DecodeTarget*` treats frames as mip levels: frame 0 is mip 0, frame 1 is mip 1, and so on. If `generateMipmaps` is true, the backend uses frame 0 and generates the rest.

Frame lifecycle is recorded as ordinary commands: the `oop_detail::beginFrame(dispatcher, framebuffer)` helper pushes `Opcode::BeginFrame` (defaulting to `DefaultFramebuffer`), and `oop_detail::endFrame`/`oop_detail::present` push the matching end/present commands. The device remains the submission boundary through `Device::processCommandQueue(std::span<const GfxOp>)`, which returns `HalStatus`; `CommandDispatcher::submit(Device&)` is the convenience path that hands the current read buffer to a backend. The earlier `ResourceFactory` design and the misspelled `processCommandQeue` wrapper no longer exist in the tree.

## Kaldi HAL 1.0 contract (re-baselined baseline)

Kaldi HAL 1.0 is identified by `KaldiHalVersion1_0` (`{ 1, 0, 0 }`). It is the unified baseline
supported by all five backends (`KaldiGL`, `KaldiGLES`, `KaldiVK`, `KaldiD3D11`, `KaldiD3D12`),
consolidating what were previously incremental 1.0–1.5 tags:

- **Core command vocabulary** (`KaldiOperation.hpp`): buffers, sampled textures, images,
  framebuffers, samplers, graphics and compute pipelines, render state, synchronization,
  transfer/readback, cube maps, texture arrays, multisample resolves, storage resources,
  indirect work, queries, debug labels, and instanced draws.
- **Explicit swapchains and backend-reserved handles**: `DefaultSwapchain` (`0`),
  `SwapchainDescriptor`, `AcquireSwapchainImage`, `PresentSwapchain`, `BackendHandleBase`
  (`0x80000000`), and `HalCapabilities::supportsExplicitSwapchains`.
- **Render-pass metadata**: `RenderPassDescriptor`, `RenderPassColorAttachment`,
  `RenderPassDepthStencilAttachment`, `BeginRenderPass`, and `EndRenderPass`.
- **Clip-space y direction**: `HalCapabilities::clipSpaceYAxis` (`Up` on GL/GLES/D3D11/D3D12,
  `Down` on Vulkan; zero-initialized to `Up`).
- **Tessellation query**: `HalCapabilities::supportsTessellation` for `OpDrawPatches`.
- **Ten-bit output**: `HalCapabilities::presentationFormat`,
  `HalCapabilities::supportsTenBitStorageImage`, and `DeviceConfig::tenBitOutput`
  (Vulkan selects `VK_FORMAT_A2B10G10R10_UNORM_PACK32` when offered; GL/D3D degrade cleanly to 8-bit).
- **Calibrated timestamps, memory telemetry, pacing & resilience**:
  `HalCapabilities::timestampPeriodNs` (`Kld::timestampTicksToNanoseconds()`),
  `Kld::GpuMemoryTelemetry` via `Device::queryMemoryTelemetry()`,
  `HalCapabilities::supportedPresentModes`, `HalStatusCode::DeviceLost`, and
  `Device::lastDiagnosticBreadcrumb()`.

**Versioning policy.** Do not bump the HAL minor version for every new feature while there are
no third-party consumers or whenever all backends receive the new functionality together; bump
minor only when an additive capability splits currently-shipped backends.

Occlusion queries use the common denominator shared by OpenGL 4.x, Direct3D 11, Vulkan, Direct3D 12, and WebGPU: portable callers may depend only on binary zero/nonzero visibility. A readback value of `0` means no samples passed the active per-fragment tests; any nonzero value means at least one sample passed. Backends that naturally produce exact sample counts may return those counts through the existing `uint64_t` query result path, but portable engine code must treat `QueryType::Occlusion` as binary unless a future precise query type or explicit capability says otherwise.

Backend failures are reported through `HalStatus`. Initialization can fail because the baseline is unsupported. Submission can report invalid commands, invalid handles, invalid resource states, allocation failure, swapchain loss, device loss, shader creation failure, pipeline creation failure, or a generic backend error. Optional status messages are backend-owned text; callers copy the message if they need it later.

The default framebuffer is backend-owned and addressed as `DefaultFramebuffer`. `BeginFrame`, `EndFrame`, and `Present` remain the simple default-framebuffer path and report failures through submission status, with `SwapchainLost` covering resize/recreation and zero-area minimized cases.

Destroy commands are logical retirement requests. Backends must delay physical deletion until all previously submitted work that can reference the resource has completed. RAII proxy destruction records the destroy command; it does not imply immediate backend deletion. This is especially important when multiple frames are in flight.

`CommandBuffer` remains the single-threaded recording primitive. Append order is execution order. Parallel recording uses a shared `HandleAllocator`, per-thread command buffers concatenated via `CommandBuffer::append`/`mergeCommandBuffers`, and cross-thread `release()` plus a coordinator-owned `DeferredDestroyQueue`.

## Kaldi HAL 1.1 contract additions

HAL 1.1 (`KaldiHalVersion1_1`, `{ 1, 1, 0 }`) adds two optional capabilities currently
implemented in `KaldiVK`, `KaldiGL`, and `KaldiGLES` ahead of `KaldiD3D11`/`KaldiD3D12`:

- **Tile-local subpass input attachments**: `IMAGE_USAGE_INPUT_ATTACHMENT`,
  `ACCESS_INPUT_ATTACHMENT_READ`, `RenderPassSubpass::inputAttachmentIndices`,
  `Opcode::NextSubpass`, `InputAttachmentBindingLayout`, `KldRenderPassPlan.hpp`, and
  `HalCapabilities::{supportsInputAttachments, maxInputAttachments}`. Vulkan maps these to
  subpass `pInputAttachments`, by-region dependencies, and set-5
  `VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT`; OpenGL/GLES enforce coherence with `glMemoryBarrier`.
- **Time-sliced and async transfer-queue staging uploads**: `StagingUploadBudget`,
  `StagingUploadStats`, `HalCapabilities::supportsAsyncTransferQueue`,
  `KldUploadScheduler.hpp` (`TimeSlicedUploadQueue`), and
  `Device::{setUploadBudget, uploadBudget, flushAsyncUploads, stagingUploadStats}`. Vulkan
  uses a dedicated transfer-only queue when the physical device exposes one.

## Facade model

`KldCommandBuffer.hpp` provides a thin client-side object-oriented facade over the VM command interface. `Kld::CommandBuffer` owns command storage with `std::pmr::vector<GfxOp>`, allocates local monotonic `HandleId` values starting at `1`, and submits spans to `Kld::Device`. Resource proxy classes are move-only RAII wrappers; when an owning wrapper is destroyed, it appends the matching destroy operation to its command buffer.

`Kld::CommandBuffer` is not internally synchronized. Record from one thread at a time, use separate command buffers per worker thread, or provide external synchronization. Making a shared command buffer thread-safe requires protecting both ID allocation and command storage, not just making the ID counter atomic.

## TODOs and known gaps

- [ ] Shader-side atomics exist, but only 32-bit ones and no group-wide ballot or prefix operation. `InterlockedAdd` already compiles to SPIR-V and runs (`Lib/Lotte/Shaders/grass_compact.comp.hlsl`, `exposure_histogram.comp.hlsl`) over storage buffers and images; GLES 3.2 stops at 32-bit image atomics, and the portable subset has no `WaveActiveBallot`-style intrinsic (the grass compaction writes its prefix scan by hand in groupshared memory). Anything that needs an index and a count in one word has to pack them.
- [ ] **[Deferred]** Extend the shader/PSO disk-cache seam beyond Vulkan `VkPipelineCache` (`VkPipelineCache.hpp`) to DXBC/DXIL bytecode and `ID3D12PipelineLibrary` PSOs on Direct3D 11/12 pending native Windows validation (\ref doc_sdk_roadmap §6, §8).
- [ ] **[Deferred]** DXGI DRED / `GetDeviceRemovedReason` and native Windows SDK validation of `KaldiD3D11` and `KaldiD3D12` (\ref doc_sdk_roadmap §6, §8); CPU debug-label/opcode breadcrumbs (`Device::lastDiagnosticBreadcrumb()`) and HAL 1.1 time-sliced staging uploads (`KldUploadScheduler.hpp`) are implemented.

## Capability reporting, and what is deliberately not here

`Kld::HalCapabilities` (`KldHal.hpp`) is **backend-agnostic**: limits, the headline booleans, the
clip-space convention and the HAL version. `HalCapabilities::supportsTessellation` answers whether patch-list draws have hull and domain stages on the device without trying the draw first. Nothing in this module numbers a feature level, because
no API except Direct3D has them - a Vulkan or OpenGL device would have to invent a mapping, and an
invented number is worse than no number.

Feature levels therefore live where the vocabulary does:

| Module | Owns |
|---|---|
| `Lib/KaldiD3DCommon/D3DFeatureLevel.hpp` | `D3D_FEATURE_LEVEL` classes, per-feature answers, and which of them the HAL can express at all. Shared by both Direct3D backends. |
| `Lib/KaldiD3D11/D3D11Capabilities.hpp` | `probeCapabilities()` for the portable snapshot, `probeFeatureReport()` for the Direct3D one. |
| `Lib/KaldiD3D12/D3D12Capabilities.hpp` | The same pair for Direct3D 12. |
| `Lib/KaldiGLCommon/GlCapabilities.hpp` | `GL::probeCapabilities()`, which fills the portable snapshot from a current GL or GLES context (limits, MSAA, compute/indirect/query support by version, debug labels by extension). |
| `Lib/KaldiVK/VkCapabilities.hpp` | `Vk::probeCapabilities()`, the same from a Vulkan physical device. |

A caller reads the portable snapshot through `Kld::Device::capabilities()` whatever backend it is
on; a caller that *knows* it is driving Direct3D includes the D3D header and gets the richer,
D3D-specific answer. Keeping the second out of the first is the point.
