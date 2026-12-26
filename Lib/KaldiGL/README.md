\page mod_kaldigl KaldiGL

# KaldiGL

![Mascot](KaldiGL.jpg)

OpenGL 4.3 core backend for the Kaldi graphics HAL (see \ref mod_kaldi).

**Status: implemented (HAL 1.1).** The library builds and exports the backend C ABI,
`GL::Device` owns a context and a command executor, and `processCommandQueue()` executes the
Kaldi command vocabulary: buffers, textures, images, samplers, framebuffers, SPIR-V
graphics/compute pipelines, bindings, every draw and indirect form, render state, barriers,
transfers/readbacks, queries, debug labels, tile-local subpass coherence (`glMemoryBarrier`),
time-sliced upload staging (`TimeSlicedUploadQueue`), and the `BeginFrame`/`Present` path.
Destroy commands delete GL names immediately, which is the HAL's deferred retirement for
OpenGL. Explicit swapchain objects are a validated view of that drawable:
`AcquireSwapchainImage` reports `DefaultFramebuffer` with image index 0, `PresentSwapchain`
swaps the window, and a non-null native surface or mailbox pacing answers
`UnsupportedBaseline`. The executor has been validated with an offscreen triangle plus
per-pixel readback on both dialects (NVIDIA, EGL).

The backend supports GLX and EGL on Unix-based systems and WGL on Windows; selection is driven by configuration settings (`Euph::Conf::Configuration`), environment variables and platform defaults.

