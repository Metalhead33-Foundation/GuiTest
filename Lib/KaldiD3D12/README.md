\page mod_kaldid3d12 KaldiD3D12

# KaldiD3D12

![Mascot](KaldiD3D12.jpg)

Direct3D 12 backend for the Kaldi graphics HAL (see \ref mod_kaldi).

**Status: implemented (HAL 1.0).** `D3D12::Device` owns a `D3D12::Context` (the
`ID3D12Device`, its queue, swap chain, heaps and allocators), probes real capabilities through
`D3D12::probeCapabilities()` / `probeFeatureReport()`, and submits commands to
`D3D12::CommandExecutor`; validated headless on Linux through vkd3d-proton. On non-Windows
hosts without the vkd3d-proton build outputs the windowed constructor throws and the device
stays detached (`hasContext() == false`, no capabilities); the C ABI reports the reason
through `kld_get_last_error_message()`.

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

## Build and consumption

| Item | Value |
|---|---|
| qmake target | `KaldiD3D12` (`TEMPLATE = lib`, shared, C++20, no Qt) |
| Export macro | `MH_KALDI_IMPL_EXPORT` while building, `MH_KALDI_IMPL_API` for consumers |
| Files | `KaldiD3D12Device.*`, `KldImplLib.h`, `D3D12Context.*`, `D3D12Util.*`, `D3D12Capabilities.*`, `D3D12CommandExecutor.*`, `D3D12ExecutorResources.cpp`, `D3D12ExecutorPipelines.cpp`, `D3D12AbiShim.hpp`, `D3D12Modern.hpp` (win32; also the Linux vkd3d-proton build), plus the shared sources from `KaldiD3DCommon` |
| Depends on | Kaldi headers via `include(../Kaldi/Kaldi.pri)`; links `spirv-cross-core` and `spirv-cross-hlsl` for SPIR-V to HLSL cross-compilation (a backend concern, not a Kaldi or Euphemy dependency). The previous `-lspirv-cross-glsl` link was wrong: this backend emits HLSL. |
| Platform | Windows (Direct3D 12); the portable `.so` stub target is still generated on other hosts |

## Implemented

| File | State |
|---|---|
| `KldImplLib.h` | Declares the backend C ABI: `kld_create_rendering_device`, `kld_destroy_rendering_device`, `kld_get_renderer_name`, `kld_get_version`, `kld_get_last_error_message` |
| `KaldiD3D12Device.hpp` / `.cpp` | `D3D12::Device : Kld::Device`; owns a `D3D12::Context` and `CommandExecutor` (Windows only, forward-declared in the header), probes `capabilities()` from the owned device (reporting re-baselined `KaldiHalVersion1_0`), runs the queue through the executor and releases it before the context, and implements the C ABI (renderer name `"Direct3D12 Renderer"`, version `"0.0.1"`, thread-local creation/command error message) |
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
| `../KaldiD3DCommon/D3DShaderCompiler.*` | Runtime HLSL -> DXBC/DXIL compiler bridge (`d3dcompiler_47`/`dxcompiler`) |
| `../KaldiD3DCommon/D3DShaderCompilerDxc.hpp` | Minimal three-vtable `IDxcCompiler3` prefix used by `D3DShaderCompiler` without requiring `dxcapi.h` |
| `../KaldiD3DCommon/D3DFeatureLevel.hpp` | Direct3D feature levels, per-feature expressibility table and `FeatureStatus` reduction |
| `../KaldiD3DCommon/NativeWin32Shim.hpp` | Minimal Win32 shim force-included on Linux native vkd3d-proton builds |

Headers come from [`extern/directx-headers`](../../extern/directx-headers)
(<https://github.com/misyltoad/mingw-directx-headers>), the same flat, permissively licensed
set the D3D11 backend uses (\ref mod_kaldid3dcommon): `<d3d12.h>` and `<dxgi1_4.h>` resolve
to it, while the `<directx/d3d12.h>` spelling kept in the sources covers a Windows SDK or
microsoft/DirectX-Headers layout. `D3D12Modern.hpp` supplies the post-header API surface the
vendored snapshot lacks, so the same sources compile against both header sets and a Windows
SDK's native declarations remain available.

## TODOs and known gaps

- [ ] **[Deferred]** Compile against a real Windows toolchain and validate on real hardware -
      the ABI shim exists because a Linux harness speaks Wine's convention, not the SDK's.
- [ ] Windowed DXGI swap-chain presentation under vkd3d-proton (the Linux native build always
      creates an offscreen context because the swap-chain handoff still crashes there).
