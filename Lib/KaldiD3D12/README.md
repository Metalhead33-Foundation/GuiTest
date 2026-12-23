\page mod_kaldid3d12 KaldiD3D12

# KaldiD3D12

![Mascot](KaldiD3D12.jpg)

Direct3D 12 backend for the Kaldi graphics HAL (see [Kaldi](../Kaldi/README.md)).

**Status: device ownership and command executor complete; validated headless on Linux
through vkd3d-proton.** `D3D12::Device` owns a `D3D12::Context` (the `ID3D12Device`, its
queue, swap chain, heaps and allocators), probes real capabilities through
`D3D12::probeCapabilities()` / `probeFeatureReport()`, and submits commands to
`D3D12::CommandExecutor`. On non-Windows hosts without the vkd3d-proton build outputs the
windowed constructor throws and the device stays detached (`hasContext() == false`, no
capabilities); the C ABI reports the reason through `kld_get_last_error_message()`.

The Direct3D translation units are compiled by the `win32` block of the `.pro` and, when the
meson-built vkd3d-proton install exists under `build/`, by its `linux` block too: the same units
compile against `extern/directx-headers`, the DXVK Native headers and the Wine ABI shim
(`KALDI_D3D12_WINE_ABI`), with `Lib/KaldiD3DCommon/NativeWin32Shim.hpp` force-included and
`MH_KALDI_D3D_NATIVE` defined, so the ordinary build compile-checks and links the whole backend.
The native build always creates an offscreen context: the DXGI swap-chain handoff still crashes
under vkd3d-proton, so the window descriptor is accepted and ignored. The headless probe of
[`docs/graphics/DIRECT3D_NATIVE.md`](../../docs/graphics/DIRECT3D_NATIVE.md) covers
context/device creation, capability/feature probes, offscreen
render-pass clear/load/dont-care readback, explicit swapchain acquire/resize/present/destroy
and RAII cleanup. Destroy commands retire COM objects after the frame fences that may still
reference them. The extended headless probe also runs a mesh-shader pipeline, samples a
compute-generated mip, exercises per-draw variable-rate shading and maps a reserved tiled
texture through `UpdateTileMappings`/`CopyTiles`.

