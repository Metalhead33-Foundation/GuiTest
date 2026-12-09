\page mod_kaldid3d12 KaldiD3D12

# KaldiD3D12

![Mascot](KaldiD3D12.jpg)

Direct3D 12 backend for the Kaldi graphics HAL (see [Kaldi](../Kaldi/README.md)).

**Status: device ownership complete, no executor.** The C ABI is exported and the
shared translation helpers compile. `D3D12::Device` now owns a `D3D12::Context`
(the `ID3D12Device`, its queue, swap chain, heaps and allocators) and probes real
capabilities from it through `D3D12::probeCapabilities()`. On non-Windows hosts
the context cannot exist, so the windowed constructor throws and the device stays
detached (`hasContext() == false`, no capabilities); the C ABI reports the reason
through `kld_get_last_error_message()`.

`processCommandQueue()` remains a **documented stub** that returns
`HalStatusCode::UnsupportedBaseline`, because no command executor exists yet. D3D12
needs a command-list recorder, descriptor-heap allocator and fence-driven
retirement queue before a single portable command can be executed correctly; the
intended structure is spelled out in `KaldiD3D12Device.cpp`. The Direct3D
translation units are gated behind `win32` in the `.pro`, and there is no Windows
host to validate them.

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
| Files | `KaldiD3D12Device.*`, `KldImplLib.h`, `D3D12Util.*`, `D3D12Capabilities.*` (win32 only), plus the shared sources from `KaldiD3DCommon` |
| Depends on | Kaldi headers via `include(../Kaldi.pri)`; links `spirv-cross-core` and `spirv-cross-hlsl` for SPIR-V to HLSL cross-compilation (a backend concern, not a Kaldi or Euphemy dependency). The previous `-lspirv-cross-glsl` link was wrong: this backend emits HLSL. |
| Platform | Windows (Direct3D 12); the portable `.so` stub target is still generated on other hosts |

## What exists today

| File | State |
|---|---|
| `KldImplLib.h` | Declares the backend C ABI: `kld_create_rendering_device`, `kld_destroy_rendering_device`, `kld_get_renderer_name`, `kld_get_version`, `kld_get_last_error_message` |
| `KaldiD3D12Device.hpp` / `.cpp` | `D3D12::Device : Kld::Device`; owns a `D3D12::Context` (Windows only, forward-declared in the header), probes `capabilities()` from the owned device, reports `UnsupportedBaseline` from `processCommandQueue()` until an executor exists, and implements the C ABI with a thread-local error message |
| `KaldiD3D12Device.cpp` | Stub exports: create returns `nullptr`, destroy is a no-op, renderer name is `"Direct3D12 Renderer"`, version is `"0.0.1"`, last error is `nullptr` |
| `D3D12Context.hpp` / `.cpp` | `D3D12::Context`: factory, adapter pick, device, direct queue, flip-model swap chain, RTV heap, fence-based `waitForGpu()`, `present()` and `resize()`; **Windows only, unverifiable here** |
| `D3D12Util.hpp` / `D3D12Util.cpp` | `Kld::VertexDescriptor` -> owning `D3D12_INPUT_ELEMENT_DESC` layout, `DecodeTarget` -> `D3D12_SUBRESOURCE_DATA`; **Windows only** |
| `D3D12Capabilities.hpp` / `.cpp` | `D3D12::probeCapabilities(ID3D12Device*)`: `D3D12_REQ_*` extents, MSAA quality levels, the always-available FL 11_0 feature set, BC1/BC3 `CheckFeatureSupport`; `D3D12::probeFeatureReport(ID3D12Device*)` answers the per-feature `D3D::FeatureStatus` table, where every expressible row reads `BackendPending` until an executor exists; **Windows only, unverifiable here** |
| `../KaldiD3DCommon/D3DUtil.*` | Euphemy `Format` and `Kld::PrimitiveType` -> `DXGI_FORMAT`, depth/compression queries, 256-byte alignment and mip-count helpers; Windows only |
| `../KaldiD3DCommon/D3DSPirvShader.*` | SPIR-V (`Kld::ShaderBinaryDescriptor`) -> HLSL source (Shader Model 5.1 default, `D3D::direct3D12Options()`); portable |

