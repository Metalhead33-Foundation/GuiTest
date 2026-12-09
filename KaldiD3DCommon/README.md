\page mod_kaldid3dcommon KaldiD3DCommon

# KaldiD3DCommon

Shared implementation details of the [KaldiD3D11](../KaldiD3D11/README.md) and
[KaldiD3D12](../KaldiD3D12/README.md) backends. **No library is built here** - like
[`KaldiGLCommon`](../KaldiGLCommon/README.md), the sources are compiled into the consuming
backend.

| File | Purpose |
|---|---|
| `D3DUtil.hpp` / `D3DUtil.cpp` | Euphemy `Format` and `Kld::PrimitiveType` -> `DXGI_FORMAT`, depth/compression queries, `alignUp()`, `mipLevelCount()` |
| `D3DSPirvShader.hpp` / `D3DSPirvShader.cpp` | SPIR-V (`Kld::ShaderBinaryDescriptor`) -> HLSL source through SPIRV-Cross, parameterised by Shader Model |
| `KaldiD3DCommon.pri` | Include path plus `$$KALDID3D_COMMON_SOURCES` / `$$KALDID3D_COMMON_WIN32_SOURCES` / `$$KALDID3D_COMMON_HEADERS` |

`D3DSPirvShader.cpp` deliberately touches no Direct3D API, so it compiles (and is tested)
on every host. `D3DUtil.cpp` needs `<dxgiformat.h>` and is therefore only built inside a
`win32` scope. `D3D11Util`/`D3D12Util` live in their own backends because
`D3D11_INPUT_ELEMENT_DESC` and `D3D12_INPUT_ELEMENT_DESC` are different types.

The input is HLSL authored at Shader Model 4/5 level, compiled to Vulkan SPIR-V 1.0 by
`dxc` at build time (through the `ShaderGen` subproject); this cross-compiler's Shader
Model 5.0/5.1 output is what bounds which shader constructs the engine may use (no Shader
Model 6 features). The authoring rules are in
[`docs/graphics/SHADERS.md`](../docs/graphics/SHADERS.md).

## Header provenance

Both Direct3D backends take their headers from one pinned submodule,
[`extern/directx-headers`](../extern/directx-headers) - <https://github.com/misyltoad/mingw-directx-headers> -
and nothing else.

### What it is

A **flat** set of the mingw-w64 Direct3D headers (`d3d8.h` ... `d3d12.h`, `dxgi.h`,
`dxgi1_2.h` ... `dxgi1_6.h`, `dxgiformat.h`, `d3dcompiler.h`, `d3dx9*`, the `dxva*` pair) with
`COPYING.MinGW-w64.txt` next to them, so the licence travels with the files. Being flat decides
which include spelling compiles:

| Written in the sources | Resolves against `extern/directx-headers`? |
|---|---|
| `<d3d11.h>`, `<d3d11_1.h>`, `<dxgi1_2.h>`, `<dxgi1_4.h>`, `<dxgiformat.h>` | yes, but they `#include <windows.h>` |
| `<directx/d3d12.h>`, `<directx/dxgiformat.h>` | no - only a Windows SDK or microsoft/DirectX-Headers layout has that directory |

`D3DUtil.hpp` and the D3D12 headers therefore try the flat spelling first and fall back to
`<directx/...>`. The order matters: the Windows SDK and this submodule are both flat, while a
host with WSL-style microsoft/DirectX-Headers in `/usr/include/directx/` would otherwise win
the `__has_include` race with headers that do not compile outside Windows.

### Why the previous arrangement was replaced

The tree used to carry two submodules: `extern/DirectX-Headers` (microsoft's, `<directx/...>`) for
D3D12 and `extern/DXSDK` (an apitrace merge of several DirectX SDK generations) for D3D11. The
second had no licence file at all - its files carry Microsoft's copyright notice, so
redistribution was governed by the SDK EULA - and the two could not share an include path, because
both define `DXGI_FORMAT` and the D3D12 types. One permissively licensed set that serves both
backends removes the licensing question and the two-tree rule together.

### What it still is not

It is **not** the Windows SDK. The COM interface declarations come from mingw-w64, which is a
faithful transcription of the documented vtables but is not the authority Microsoft ships; a stale
declaration would still be memory corruption rather than a compile error. So:

1. Device creation against a real Windows toolchain remains the reference, and the Windows SDK
   (`d3d11_4.h`, `d3d12.h`) is what a Windows build should prefer when it is present.
2. The POD enums and structs the tables use (`DXGI_FORMAT`, `D3D*_INPUT_ELEMENT_DESC`,
   `D3D*_SUBRESOURCE_DATA`, `D3D11_MAP`) are value-stable, and the `KALDID3D_FORMAT_TESTS` cases
   compile and check the real table on a Linux host - `dxgiformat.h` needs `<windows.h>`, which
   DXVK Native's header shims (`extern/dxvk/include/native/`) supply without a build.
3. Only the DXGI-dependent translation units are `win32`-gated, because they need `windows.h` for
   the COM types; the SPIR-V -> HLSL half is portable and runs here.