Requires [SPIRV-Cross](https://github.com/khronosgroup/spirv-cross) to be built with `cmake .. -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DSPIRV_CROSS_SHARED=ON`.
Otherwise, the compiler will complain about linking static SPIRV-Cross
libraries (`libspirv-cross-core.a`) into a shared library (`.so`) or a
Position-Independent Executable (PIE), when the static libraries were
compiled without Position-Independent Code (`-fPIC`)

## Build

| Item | Value |
|---|---|
| qmake target | `KaldiD3D12` (`TEMPLATE = lib`, shared, C++20, no Qt) |
| Export macro | `MH_KALDI_IMPL_EXPORT` while building, `MH_KALDI_IMPL_API` for consumers |
| Files | `KaldiD3D12Device.*`, `KldImplLib.h`, `D3D12Util.*`, `D3D12Capabilities.*` (win32; also the Linux vkd3d-proton build), plus the shared sources from `KaldiD3DCommon` |
| Depends on | Kaldi headers via `include(../Kaldi.pri)`; links `spirv-cross-core` and `spirv-cross-hlsl` for SPIR-V to HLSL cross-compilation (a backend concern, not a Kaldi or Euphemy dependency). The previous `-lspirv-cross-glsl` link was wrong: this backend emits HLSL. |
| Platform | Windows (Direct3D 12); the portable `.so` stub target is still generated on other hosts |

## What exists today

| File | State |
|---|---|
| `KldImplLib.h` | Declares the backend C ABI: `kld_create_rendering_device`, `kld_destroy_rendering_device`, `kld_get_renderer_name`, `kld_get_version`, `kld_get_last_error_message` |
| `KaldiD3D12Device.hpp` / `.cpp` | `D3D12::Device : Kld::Device`; owns a `D3D12::Context` and `CommandExecutor` (Windows only, forward-declared in the header), probes `capabilities()` from the owned device, runs the queue through the executor and releases it before the context, and implements the C ABI with a thread-local error message |
| `KaldiD3D12Device.cpp` | C ABI: create builds a real device/context/executor, destroy releases it, renderer name is `"Direct3D12 Renderer"`, version is `"0.0.1"`, last error is the thread-local creation/command failure |
| `D3D12Context.hpp` / `.cpp` | `D3D12::Context`: factory, adapter pick, device, direct queue, flip-model swap chain, RTV heap, fence-based `waitForGpu()`, `present()` and `resize()`; **Windows only, validated headless through vkd3d-proton** |
| `D3D12Util.hpp` / `D3D12Util.cpp` | `Kld::VertexDescriptor` -> owning `D3D12_INPUT_ELEMENT_DESC` layout, `DecodeTarget` -> `D3D12_SUBRESOURCE_DATA`; **Windows only** |
| `D3D12CommandExecutor.hpp` / `.cpp` | The executor core: handle registries, the `KLD_DISPATCH_*` opcode table, the four-range root signature, per-frame descriptor heaps and upload ring, tracked resource states, frames, clears, swapchain views, fences, query pools and the transfer/readback handlers |
| `D3D12ExecutorResources.cpp` | Buffers, 1D/2D/3D/array/cube textures, compressed and decode-target uploads through the upload ring, compute-based mip generation, reserved tiled textures with per-tile heaps + `UpdateTileMappings`/`CopyTiles`, samplers, images (RTV/DSV/UAV flags), framebuffers (persistent RTV/DSV heaps) |
| `D3D12ExecutorPipelines.cpp` | PSO cache keyed by attachment formats and state, SPIR-V → HLSL → DXIL through DXC per stage, pipeline-state-stream mesh/amplification PSOs, per-draw VRS, descriptor writes into the per-slot rings, every draw form, patch draws, `DispatchMesh` and compute dispatch |
| `D3D12AbiShim.hpp` | The three methods whose ABI differs between the Windows SDK (return by value) and Wine/vkd3d-proton (out-parameter); `KALDI_D3D12_WINE_ABI` selects the Wine convention for a Linux harness |
| `D3D12Modern.hpp` | Modern declarations the vendored header set predates (pipeline-state streams, `OPTIONS6`/`OPTIONS7`, shading rates, the heap parameter of `UpdateTileMappings`) plus vtable-slot wrappers; uses distinct names so a Windows SDK can provide the native declarations alongside it |
| `D3D12Capabilities.hpp` / `.cpp` | `D3D12::probeCapabilities(ID3D12Device*)`: `D3D12_REQ_*` extents, MSAA quality levels, the always-available FL 11_0 feature set, BC1/BC3 `CheckFeatureSupport`; `D3D12::probeFeatureReport(ID3D12Device*)` answers the per-feature `D3D::FeatureStatus` table, with executed rows reporting `Supported` and unhandled rows `BackendPending`; **Windows only, validated headless through vkd3d-proton** |
| `../KaldiD3DCommon/D3DUtil.*` | Euphemy `Format` and `Kld::PrimitiveType` -> `DXGI_FORMAT`, depth/compression queries, 256-byte alignment and mip-count helpers; Windows only |
| `../KaldiD3DCommon/D3DSPirvShader.*` | SPIR-V (`Kld::ShaderBinaryDescriptor`) -> HLSL source (Shader Model 5.1 default, `D3D::direct3D12Options()`); portable |

Headers come from [`extern/directx-headers`](../../extern/directx-headers)
(<https://github.com/misyltoad/mingw-directx-headers>), the same flat, permissively licensed
set the D3D11 backend uses: `<d3d12.h>` and `<dxgi1_4.h>` resolve to it, while the
`<directx/d3d12.h>` spelling kept in the sources covers a Windows SDK or
microsoft/DirectX-Headers layout. `D3D12Modern.hpp` supplies the post-header API surface the
vendored snapshot lacks, so the same sources compile against both header sets and a Windows
SDK's native declarations remain available.

## TODO

Done:

- [x] `D3D12::probeCapabilities(ID3D12Device*)` and `probeFeatureReport(ID3D12Device*)`.
- [x] Device/queue ownership in `Device`, and a real `processCommandQueue()` through the executor.
- [x] `CommandExecutor`: four-range root signature, per-frame descriptor rings, PSO cache keyed by
      attachment formats + state, tracked barrier states, resources, bindings, every draw form,
      compute dispatch, queries, fences and transfers.
- [x] `ContextConfig::offscreen`, so the backend can be exercised without the DXGI swap-chain
      handoff that crashes under vkd3d-proton.
- [x] Proved headless: `docs/graphics/DIRECT3D_NATIVE.md` §7 clears an offscreen target, reads the
      texel back, builds a PSO from SPIR-V through DXC and draws a triangle over it, then runs a
      compute dispatch.
- [x] Deferred COM retirement: destroy/resize commands queue their old resources until all frame
      fences that may reference them have completed; full teardown waits for the queue first.
- [x] Validated the explicit swapchain contract and render-pass clear/load/dont-care readback on the
      offscreen context under vkd3d-proton; fixed the `probeFeatureReport()` declaration, the
      `probeCapabilities()` feature-level variable, and the `Device` executor teardown order.
- [x] 3D textures with `IMAGE_USAGE_STORAGE` (`OpCreateTexture3D::usage`, `textureDesc(..., storage)`, `D3D12_UAV_DIMENSION_TEXTURE3D` descriptors with mip/`WSize`); syntax-checked on Linux against `extern/directx-headers`.
- [x] Array textures with `IMAGE_USAGE_STORAGE` (`textureDesc(..., storage)`, `TEXTURE2D_ARRAY` UAV/SRV
      descriptions) and layered/per-slice storage binding (`OpBindStorageImage::layered`); syntax-checked
      on Linux against `extern/directx-headers` (`docs/graphics/DIRECT3D_NATIVE.md` §9).

Open, each refused with its reason at run time until it lands:

- [x] Stream-out capture: the PSO carries `D3D12_STREAM_OUTPUT_DESC` built from
      `OpCreatePipeline::streamOutputVaryings` (one component range per semantic) and
      `streamOutputStride`, and the two commands call `SOSetTargets` around the session.
- [x] Rasterizer-ordered views: accepted when `D3D12_FEATURE_D3D12_OPTIONS::ROVsSupported`; the
      ordering itself is shader-declared, exactly as in the Vulkan backend.
- [x] Mip generation (`OpGenerateTextureMipmaps`): a cached internal compute PSO downsamples
      each level through two typed UAV views of the texture, under `UNORDERED_ACCESS` state.
- [x] Indirect draws/dispatch (`ExecuteIndirect` with a per-call command signature).
- [x] Mesh shaders (PSO stages `MS`/`AS` through a pipeline-state stream plus
      `ID3D12GraphicsCommandList6::DispatchMesh`), per-draw VRS (`RSSetShadingRate`) and tiled
      resources, each gated on its probed feature tier (`OPTIONS7::MeshShaderTier`,
      `OPTIONS6::VariableShadingRateTier`, `OPTIONS::TiledResourcesTier`).
- [x] Tiled (`OpBindTile`) resources: reserved resources, `GetResourceTiling`,
      per-tile heaps with `UpdateTileMappings`, and `CopyTiles` from the source buffer.
- [ ] Get the backend to compile against a real Windows toolchain and run on real hardware - the
      ABI shim exists precisely because a Linux harness speaks Wine's convention, not the SDK's.