Headers come from [`extern/directx-headers`](../extern/directx-headers)
(<https://github.com/misyltoad/mingw-directx-headers>), the same flat, permissively licensed
set the D3D11 backend uses: `<d3d12.h>` and `<dxgi1_4.h>` resolve to it, while the
`<directx/d3d12.h>` spelling kept in the sources covers a Windows SDK or
microsoft/DirectX-Headers layout.

## TODO

- [x] Add `D3D12::probeCapabilities(ID3D12Device*)` reporting `KaldiHalVersion1_0` with probed limits.
- [ ] Implement `CommandExecutor`, in this order - the Direct3D 11 executor (`D3D11CommandExecutor.*`)
      is the model, and the parts that carry over unchanged are the handle registries, the
      `KLD_DISPATCH_*` table and the `Kld::Opcode` semantics:
      1. **Root signature + descriptor heaps.** Kaldi numbers each binding kind independently
         (texture unit 0, sampler unit 0, uniform block 0, ...), which maps onto four descriptor
         ranges (SRV, sampler, CBV, UAV) in one root signature plus a shader-visible heap per
         frame slot - the same table `VkExecutorPipelines.cpp` documents for Vulkan's sets.
      2. **Per-frame objects**: command allocator, command list, fence and upload ring, with
         `D3D12::Context`'s existing fence used for retirement.
      3. **Resources**: committed resources through `createCommittedResource`, upload buffers for
         the initial data, and view creation into the frame's heap ranges.
      4. **Barriers**: the HAL's coarse `Kld::ResourceState` maps onto
         `D3D12_RESOURCE_STATES`, so `OpTransitionResource`/`OpBufferBarrier`/`OpImageBarrier`
         become `ResourceBarrier` batches - the one place D3D12 is *more* work than D3D11.
      5. **PSOs** from SPIR-V -> HLSL (`direct3D12Options()`, Shader Model 5.1) -> DXIL through
         `D3D::compileHlsl()` with `preferDxil = true`; D3D12 accepts DXBC too, so a host with
         only `d3dcompiler` still works.
      6. **Commands**: the same draw/dispatch/patch/stream-out set as the D3D11 executor.
- [ ] Runtime validation: the swap-chain path crashes inside the vkd3d-proton/DXVK private DXGI
      handoff (`docs/graphics/DIRECT3D_NATIVE.md` §4), so the probe needs an offscreen context
      (a `ContextConfig::offscreen` flag that skips `CreateSwapChainForHwnd`) before the executor
      can be exercised on a Linux host. That is a small, self-contained change to `D3D12Context`,
      and it is the cheapest way to make this backend testable.
- [x] Give the device ownership of a `D3D12::Context` and wire the probe into `Device::capabilities()`; the C ABI now creates and destroys real devices.
- [ ] Implement the `CommandExecutor` (command-list recorder, descriptor heaps, root signatures, fence-driven retirement) and replace the `UnsupportedBaseline` stub in `Device::processCommandQueue()`.
- [ ] Create the factory/device/command queue/swapchain and the descriptor heaps needed by the Kaldi resource model.
- [ ] Translate the Kaldi render-pass and binding-layout descriptors into D3D12 root signatures and pipeline state objects.
- [ ] Feed `D3D::spirvToHlsl()` output through `dxc` to DXIL (or `D3DCompile` to DXBC) and create the shader objects.
- [ ] Implement fences, resource states/barriers and deferred resource retirement.
- [ ] Return real status/error strings instead of `nullptr`.
- [ ] Get the backend to compile against a real Windows toolchain.
- [ ] Add a smoke test that creates a device, uploads a texture and presents a cleared frame.