Requires [SPIRV-Cross](https://github.com/khronosgroup/spirv-cross) to be built with `cmake .. -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DSPIRV_CROSS_SHARED=ON`.
Otherwise, the compiler will complain about linking static SPIRV-Cross
libraries (`libspirv-cross-core.a`) into a shared library (`.so`) or a
Position-Independent Executable (PIE), when the static libraries were
compiled without Position-Independent Code (`-fPIC`)

## Build and consumption

| Item | Value |
|---|---|
| qmake target | `KaldiGL` (`TEMPLATE = lib`, shared, C++20, no Qt) |
| Export macro | `MH_KALDI_IMPL_EXPORT` while building, `MH_KALDI_IMPL_API` for consumers |
| Dialect macro | `GL_IMPLEMENTATION` (selects namespace `GL`, `<glad/gl.h>`) |
| Files | `KaldiGLDevice.hpp` / `KaldiGLDevice.cpp` / `GlxContext.hpp` / `GlxContext.cpp` / `KldImplLib.h` (+ `WglContext.*` on Win32), plus the shared sources from `KaldiGLCommon` |
| Depends on | Kaldi headers via `include(../Kaldi/Kaldi.pri)`; glad loader sources `Lib/glad/src/egl.c`, `Lib/glad/src/gl.c`, `Lib/glad/src/glx.c`, `Lib/glad/src/wgl.c`; links `Elvavena`, `X11` (Unix), and `spirv-cross-core`/`spirv-cross-glsl` for SPIR-V to GLSL cross-compilation (a backend concern, not a Kaldi or Euphemy dependency) |

## Implemented

| File | State |
|---|---|
| `KldImplLib.h` | Declares the backend C ABI: `kld_create_rendering_device`, `kld_destroy_rendering_device`, `kld_get_renderer_name`, `kld_get_version`, `kld_get_last_error_message`, and the optional `kld_attach_shader_cache` (the host's `Elv::Io::System` for `GlProgramCache`); the library links Elvavena for it, like KaldiVK already does |
| `KaldiGLDevice.hpp` | `GL::Device : Kld::Device`; owns the `Context` (EGL or GLX) and a `CommandExecutor`, implements `capabilities()` and `processCommandQueue()`, exposes `context()`, `executor()`, `apiName()`, `swapBuffers()` |
| `KaldiGLDevice.cpp` | Context creation/make-current/GL loading, the capability probe, executor construction and teardown; the C ABI creates/destroys a real device and keeps a thread-local error message |
| `WglContext.hpp` / `WglContext.cpp` | `GL::WglContext` - WGL implementation of `GL::Context` (Win32, desktop only) and `createWglContext()`; built only on Windows (`win32` scope), so unverified here |
| `GlxContext.hpp` / `GlxContext.cpp` | `GL::GlxContext` - GLX implementation of `GL::Context` (X11, desktop only), plus `createGlxContext()` which the shared `createContext()` dispatcher calls |
| `../KaldiGLCommon/GlContext.*`, `EglDisplay.*`, `EglContext.*` | Shared context contract, EGL display refcounting and the EGL implementation |
| `../KaldiGLCommon/GlContextConfig.*` | `Kld::ConfigProvider` for `ContextConfig`: describes every field (key, range, default), recommends per-purpose defaults and clamps what a `.ini` file says |
| `../KaldiGLCommon/GlUtil.*` | Euphemy `Format` -> GL format translation, `DecodeTarget`/`ImageView` texture uploads, `Kld::VertexDescriptor` -> vertex attribute state, `Kld::BufferMapAccess` -> `GL_MAP_*` |
| `../KaldiGLCommon/GlSpirvShader.*` | SPIR-V (`Kld::ShaderBinaryDescriptor`) -> GLSL 4.30 text, with optional external shader-cache hooks |
| `../KaldiGLCommon/GlProgramCache.*` | On-disk driver program binary cache (`<root>/gl/<key>.bin`) via `Elv::Io::System` |
| `../KaldiGLCommon/GlVendorFormats.hpp` | Vendor-specific GL format/extension enum declarations shared across `KaldiGL`/`KaldiGLES` |
| `../KaldiGLCommon/GlCapabilities.*` | `GL::probeCapabilities()`: `GL_MAX_*` limits, actual-context version gates for compute/indirect draws/storage resources, S3TC and `GL_KHR_debug` detection, `timestampPeriodNs`, `supportedPresentModes`, and HAL 1.1 `supportsInputAttachments`/`maxInputAttachments` |
| `../KaldiGLCommon/GlDeviceConfig.*` | `DeviceConfig` + `DeviceConfigProvider`: context fields composed with the executor policy (`bGlDebugLabels`, `bGlForceNearestFiltering`, `bGlForceTrilinear`, `fGlTextureLodBias`, `fGlMaxAnisotropy`, `iGlMaxTextureSize`) |
| `../KaldiGLCommon/GlCommandExecutor.*` | The `processCommandQueue()` implementation: handle registries, tracked state, frame/present path, render passes, debug labels and the `KLD_DISPATCH_*` stream |
| `../KaldiGLCommon/GlExecutorResources.*` / `GlExecutorPipelines.*` / `GlExecutorTransfer.*` | Resource creation/update, SPIR-V pipelines + bindings + draws, and copies/readbacks/queries/fences |
| `../KaldiGLCommon/GlExecutorMapping.*` | Pure Kaldi -> GL enum tables used by the executor (blend, compare, filters, barriers, formats) |
| `../Kaldi/KldDispatch.hpp` | Backend-side dispatch layer used by the command queue: `KLD_OPCODE_LIST`, `opcodeName()` diagnostics, and the structure-shifting macros (computed goto on GCC/Clang, `switch` fallback) that keep one handler body per opcode |

Shared implementation details live in \ref mod_kaldiglcommon. `GlxContext` does not use a
share-context variant by design: `processCommandQueue()` executes on one thread with one
current context, so a second context would alias the GL object namespace without adding
parallelism (see the "Share group" section of `GlxContext.hpp`).

## TODOs and known gaps

- [ ] **[Deferred]** Compile and validate `WglContext` on a native Windows host (currently
      only built under the `win32` qmake scope).
- [ ] Window-present smoke test beyond the existing offscreen triangle + readback check.

