\page mod_kaldid3dcommon KaldiD3DCommon

# KaldiD3DCommon

Shared implementation details of the \ref mod_kaldid3d11 and
\ref mod_kaldid3d12 backends. **No library is built here** - like
\ref mod_kaldiglcommon, the sources are compiled into the consuming backend.

**Status: implemented (shared backend sources; no library target).**

## Build and consumption

| Item | Value |
|---|---|
| qmake target | None (shared `.pri` source list included by `KaldiD3D11` and `KaldiD3D12`) |
| Consumer hook | `include(../KaldiD3DCommon/KaldiD3DCommon.pri)` exposes `$$KALDID3D_COMMON_SOURCES`, `$$KALDID3D_COMMON_WIN32_SOURCES` and `$$KALDID3D_COMMON_HEADERS` |
| Depends on | Kaldi headers, SPIRV-Cross (`spirv-cross-core`, `spirv-cross-hlsl`), and `extern/directx-headers` (for `win32` and Linux native DXVK/vkd3d builds) |

## Implemented

| File | Purpose |
|---|---|
| `D3DUtil.hpp` / `D3DUtil.cpp` | Euphemy `Format` and `Kld::PrimitiveType` -> `DXGI_FORMAT`, depth/compression queries, `alignUp()`, `mipLevelCount()` |
| `D3DSPirvShader.hpp` / `D3DSPirvShader.cpp` | SPIR-V (`Kld::ShaderBinaryDescriptor`) -> HLSL source through SPIRV-Cross, parameterised by Shader Model |
| `D3DShaderCompiler.hpp` / `.cpp` / `D3DShaderCompilerDxc.hpp` | HLSL source -> shader bytecode through the *platform's* compiler, loaded at run time: `d3dcompiler_47` for DXBC, and `dxcompiler` (through a three-vtable `IDxcCompiler3` prefix, so no `dxcapi.h` is needed) for the DXIL path `preferDxil` asks for. The DXC profile map upgrades SM 5.x profiles to SM 6.0 and keeps the mesh/amplification profiles at `ms_6_5`/`as_6_5`. A host with neither reports the probe list instead of failing obscurely |
| `KaldiD3DCommon.pri` | Include path plus `$$KALDID3D_COMMON_SOURCES` / `$$KALDID3D_COMMON_WIN32_SOURCES` / `$$KALDID3D_COMMON_HEADERS` |
| `D3DFeatureLevel.hpp` | Direct3D feature levels, the per-feature expressibility table and the five-way `FeatureStatus` reduction (header-only, no D3D headers needed) |
| `NativeWin32Shim.hpp` | The four Win32 calls the backends make that DXVK Native does not supply (`GetClientRect`, `CreateEvent`, `CloseHandle`, `WaitForSingleObjectEx`); force-included (`-include`) by the `linux` blocks of `KaldiD3D11.pro`/`KaldiD3D12.pro` when the meson-built DXVK Native / vkd3d-proton installs exist under `build/` — see [`docs/graphics/DIRECT3D_NATIVE.md`](../../docs/graphics/DIRECT3D_NATIVE.md) |

`D3DShaderCompiler.cpp` is the second portable unit: it reaches `D3DCompile` through
`dlopen`/`LoadLibrary`, so a Linux harness can supply a compiler without Kaldi linking one.
Which compiler a process has is a property of the host, not of the shader, so the failure is a
`ShaderCreationFailed` carrying the probe list - a caller can tell "no compiler here" from "this
HLSL is wrong".

`D3DSPirvShader.cpp` deliberately touches no Direct3D API, so it compiles (and is tested)
on every host. `D3DUtil.cpp` needs `<dxgiformat.h>` and is therefore built inside a
`win32` scope, and inside the `linux` native blocks of `KaldiD3D11.pro`/`KaldiD3D12.pro` too
(they put `extern/directx-headers` on the include path). `D3D11Util`/`D3D12Util` live in their
own backends because `D3D11_INPUT_ELEMENT_DESC` and `D3D12_INPUT_ELEMENT_DESC` are different
types.

The general shader input is HLSL authored at Shader Model 4/5 level and compiled to Vulkan
SPIR-V 1.0 by `dxc` at build time (through the `ShaderGen` subproject), so most stages stay
within Shader Model 5.0/5.1 output. The DXC profile map in `D3DShaderCompiler.cpp` upgrades
SM 5.x profiles to SM 6.0 for DXIL and preserves mesh/amplification stages at
`ms_6_5`/`as_6_5` when a backend enables SM 6.5 mesh pipelines. The authoring rules are in
[`docs/graphics/SHADERS.md`](../../docs/graphics/SHADERS.md).

## The feature report

`D3DFeatureLevel.hpp` answers "does this device have feature X" without pretending that a
Direct3D feature level is the whole answer. Feature levels are Direct3D vocabulary, so the types
live here rather than in `Lib/Kaldi/`: a Vulkan or OpenGL renderer never sees them.

`D3D::reportFeature()` reduces four inputs - is the feature expressible in the HAL at all, does
the level promise it, does the live device agree, does *this backend* translate the command - to
one of five statuses:

| Status | Means | What a caller does |
|---|---|---|
| `Supported` | The device has it and this HAL can express it | Use it |
| `BackendPending` | Expressible, level is enough, device has it, but this backend has no handler yet | Do not use it yet |
| `RequiresHigherLevel` | Expressible, but the device's level is below it | Take the fallback |
| `UnsupportedByDevice` | The level promises it, the live device refuses it | Take the fallback |
| `NotExpressible` | No HAL command can ask for it, at any level | Never try it |

`BackendPending` is what keeps `Supported` truthful while an executor lacks a command: both
Direct3D backends now have real capability probes, devices and executors, so the rows they
translate report `Supported`, while commands that still have no handler (for example D3D11 tile
mapping, mesh shaders, VRS, or sampler feedback) stay `BackendPending` instead of claiming support.
The level and device checks come first, because "your hardware is too old" is a more useful answer
than "my translator is missing".

The expressibility column is one `inline constexpr` table (`D3D::kFeatures`), so a command that
lands in `Lib/Kaldi/KaldiOperation.hpp` flips a feature's answer in one place instead of four
backend-specific ones.

## Header provenance

Both Direct3D backends take their headers from one pinned submodule,
[`extern/directx-headers`](../../extern/directx-headers) - <https://github.com/misyltoad/mingw-directx-headers> -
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

## TODOs and known gaps

- [ ] **[Deferred]** Native Windows SDK header and COM vtable validation against a real
      Windows toolchain (mingw-w64 headers in `extern/directx-headers` are not the SDK
      authority).
