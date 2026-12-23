# Direct3D on Linux {#doc_direct3d_native}

*Running our own D3D11 and D3D12 backends on Linux, through DXVK Native and vkd3d-proton*

Status: measurement (revision 4 — 2026-12-18). Revision 2 adds §6: the Direct3D 11 **command
executor** runs under DXVK Native and reads its own framebuffer back. Revision 3 adds §7: the
Direct3D 12 executor runs headless under vkd3d-proton through a PSO built from SPIR-V → HLSL →
DXIL, and both executors now implement transform feedback, because the HAL grew the varying list
that `CreateGeometryShaderWithStreamOutput` and `D3D12_STREAM_OUTPUT_DESC` need. Revision 4
re-runs both probes with the swapchain and render-pass contract checks: D3D11 acquires, resizes
and presents the real DXGI swapchain, D3D12 exercises the offscreen clear/load/dont-care path and
explicit swapchain lifecycle, the D3D12 capability-probe compile error and executor-teardown leak
were fixed, and D3D12 destroy commands now retire COM objects behind their frame fences. Both
results are reproducible with the commands in §4, and the harness lives in `/tmp`. Revision 5 wires
the same translation units into the Linux qmake build: when the meson-built DXVK Native /
vkd3d-proton installs exist under `build/`, the `linux` blocks of `KaldiD3D11.pro` and
`KaldiD3D12.pro` compile and link the executors against them, with the Win32 shim now living in the
tree as `Lib/KaldiD3DCommon/NativeWin32Shim.hpp` (§8).

## 1. Why this exists

Before revision 5, `KaldiD3D11` and `KaldiD3D12` were `win32`-gated, so on this host they compiled
exactly one translation unit each (the portable SPIR-V → HLSL half): everything that touches a real
`ID3D11Device` had never been compiled here, let alone run. Two vendored submodules promise to
change that, and since revision 5 the ordinary Linux build compiles the executors through them:

| Submodule | What it is | What it gives a Linux host |
|---|---|---|
| [`extern/dxvk`](../../extern/dxvk) (v3.2.1) | D3D8/9/10/11 over Vulkan, with a **native** build mode that is not Wine | `libdxvk_d3d11.so`, `libdxvk_dxgi.so` — a real D3D11 implementation and the DXGI factory |
| [`extern/vkd3d-proton`](../../extern/vkd3d-proton) (v3.2) | D3D12 over Vulkan | `libvkd3d-proton-d3d12.so`, `libvkd3d-proton-d3d12core.so` |

Both build with the **host** compiler when `meson setup` is given no cross file; that is the
whole of the "native" mode. Neither is a Windows SDK substitute — they are runtime
implementations of the API, which is exactly what a test needs.

## 2. The WSI question: XCB, not SDL2

DXVK Native refuses to guess a presentation backend off Windows
(`wsi_platform.cpp`: *"for other platforms however we _need_ to know which WSI to use!"*), and
ships five: `native_sdl2.h`, `native_sdl3.h`, `native_glfw.h`, `native_wayland.h` and
`native_xcb.h`. `native_xcb.h` is five fields:

```c
typedef struct dxvk_xcb_window {
  xcb_connection_t* connection;
  uint32_t          window;
  uint32_t          width;
  uint32_t          height;
  uint32_t          minimized;
} dxvk_xcb_window;
```

`HWND` is `void*` in DXVK's native `windows.h`, and the XCB backend is nothing but
`reinterpret_cast<dxvk_xcb_window*>(hWindow)`. So **yes, preferring XCB over SDL2 is possible,
and it is the better choice**: `Sepha`'s `Sph::XcbWindow` already owns an `xcb_connection_t*`
and an `xcb_window_t`, so the "HWND" is a stack struct built from
`Kld::SystemWindowInfo`. No SDL dependency, no `SDL_Window`, and the window is the same one the
GL and Vulkan paths use.

`meson` picks the backend from features, and `auto` would happily enable SDL2 as well, so the
wanted combination has to be spelled out:

