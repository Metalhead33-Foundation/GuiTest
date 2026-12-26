\page mod_kaldid3d11 KaldiD3D11

# KaldiD3D11

![Mascot](KaldiD3D11.jpg)

Direct3D 11 backend for the Kaldi graphics HAL (see [Kaldi](../Kaldi/README.md)).

**Status: device ownership and command executor complete; validated on Linux through
DXVK Native.** `D3D11::Device` owns a `D3D11::Context` (the `ID3D11Device`, its
immediate context and the swap chain), probes real capabilities through
`D3D11::probeCapabilities()`, and submits commands to `D3D11::CommandExecutor`.
On non-Windows hosts without the DXVK Native build outputs the windowed constructor throws
and the device stays detached (`hasContext() == false`, no capabilities); the C ABI reports
the reason through `kld_get_last_error_message()`.

The Direct3D translation units (`D3D11Context.cpp`, `D3D11Capabilities.cpp`,
`D3D11Util.cpp`, `D3D11CommandExecutor.cpp`, `D3D11ExecutorResources.cpp`,
`D3D11ExecutorPipelines.cpp`) are compiled by the `win32` block of the `.pro` and, when the
meson-built DXVK Native install exists under `build/`, by its `linux` block too: the same units
compile against the DXVK Native headers and `libdxvk_d3d11` with
`Lib/KaldiD3DCommon/NativeWin32Shim.hpp` force-included and `MH_KALDI_D3D_NATIVE`/`DXVK_WSI_XCB`
defined, so the ordinary build compile-checks and links the whole backend. The windowed
constructor then turns an XCB window descriptor into the `dxvk_xcb_window` the context takes.
The execution probe of [`docs/graphics/DIRECT3D_NATIVE.md`](../../docs/graphics/DIRECT3D_NATIVE.md)
covers context/swapchain creation, capabilities, render-pass clear/load/dont-care readback,
explicit swapchain acquire/resize/present/destroy and the default frame path.

Requires [SPIRV-Cross](https://github.com/khronosgroup/spirv-cross) to be built with `cmake .. -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DSPIRV_CROSS_SHARED=ON`.
Otherwise, the compiler will complain about linking static SPIRV-Cross
libraries (`libspirv-cross-core.a`) into a shared library (`.so`) or a
Position-Independent Executable (PIE), when the static libraries were
compiled without Position-Independent Code (`-fPIC`)

## Build

| Item | Value |
|---|---|
| qmake target | `KaldiD3D11` (`TEMPLATE = lib`, shared, C++20, no Qt) |
| Export macro | `MH_KALDI_IMPL_EXPORT` while building, `MH_KALDI_IMPL_API` for consumers |
| Files | `KaldiD3D11Device.*`, `KldImplLib.h`, `D3D11Context.*`, `D3D11Util.*`, `D3D11Capabilities.*`, `D3D11CommandExecutor.*`, `D3D11ExecutorResources.cpp`, `D3D11ExecutorPipelines.cpp` (win32; also the Linux DXVK Native build), plus the shared sources from `KaldiD3DCommon` |
| Depends on | Kaldi headers via `include(../Kaldi/Kaldi.pri)`; links `spirv-cross-core` and `spirv-cross-hlsl` for SPIR-V to HLSL cross-compilation (a backend concern, not a Kaldi or Euphemy dependency) |
| Platform | Windows (Direct3D 11); the portable `.so` stub target is still generated on other hosts |

## What exists today

| File | State |
|---|---|
| `KldImplLib.h` | Declares the backend C ABI: `kld_create_rendering_device`, `kld_destroy_rendering_device`, `kld_get_renderer_name`, `kld_get_version`, `kld_get_last_error_message` |
| `KaldiD3D11Device.hpp` / `.cpp` | `D3D11::Device : Kld::Device`; owns a `D3D11::Context` **and** a `D3D11::CommandExecutor` (both Windows only, forward-declared in the header), probes `capabilities()` from the owned device (reporting re-baselined `KaldiHalVersion1_0`), runs the queue through the executor, and implements the C ABI (renderer name `"Direct3D11 Renderer"`, version `"0.0.1"`, thread-local creation/command error message) |
| `D3D11CommandExecutor.hpp` / `.cpp` | The executor core: handle registries, the `KLD_DISPATCH_*` opcode table, the cached blend/depth-stencil/rasterizer state objects, frames, clears, swapchain views, fences, query pools and the transfer/readback handlers |
| `D3D11ExecutorResources.cpp` | Buffers, 1D/2D/3D/array/cube textures, compressed and decode-target uploads, blits and mip generation, samplers, images (RTV/DSV/UAV), framebuffers |
| `D3D11ExecutorPipelines.cpp` | SPIR-V → HLSL → DXBC per stage, input layouts, resource bindings (SRVs, samplers, constant buffers incl. 11.1 offsetting, UAVs), every draw form, patch draws, compute dispatch |
| `D3D11Context.hpp` / `.cpp` | `D3D11::Context`: `D3D11CreateDeviceAndSwapChain`, the RTV/DSV pair, `present()` and `resize()`; **Windows only, validated through DXVK Native on Linux** |
| `D3D11Util.hpp` / `D3D11Util.cpp` | `Kld::VertexDescriptor` -> owning `D3D11_INPUT_ELEMENT_DESC` layout, `Kld::BufferMapAccess` -> `D3D11_MAP`, `DecodeTarget` -> `D3D11_SUBRESOURCE_DATA`; **Windows only** |
| `D3D11Capabilities.hpp` / `.cpp` | `D3D11::probeCapabilities(ID3D11Device*)`: `D3D11_REQ_*` extents, MSAA sample-count query, feature-level 11_0 gates for compute/indirect/UAV, BC1/BC3 format support, `supportedPresentModes`, re-baselined `KaldiHalVersion1_0`; `D3D11::probeFeatureReport(ID3D11Device*)` answers the per-feature `D3D::FeatureStatus` table, with executed rows reporting `Supported` and unhandled rows `BackendPending`; **Windows only, validated through DXVK Native on Linux** |
| `../KaldiD3DCommon/D3DUtil.*` | Euphemy `Format` and `Kld::PrimitiveType` -> `DXGI_FORMAT`, depth/compression queries, alignment helpers; Windows only |
| `../KaldiD3DCommon/D3DSPirvShader.*` | SPIR-V (`Kld::ShaderBinaryDescriptor`) -> HLSL source (Shader Model 5.0 default); portable, no D3D headers needed |
| `../KaldiD3DCommon/D3DShaderCompiler.*`, `D3DShaderCompilerDxc.hpp` | Runtime HLSL → DXBC/DXIL compiler bridge (`d3dcompiler_47`/`dxcompiler`) |
| `../KaldiD3DCommon/D3DFeatureLevel.hpp`, `NativeWin32Shim.hpp` | Direct3D feature-level table/reduction and the Linux DXVK Native Win32 shim |

## Header provenance and validity

Headers come from [`extern/directx-headers`](../../extern/directx-headers)
(<https://github.com/misyltoad/mingw-directx-headers>), the flat permissively licensed set of
mingw-w64 Direct3D headers that ships its own licence file. That is what `<d3d11.h>`,
`<d3d11_1.h>` and `<dxgi1_2.h>` resolve to here. The "Header provenance" section of
[KaldiD3DCommon](../KaldiD3DCommon/README.md) records why one set replaced the previous pair, and
why a real Windows toolchain is still the authority for the COM declarations.

## TODO

- [x] Add `D3D11::probeCapabilities(ID3D11Device*)` reporting `KaldiHalVersion1_0` with probed limits.
- [x] Give the device ownership of a `D3D11::Context` and wire the probe into `Device::capabilities()`; the C ABI now creates and destroys real devices.
- [x] Implement `CommandExecutor` (handle registries, create/bind/draw translation, SPIR-V -> HLSL) and wire it into `Device::processCommandQueue()`.
- [x] Prove the executor on a Linux host: `docs/graphics/DIRECT3D_NATIVE.md` §7 runs it under DXVK Native and reads a cleared texel back through its own framebuffer path.
- [x] Stream-out capture: `OpCreatePipeline::streamOutputVaryings` (a `StreamOutputVarying` array, one component range per semantic) becomes a `CreateGeometryShaderWithStreamOutput` over the pipeline's own geometry stage - or over a pass-through one when it has none - and `OpBeginStreamOutput` calls `SOSetTargets` plus the primitives-written query. The stride is the declared one, or the sum of the captured widths when the caller leaves it zero.
- [x] Array textures with `IMAGE_USAGE_STORAGE` (`OpCreateTexture2DArray::usage`, `TEXTURE2DARRAY` SRV) and layered/per-slice storage binding (`OpBindStorageImage::layered`, cached per-layer UAVs in `arrayUav`); syntax-checked on Linux against DXVK Native headers (`docs/graphics/DIRECT3D_NATIVE.md` §9).
- [x] 3D textures with `IMAGE_USAGE_STORAGE` (`OpCreateTexture3D::usage`, `D3D11_BIND_UNORDERED_ACCESS`, `D3D11_UAV_DIMENSION_TEXTURE3D` and per-mip 3D UAVs); syntax-checked on Linux against DXVK Native headers.
- [ ] Tile mapping (`OpBindTile`): needs `GetResourceTiling` + `ID3D11DeviceContext2::UpdateTiles`; the resource creation path already refuses `tiled` with a named reason.
- [x] Create the `ID3D11Device`/`ID3D11DeviceContext` and an `IDXGISwapChain` from the `Kld::SystemWindowInfo` HWND.
- [x] Feed `D3D::spirvToHlsl()` output through `D3DCompile` (or `dxc`) and create the shader objects.
- [x] Implement descriptors, render targets, the default framebuffer/swapchain path and explicit swapchains.
- [x] Deferred resource retirement: Direct3D 11's runtime holds resources referenced by submitted commands until the GPU finishes; the executor additionally clears its own binding trackers on destroy. D3D12 uses an explicit fence-checked retirement queue.
- [x] Return real status/error strings instead of `nullptr`.
- [ ] Get the backend to compile against a real Windows SDK on a Windows host.
- [x] Smoke-test the executor under DXVK Native: offscreen clear/readback, render-pass load/dont-care, explicit swapchain acquire/resize/present/destroy and the default frame path.