```bash
meson setup build/dxvk-native extern/dxvk \
  -Dnative_xcb=enabled -Dnative_sdl2=disabled -Dnative_sdl3=disabled \
  -Dnative_glfw=disabled -Dnative_wayland=disabled \
  -Denable_d3d8=false -Denable_d3d9=false -Denable_d3d10=false \
  -Denable_d3d11=true -Denable_dxgi=true
ninja -C build/dxvk-native install

meson setup build/vkd3d-native extern/vkd3d-proton \
  -Denable_tests=false -Denable_extras=false
ninja -C build/vkd3d-native install
```

Both trees need their **nested** submodules (`dxbc-spirv`'s `spirv_headers`,
vkd3d-proton's `khronos/*`); `git submodule update --init --recursive` in each fills them, and
without them the build stops at a missing `spirv.hpp`. At run time the driver name is
`DXVK_WSI_DRIVER=XCB`.

## 3. What the two implementations expect from the host

DXVK Native's headers carry the D3D/DXGI *types* and its WSI creates the Vulkan surface; they
deliberately do not carry `user32`. Measured against our code, the whole surface is:

| Call | Needed by | Answer in the shim |
|---|---|---|
| `GetClientRect` | `D3D11::Context`, `D3D12::Context` (both size the swap chain from it) | read `width`/`height` out of the `dxvk_xcb_window` |
| `CreateEvent`, `CloseHandle`, `WaitForSingleObjectEx` | `D3D12::Context`'s fence | a non-null sentinel handle and an always-satisfied wait: the context only requires the handle to exist, and the fence is awaited by polling `GetCompletedValue()` |

That is it — every other call in both backends is COM or DXGI. The shim is the single header
`Lib/KaldiD3DCommon/NativeWin32Shim.hpp`, force-included with `-include` by the `linux` blocks of the
two `.pro` files, so no Kaldi source is aware of it.

## 4. Results

The harness is a single `/tmp` translation unit per API. Since revision 5 the ordinary qmake build
already compiles (and links) the same translation units on this host, so these commands exist only
to *run* a probe; they are kept as the record of what was measured:

```bash
env /usr/bin/g++ -std=gnu++2a -DDXVK_WSI_XCB -include Lib/KaldiD3DCommon/NativeWin32Shim.hpp \
  -I. -Ibuild/dxvk-native/install/include/dxvk -IKaldiD3D11 -IKaldiD3DCommon \
  /tmp/d3d11_fake_probe.cpp Lib/KaldiD3D11/*.cpp Lib/KaldiD3DCommon/D3DUtil.cpp \
  -Lbuild/Desktop-Debug/Lib/Sepha -lSepha -Lbuild/Desktop-Debug/Lib/Euphemy -lEuphemy \
  -Lbuild/Desktop-Debug/Lib/Elvavena -lElvavena \
  -Lbuild/dxvk-native/install/lib64 -ldxvk_d3d11 -ldxvk_dxgi -lxcb -o /tmp/d3d11_fake_probe
DISPLAY=:77 DXVK_WSI_DRIVER=XCB LD_LIBRARY_PATH=build/Desktop-Debug/Lib/{Sepha,Euphemy,Elvavena}:\
build/dxvk-native/install/lib64 /tmp/d3d11_fake_probe
```

D3D12 swaps `-ldxvk_d3d11` for `-Lbuild/vkd3d-native/install/lib64
-lvkd3d-proton-d3d12 -lvkd3d-proton-d3d12core`. DXVK writes `<app>_dxgi.log` into the
working directory, which is one more reason to run the probes from `build/`.

### Direct3D 11: it runs

`D3D11::Context` created on a 320×240 `Sph::XcbWindow`, with `DXVK_WSI_DRIVER=XCB`:

```
device created: 320x320 back buffer
capabilities: 2D=16384 cube=16384 samples=8 attrs=32
              compute=1 indirect=1 queries=1 bc=1
back-buffer centre texel: #336699 (expect about #336699)
X window centre pixel: #336699 (informational)
ALL PASS
```

DXVK reports the real GPU (`NVIDIA GeForce RTX 4060`, feature level 11_0), the swap chain comes
up as `VK_FORMAT_B8G8R8A8_UNORM` with three images, `ClearRenderTargetView` through our own
`renderTargetView()` lands in the swap-chain image, and `resize()` followed by `present()`
works. `probeCapabilities()` reads the live device and returns the spec limits, so
`KaldiD3D11`'s capability probe is now measured rather than asserted.

Readback is done through D3D11 (`GetResource` → staging texture → `Map`), not through the
X window: an Xvfb has no DRI3/Present, so whether a Vulkan present becomes visible is a
property of the display server, not of our code. The X readback is printed as an
observation only.

### Direct3D 12: device yes, swap chain no

```
d3d12_device_caps_init_feature_level: DX Ultimate supported!
dxgi_vk_swap_chain_init: Creating swapchain (320 x 240), BufferCount = 2.
dxgi_vk_swap_chain_init_sync_objects: Ensure maximum latency of 3 frames with KHR_present_wait.
Segmentation fault
  #0 dxgi_vk_swap_chain_GetAdapter ()        libvkd3d-proton-d3d12core.so
  #1 dxvk::DxgiSwapChain::DxgiSwapChain(...) libdxvk_dxgi.so
  #2 dxvk::DxgiFactory::CreateSwapChainBase(...)
  #3 D3D12::Context::Context(...)
```

`D3D12CreateDevice` works, the DXGI adapter is enumerated, DXVK's DXGI creates the
`IDXGIVkSwapChain` **through** vkd3d-proton (its `dxgi_swapchain.cpp` queries for
`ID3D12CommandQueue` and sets `m_is_d3d12`, which is why the Proton pairing is the right one),
and the crash is one frame later, in the private interface: `GetAdapter` does
`IUnknown_QueryInterface(chain->queue->device->parent, …)`. Both checkouts are from the same
Proton cycle (DXVK `v3.2.1-1`, vkd3d-proton `v3.2-1`), and forcing `dxgi.hideNvidiaGpu = False`
does not change it, so the next step is a debug build of both with the private interface's
version handshake logged — not a configuration tweak.

## 5. What the exercise found in our own code

The point of compiling these translation units was never the fake; it was what the fake
exposes. Six of our own defects, all invisible before because the code had never been compiled
against anything but an assumption:

| Defect | Where | Fix |
|---|---|---|
| `D3D11_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT` used, defined by no non-SDK header | `D3D11Capabilities.cpp` | guarded fallback (32, fixed by the specification) |
| Five `D3D12_*_SLOT_COUNT` / `UAV_REGISTER_COUNT` constants, same story | `D3D12Capabilities.cpp` | guarded fallbacks |
| `ID3D12Debug` used without the header that declares it | `D3D12Context.cpp` | `#include <d3d12sdklayers.h>` |
| `<directx/d3d12.h>` preferred over `<d3d12.h>`, so a host with WSL-style headers wins the `__has_include` race with headers that cannot compile off Windows | `D3DUtil.hpp`, `D3D12*` | the flat spelling first: the Windows SDK and `extern/directx-headers` are both flat |
| the vendor header set hides `<windows.h>` behind `<dxgiformat.h>` | `UnitTests.pro` | DXVK Native's header shims supply it, header-only |

## 6. The command executor, run for real

The harness above proved the *context*. It now also proves the **command executor**: a second
`/tmp` probe drives `D3D11::CommandExecutor` - the same object `Device::processCommandQueue()`
uses - with real `Kld::GfxOp` spans, and reads its output back.

```bash
env /usr/bin/g++ -std=gnu++2a -DDXVK_WSI_XCB -include Lib/KaldiD3DCommon/NativeWin32Shim.hpp \
  -I. -Ibuild/dxvk-native/install/include/dxvk -IKaldiD3D11 -IKaldiD3DCommon \
  /tmp/d3d11_executor_probe.cpp Lib/KaldiD3D11/D3D11{Context,Capabilities,Util,CommandExecutor}.cpp \
  Lib/KaldiD3D11/D3D11Executor{Resources,Pipelines}.cpp Lib/KaldiD3DCommon/D3D{Util,SPirvShader,ShaderCompiler}.cpp \
  -Lbuild/Desktop-Debug/Lib/{Sepha,Euphemy,Elvavena} -lSepha -lEuphemy -lElvavena \
  -Lbuild/dxvk-native/install/lib64 -ldxvk_d3d11 -ldxvk_dxgi -lxcb \
  -lspirv-cross-{core,glsl,hlsl} -ldl -o /tmp/d3d11_executor_probe
DISPLAY=:77 DXVK_WSI_DRIVER=XCB LD_LIBRARY_PATH=build/Desktop-Debug/Lib/{Sepha,Euphemy,Elvavena}:\
build/dxvk-native/install/lib64 /tmp/d3d11_executor_probe
```

Result (RTX 4060 through DXVK, feature level `0xb000` = 11_0):

```
executor on feature level 0xb000
  cleared texel: #FF0000FF (expect #FF0000FF)
  occlusion samples over an empty range: 0 (expect 0)
  BeginStreamOutput (no SO declaration)  -> Direct3D 11 needs a stream-output declaration when the pipeline is created, and the HAL has no field for the varying list
  tiled texture creation                 -> tiled (sparse) textures need a tile-mapping path this executor does not have; create a dense texture instead
  DispatchMesh on D3D11                  -> Direct3D 11 has no mesh or amplification shader stage
ALL PASS
```

The `BeginStreamOutput` line is the one result this note has since *retired*: HAL **1.3** adds
`OpCreatePipeline::streamOutputVaryings`/`streamOutputStride`, so the Direct3D 11 executor now
builds the pipeline with `CreateGeometryShaderWithStreamOutput` and the command calls
`SOSetTargets`. The refusal is replaced by an implementation, and the probe's expectation moves
with it - the transcript above is kept as the measurement it was.

What that covers: frames (`BeginFrame`/`EndFrame`/`Present`), buffer/texture/sampler creation,
an **offscreen image + framebuffer + clear whose texel is read back through the executor's own
`ReadImage2D` path**, the five state commands (including alpha-to-coverage and depth bias), an
occlusion query pool with begin/end/readback, the new `TransformFeedbackPrimitives` pool type, and
four refusals that each name their reason.

The one thing that does not run here is HLSL compilation: `D3D::ShaderCompiler` loads
`d3dcompiler_47` at run time and this host has no DXBC compiler (DXC emits DXIL, which D3D11
rejects, and vkd3d-utils is not part of vkd3d-proton). The probe's `CreatePipeline` therefore
fails on its deliberately truncated SPIR-V before reaching the compiler probe; on a Windows host
it takes the `D3DCompile` path. That is why the executor binds shaders at all only after
`compileHlsl()` succeeds - the failure is a `ShaderCreationFailed` with the probe list, never a
half-built pipeline.

## 7. The Direct3D 12 executor, headless

The D3D12 backend needed one change before it could be exercised at all: a `ContextConfig::offscreen`
flag, because the crash in §4 is inside the DXGI/D3D12 swap-chain handoff and a headless executor
never asks for a swap chain. With it, the same kind of probe runs the **whole D3D12 executor**:

```bash
env /usr/bin/g++ -std=gnu++2a -DKALDI_D3D12_WINE_ABI -include Lib/KaldiD3DCommon/NativeWin32Shim.hpp \
  -Iextern/directx-headers -Ibuild/dxvk-native/install/include/dxvk \
  -I. -IKaldiD3D12 -IKaldiD3DCommon /tmp/d3d12_executor_probe.cpp \
  Lib/KaldiD3D12/D3D12{Context,Capabilities,Util,CommandExecutor}.cpp \
  Lib/KaldiD3D12/D3D12Executor{Resources,Pipelines}.cpp \
  Lib/KaldiD3DCommon/D3D{Util,SPirvShader,ShaderCompiler}.cpp \
  -Lbuild/vkd3d-native/install/lib64 -lvkd3d-proton-d3d12 -lvkd3d-proton-d3d12core \
  -lspirv-cross-{core,glsl,hlsl} -ldl -o /tmp/d3d12_executor_probe
DISPLAY=:77 DXVK_WSI_DRIVER=XCB LD_LIBRARY_PATH=build/vkd3d-native/install/lib64:\
build/dxvk-native/install/lib64 /tmp/d3d12_executor_probe
```

`DXVK_WSI_DRIVER` is still required: vkd3d-proton has no WSI of its own and asks DXVK's DXGI for a
factory, which refuses to guess a presentation backend off Windows even when no swap chain is
created.

```
executor on feature level 0xc200 (capabilities 2D=16384)
  cleared texel: #0000FFFF (expect #0000FFFF)
  drawn centre texel: #00000000 (not the blue clear)
ALL PASS
```

That covers the device, an offscreen image + framebuffer + clear, `ReadImage2D` through a readback
heap, a **graphics PSO built from SPIR-V -> HLSL -> DXIL through DXC**, a triangle draw whose
triangle replaced the cleared texel, a compute pipeline and dispatch, and the refusals. An
extended headless probe additionally runs a mesh-shader pipeline that samples a mip generated by
`OpGenerateTextureMipmaps`, applies a `Rate2x2` VRS state, and exercises a reserved tiled texture
through `OpBindTile`/`UpdateTileMappings`/`CopyTiles`.

`Lib/KaldiD3D12/D3D12Modern.hpp` carries the post-vendored-header API surface - pipeline-state streams,
`OPTIONS6`/`OPTIONS7`, shading rates and the modern `UpdateTileMappings` argument list - through
stable struct layouts and public vtable slots, so the same sources compile against both the
vendored headers and a Windows SDK.

### Three things only a run could find

| Symptom | Cause | Fix |
|---|---|---|
| segfault inside `GetCPUDescriptorHandleForHeapStart` | vkd3d-proton is built against **Wine's** C ABI, where struct-returning methods take an out-parameter; the vendored SDK-style headers return by value | `D3D12AbiShim.hpp`, selected with `KALDI_D3D12_WINE_ABI` |
| hang in `WaitForSingleObjectEx` on a fence event | the event object is created by the caller, signalled by the implementation's own event code | wait by polling `GetCompletedValue()` |
| `CreateGraphicsPipelineState` returns `E_INVALIDARG` with "No input layout element found for VS input semantic TEXCOORD0" | `makeInputLayout()` took `c_str()` pointers into a `std::vector<std::string>` that reallocated on the **second** attribute | reserve the string vector too (fixed in both D3D11 and D3D12 utils) |

A fourth was a design error rather than an ABI quirk: the executor closed its command list whenever a
readback forced a wait, and a D3D12 list forgets `OMSetRenderTargets` when it is reset - so the next
draw rasterised into nothing. `applyRenderTargets()` now runs at every draw, which is what the
backend's "state does not survive Reset" rule requires.

## 8. What this is and is not

Since revision 5 the Linux build shares the work: when the meson-built installs exist under
`build/` (`build/dxvk-native/install`, `build/vkd3d-native/install`), the `linux` blocks of
`KaldiD3D11.pro` and `KaldiD3D12.pro` compile the same executor translation units against them,
with `Lib/KaldiD3DCommon/NativeWin32Shim.hpp` force-included, `DXVK_WSI_XCB` / `KALDI_D3D12_WINE_ABI`
defined and `libdxvk_d3d11`, `libdxvk_dxgi`, `libvkd3d-proton-d3d12`, `libvkd3d-proton-d3d12core`
on the link line (rpath included). `MH_KALDI_D3D_NATIVE` enables the real device path in
`KaldiD3D11Device.cpp` / `KaldiD3D12Device.cpp`, so the libraries are no longer the portable half
only: a plain `make` compile-checks the backends, and without the meson outputs the `linux` blocks
are skipped and the libraries fall back to the stub build. The build-level state is visible as
`CONFIG += kaldi_d3d_native` in the generated Makefiles. One gotcha: the shim is force-included,
so qmake's dependency scan does not list it - after editing `NativeWin32Shim.hpp`, remove the two
modules' object files (or `make clean`) before rebuilding, or the stale objects keep the old
inline bodies.

What it is *not*: a supported configuration. The meson builds are not part of the qmake tree and
are never installed, the execution probes of §6/§7 are still `/tmp` harnesses, and the D3D11
windowed constructor needs an XCB window descriptor while the D3D12 native build is offscreen-only,
because the DXGI swap-chain handoff still crashes under vkd3d-proton. On Windows the two modules
still target the Windows SDK, with `extern/directx-headers` for compilation.

What is durable is the *knowledge* — which Win32 calls the backends really need (§3), that the
D3D11 capability probe reports the spec limits on a real implementation, and that the D3D12
swap-chain handoff is the piece not yet demonstrated.

## 9. Array textures and layered storage images (checked, not probed)

The ocean FFT (`GFX/LteOcean.hpp`) writes its per-cascade displacement/slope arrays through
`OpBindStorageImage` with the new `layered` flag (or a single `layer` slice), and `Lotte`'s
`StorageTextureArray` / `ResourceFactory::createTexture2DArray` sit on top. The Direct3D halves of
that path were added after the probes of §6/§7; what is reproducible here is a **compile check of
the six executor translation units** against the vendored headers, which is what catches the
D3D-specific mistakes (new descriptor fields, enum names, the SRV/UAV dimension enums):

```bash
cd /home/legacy/programok/System/GuiTest
# D3D11: DXVK Native headers + a tiny Win32 shim (GetClientRect/CreateEvent/CloseHandle/WaitForSingleObjectEx)
for f in D3D11ExecutorPipelines D3D11ExecutorResources D3D11CommandExecutor; do
  env /usr/bin/g++ -std=gnu++2a -fsyntax-only -DDXVK_WSI_XCB -include Lib/KaldiD3DCommon/NativeWin32Shim.hpp \
    -I. -Ibuild/dxvk-native/install/include/dxvk -IKaldiD3D11 -IKaldiD3DCommon Lib/KaldiD3D11/$f.cpp
done
# D3D12: the vendored directx-headers + the Wine ABI shim
for f in D3D12ExecutorPipelines D3D12ExecutorResources D3D12CommandExecutor; do
  env /usr/bin/g++ -std=gnu++2a -fsyntax-only -DKALDI_D3D12_WINE_ABI -include Lib/KaldiD3DCommon/NativeWin32Shim.hpp \
    -Iextern/directx-headers -Ibuild/dxvk-native/install/include/dxvk -I. -IKaldiD3D12 -IKaldiD3DCommon \
    Lib/KaldiD3D12/$f.cpp
done
```

`Lib/KaldiD3DCommon/NativeWin32Shim.hpp` is the §3 shim (the two structure layouts DXVK's native
`windows.h` does not carry; the qmake build uses the same file). All six units compile clean (the
only diagnostics are pre-existing `-Wnarrowing` warnings in `updateTexture2D` /
`copyBufferToImage2D`, untouched by the array work). The loop above is worth keeping as a probe
command, but since revision 5 the regular Linux build compiles these units as part of the module
(§8), so a mistake there fails `make`.

What the array path is, per backend: `OpCreateTexture2DArray::usage` adds
`D3D11_BIND_UNORDERED_ACCESS` / `D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS` and
`IMAGE_USAGE_STORAGE` enables the compute path; `bindStorageImage` creates a
`TEXTURE2DARRAY` UAV over one slice (`FirstArraySlice = layer`, `ArraySize = 1`) or the whole array
(`FirstArraySlice = 0`, `ArraySize = layers`) in D3D12, and a cached per-`(layer, layered)` UAV
(`arrayUav`) in D3D11; `bindTexture` requires `ArrayTexture2D` for arrays and builds an explicit
`TEXTURE2DARRAY` SRV; `imageBarrier` accepts texture handles as well as image handles. A probe
that runs those handlers under DXVK Native / vkd3d-proton (the §6/§7 shape) is the next step, not
yet done; nothing here changes §8.

## References

- [`extern/dxvk/include/native/wsi/native_xcb.h`](../../extern/dxvk/include/native/wsi/native_xcb.h)
  — the whole WSI contract for the backend this note prefers.
- [`extern/dxvk/src/wsi/xcb/wsi_platform_xcb.cpp`](../../extern/dxvk/src/wsi/xcb/wsi_platform_xcb.cpp)
  — `fromHwnd`, `vkCreateXcbSurfaceKHR`, and the `"XCB"` driver name.
- [`extern/vkd3d-proton/libs/vkd3d/swapchain.c`](../../extern/vkd3d-proton/libs/vkd3d/swapchain.c)
  — `dxgi_vk_swap_chain_GetAdapter`, the frame the crash lands in.
- [`../../Lib/KaldiD3DCommon/README.md`](../../Lib/KaldiD3DCommon/README.md) — the header provenance the
  fixes in §5 belong to.
- [`OFFLINE_SHADERS.md`](OFFLINE_SHADERS.md) — the other half of the Direct3D story: how the
  HLSL these backends consume is produced.
