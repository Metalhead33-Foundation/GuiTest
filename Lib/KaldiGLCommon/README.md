\page mod_kaldiglcommon KaldiGLCommon

# KaldiGLCommon

Shared implementation details of the [KaldiGL](../KaldiGL/README.md) and
[KaldiGLES](../KaldiGLES/README.md) backends. **No library is built here** -
the sources are compiled into both backends, because a translation unit can
only target one GLSL dialect at a time.

| File | Purpose |
|---|---|
| `GlBackend.hpp` | Dialect selector: maps `GL_IMPLEMENTATION` / `GLES_IMPLEMENTATION` onto `KALDIGL_NS` (`GL` / `GLES`) and `KALDIGL_IS_GLES` |
| `GlContext.hpp` / `GlContext.cpp` | Abstract `Context`, `ContextConfig`, the `createContext()` factory, and glad entry-point loading (`loadGlFunctions` / `unloadGlFunctions` / `applyDefaultState`) |
| `GlContextConfig.hpp` / `GlContextConfig.cpp` | `Kld::ConfigProvider` implementation for `ContextConfig`: field descriptors with ranges/defaults, per-purpose common defaults, and the clamping `apply()` |
| `EglDisplay.hpp` / `EglDisplay.cpp` | Reference-counted `EGLDisplay` owner shared by every EGL context, plus `eglErrorName()` |
| `EglContext.hpp` / `EglContext.cpp` | EGL implementation of `Context`: window surface, `ContextConfig`-driven config/context attributes, error reporting |
| `GlUtil.hpp` / `GlUtil.cpp` | Euphemy `Format` -> GL format translation, `DecodeTarget`/`ImageView` uploads, `Kld::VertexDescriptor` -> vertex attribute state (classic and explicit-binding overloads; `VertexStepMode::Instance` attributes set `glVertexAttribDivisor(index, 1)` or attach to binding + 1), `Kld::BufferMapAccess` -> `GL_MAP_*` bits |
| `GlSpirvShader.hpp` / `GlSpirvShader.cpp` | SPIR-V (`Kld::ShaderBinaryDescriptor`) -> GLSL / GLSL ES text through SPIRV-Cross, with optional external cache hooks, plus `spirvSamplerUnits` (sampler binding -> merged GL texture unit map for `glBindSampler`); the input is the Vulkan SPIR-V 1.0 Lotte emits from WGSL (see [`docs/graphics/SHADERS.md`](../../docs/graphics/SHADERS.md)). This is the only shader path for both dialects: loading the module directly through `GL_ARB_gl_spirv` was tried and rendered black (see the TODO list below) |
| `GlDeviceConfig.hpp` / `GlDeviceConfig.cpp` | `DeviceConfig` (context + executor policy) and its `Kld::ConfigProvider`: UT-inspired keys (`bGlDebugLabels`, `bGlForceNearestFiltering`, `bGlForceTrilinear`, `fGlTextureLodBias`, `fGlMaxAnisotropy`, `iGlMaxTextureSize`) composed with the context fields |
| `GlCommandExecutor.hpp` / `GlCommandExecutor.cpp` | The `Kld::Device::processCommandQueue()` implementation and its dispatch stream, handle registries, tracked state, frame/present path, clears, render passes and debug labels |
| `GlExecutorResources.cpp` / `GlExecutorPipelines.cpp` / `GlExecutorTransfer.cpp` | Resource creation/updates, SPIR-V pipelines + binding + draw handlers, and copies/readbacks/queries/fences |
| `GlProgramCache.hpp` / `GlProgramCache.cpp` | `ProgramCache` - the driver's linked programs, stored through the host's `Elv::Io::System` as `<root>/gl/<key>.bin` (or `<root>/gles/<key>.bin` for the ES dialect). The key is a 128-bit hash of the dialect, the driver identity and the module words of every stage, because a program binary is only valid on the driver that produced it; `linkProgram()` tries an entry first, re-checks `GL_LINK_STATUS` after installing it, and stores the freshly linked program afterwards |
| `GlExecutorMapping.hpp` | Inline Kaldi -> GL enum tables (blend, compare, stencil, filters, wrapping, index type, barriers, formats) shared by the executor translation units |
| `KaldiGLCommon.pri` | Adds the include path and exposes `$$KALDIGL_COMMON_SOURCES` / `$$KALDIGL_COMMON_HEADERS` |

`GlxContext.hpp` / `GlxContext.cpp` live in [KaldiGL](../KaldiGL/README.md)
instead, because GLX is desktop-only.

## Context layer

Both backends obtain their context through the same entry point, so neither of
them hard-codes a window system:

```
the host: window system + display/window (+ eglWindow for Wayland)
        │
        ▼
Kld::SystemWindowInfo                Lib/Kaldi/KldNativeWindow.hpp
        │  system + display/window (+ unsupportedReason)
        ▼
createContext(window, config)   GlContext.cpp
        ├── ContextApi::EGL  -> createEglContext()   EglContext.cpp   (both backends)
        ├── ContextApi::GLX  -> createGlxContext()   GlxContext.cpp   (KaldiGL, X11)
        └── ContextApi::WGL  -> createWglContext()   WglContext.cpp   (KaldiGL, Win32)
        │
        ▼
makeCurrent() -> loadGlFunctions() -> applyDefaultState()
```

| Implementation | Header | Dialect | Window systems |
|---|---|---|---|
| `EglContext` | `EglContext.hpp` | OpenGL 4.3 and OpenGL ES 3.2 | X11, Wayland, Windows (ANGLE), Android, embedded |
| `GlxContext` | `../KaldiGL/GlxContext.hpp` | desktop OpenGL only | X11 |
| `WglContext` | `../KaldiGL/WglContext.hpp` | desktop OpenGL only | Win32 |

Behaviour that the legacy code got wrong and that is now defined:

- **One `EGLDisplay`, one `eglInitialize`.** `EglDisplay::acquire()` refcounts the
  display per native handle, so a second window (or a share context) does not
  re-initialize or, worse, terminate a display another context still uses.
- **Configuration instead of a hard-coded attribute blob.** The old
  `EGL_BUFFER_SIZE 16` request was replaced by `ContextConfig`-driven sizes; the
  GLX side now frees its `GLXFBConfig` array with `XFree` and falls back from the
  detailed visual request to a minimal one before giving up.
- **Errors name the failing call** (`eglChooseConfig`, `eglCreateWindowSurface`,
  `glXCreateContextAttribsARB`, ...) together with `eglErrorName()`, instead of a
  bare `std::runtime_error("Unable to get display!")`.
- **Explicit release path.** `makeCurrent()` / `releaseCurrent()` / `swapBuffers()`
  are part of the abstract `Context`, so the device does not have to know which
  binding created it.

### `ContextConfig`

| Field | Desktop GL default | GLES default | Notes |
|---|---|---|---|
| `api` | `Auto` | `Auto` | Resolves to `suggestedApi`; GLES always ends up on EGL |
| `versionMajor` / `versionMinor` | 4 / 3 | 3 / 2 | EGL uses `MAJOR`/`MINOR` when the display has EGL 1.5 or `EGL_KHR_create_context`, otherwise `EGL_CONTEXT_CLIENT_VERSION` |
| `coreProfile` / `forwardCompatible` | `true` / `true` | `false` / `false` | ES has no profile bits |
| `debugContext` | `false` | `false` | Requests a debug context when the driver offers one |
| `doubleBuffered` | `true` | `true` | GLX attribute; EGL window surfaces are always back-buffered |
| `red/green/blue/alphaBits` | 8 each | 8 each | `0` omits the attribute |
| `depthBits` / `stencilBits` | 24 / 8 | 24 / 8 | `0` omits the attribute |
| `sampleCount` | 0 | 0 | `> 1` adds `EGL_SAMPLE_BUFFERS`/`EGL_SAMPLES` |
| `screen` | -1 | -1 | X11 screen for GLX; -1 means `DefaultScreen()` |

### Window systems

`Kld::SystemWindowInfo` (in `Lib/Kaldi/KldNativeWindow.hpp`) is the only window input this layer
takes; the host decides what the handles are, and this layer maps the system tag onto a
context API:

| `WindowSystem` | display | window | Suggested API |
|---|---|---|---|
| `X11` | `Display*` | `Window` | `GLX` (EGL works too) |
| `Xcb` | `xcb_connection_t*` | `xcb_window_t` | `EGL` (`EGL_EXT_platform_xcb`), or `GLX` - which opens its own `Display*` for the XID |
| `Wayland` | `wl_display*` | `wl_egl_window*` (via `eglWindow`) | `EGL` |
| `Windows` | `HINSTANCE` (unused here) | `HWND` | `EGL` (WGL is the desktop path) |
| `Android` | - | `ANativeWindow*` | `EGL` |
| anything else | - | - | `unsupportedReason` is set and `createContext()` throws |

## Planned: backend configuration callbacks

`ContextConfig` is intentionally a plain aggregate, because it is meant to become
the persisted surface of a two-way conversation:

1. the **engine** asks a backend what it would like to use for a purpose
   ("main window", "offscreen", "debug view");
2. the **backend** answers with the defaults and the accepted range per field;
3. the host stores the merged result as an `.ini` file through
   `Euph::Conf::Configuration` (`[graphics]` section, typed `key=value` lines such
   as `iGlVersionMajor=4`);
4. on the next start the file is read back, clamped to the ranges the backend
   reported, and passed to `createContext()`.

The proposed shape - matching Kaldi's POD/function-pointer style rather than
`std::function` - is:

```cpp
// Not implemented yet; sketched here so the ContextConfig fields stay stable.
enum class ContextPurpose : uint8_t { MainWindow, Offscreen, DebugView };

struct ContextFieldDescriptor {
    const char* key;      // "iGlVersionMajor" -> Euphemy's typed key
    int minimum;
    int maximum;
    const char* help;
};

class ContextConfigProvider {
public:
    virtual ~ContextConfigProvider() = default;
    // Defaults the backend recommends for this purpose, already clamped.
    virtual ContextConfig describe(ContextPurpose purpose) const = 0;
    // The fields the backend exposes for editing, with their valid ranges.
    virtual std::span<const ContextFieldDescriptor> fields() const = 0;
};
```

Until that exists, callers construct `ContextConfig` directly - the struct is
already the exact shape a `.ini` round-trip needs.


## Configuration

The configuration contract lives in `Lib/Kaldi/KldConfig.hpp`; this directory provides the GL
implementation of it. The conversation has two directions:

1. the **engine** asks the backend what it recommends for a purpose
   (`Kld::ContextPurpose`: main window, offscreen, debug view);
2. the **backend** answers with backend-neutral defaults (`Kld::DeviceConfig`: resolution,
   frames in flight, present mode, vsync, sRGB, anisotropy, mipmaps) plus the backend
   specific fields it exposes (`Kld::ConfigField`: key, type, range, default, choices,
   help);
3. the host persists the result as an `.ini` file through `Euph::Conf::Configuration` -
   `Lib/Lotte/Conf/LteBackendConfig.hpp` writes the defaults, serializes the file, parses it
   back and hands a `Kld::ConfigReader` to `apply()`;
4. `apply()` clamps every value to the advertised range and stores it in the
   `ContextConfig` that `createContext()` will use.

```cpp
GL::ContextConfig config = GL::defaultContextConfig();
GL::ContextConfigProvider provider(config);      // implements Kld::ConfigProvider

Euph::Conf::Configuration ini;                   // Lotte::Conf owns the .ini bridge
Lotte::Conf::writeBackendDefaults(ini, provider, Kld::ContextPurpose::MainWindow);
Lotte::Conf::saveConfiguration(iosys, "/config/kaldi.ini", ini);

Euph::Conf::Configuration loaded = Lotte::Conf::loadConfiguration(iosys, "/config/kaldi.ini");
Lotte::Conf::applyBackendConfig(loaded, provider);   // clamps, then writes into config
auto context = GL::createContext(handles, config);
```

Keys written by the GL provider (all Euphemy-typed, so the file is self-describing):

| Key | Range | Default (desktop) | Meaning |
|---|---|---|---|
| `sGlApi` | `auto`, `egl`, `glx`, `wgl` | `auto` | Window-system binding |
| `iGlVersionMajor` | 1-5 | 4 (3 on GLES) | Requested major version |
| `iGlVersionMinor` | 0-9 | 3 (2 on GLES) | Requested minor version |
| `bGlCoreProfile` | bool | true (false on GLES) | Core profile |
| `bGlForwardCompatible` | bool | true (false on GLES) | Forward-compatible context |
| `bGlDebugContext` | bool | false | Debug context when available |
| `iGlSamples` | 0-16 | 0 | MSAA samples |
| `iGlDepthBits` | 0-32 | 24 | Depth buffer size |
| `iGlStencilBits` | 0-8 | 8 | Stencil buffer size |
| `iGlScreen` | -1-15 | -1 | X11 screen for GLX |

`iWidth`, `iHeight`, `iFramesInFlight`, `sPresentMode`, `bVSync`, `bSrgbFramebuffer`,
`bTenBitOutput` (parsed and ignored: the GL visual belongs to the window, so the backend reports
8-bit), `fMaxAnisotropy` and `bGenerateMipmaps` are shared with the other backends through
`Kld::commonConfigFields()`, and `UnitTests` covers the round-trip (defaults written,
values clamped, text re-parsed).

## Why a shared directory instead of `Lib/glad/`?

`Lib/glad/` is vendored third-party loader code and is regenerated with the `glad2`
tool; hand-written backend code must not be mixed into it.
`Lib/KaldiGLCommon/` follows the same pattern the repository already uses for
`Lib/Kaldi/Kaldi.pri`: an include path plus a source list that consuming projects
pull in. Nothing here is a subproject, so `Project.pro` does not list it.

### Regenerating the loader

The generated headers record the exact command in their banner, and that banner is
the specification to regenerate with: `glad` adds the extensions the requested ones
imply, so a hand-edited list and a regenerated one drift apart silently. The
committed desktop set is `gl:core=4.3` and the committed ES set is `gles2=3.2`, each
with the extension list its header prints; an extension that is not in that list
does not exist as far as the backends are concerned, whatever the driver offers.

```sh
cd "$REPO"
python3 -m glad --api='gl:core=4.3' --extensions='the list from the gl.h banner' \
    --out-path=glad --reproducible c --alias --loader
```

What the current lists do and do not contain is worth knowing before planning work
around them: `GL_OES_get_program_binary` (both entry points) is already in the ES
set, `glGetProgramBinary`/`glProgramBinary` are core 4.1 and already in the desktop
set, and `GL_ARB_gl_spirv` is in neither - it was added, tried and removed again
(see the TODOs). The lists are also what makes `OpBindTile` and `OpDispatchMesh`
possible at all: `GL_ARB_sparse_texture` (desktop) / `GL_EXT_sparse_texture` (ES)
supply `glTexPageCommitmentARB`/`glTexPageCommitmentEXT` plus the
`GL_VIRTUAL_PAGE_SIZE_*` queries, `GL_NV_mesh_shader` supplies
`glDrawMeshTasksNV` with the `GL_MESH_SHADER_NV`/`GL_TASK_SHADER_NV` stages, and
`GL_NV_conservative_raster` supplies the enable the rasterizer state needs. A
context that only has the version without the extension still answers
`UnsupportedBaseline` for those commands, because the executor checks the extension
string as well as the entry point.

## Commands beyond the baseline

The executor answers the whole `Kld::Opcode` vocabulary. The last group of commands
map as follows:

| Command | OpenGL |
|---|---|
| `OpDrawPatches` | `glPatchParameteri(GL_PATCH_VERTICES, …)` + `glDrawArrays`/`glDrawElementsBaseVertex` with `GL_PATCHES` |
| `OpBindTile` | `glTexPageCommitmentARB`/`EXT` (commit or unmap) plus a `GL_PIXEL_UNPACK_BUFFER` upload of the tile bytes |
| `OpDispatchMesh` | `glDrawMeshTasksNV` (one-dimensional task grid) |
| `OpBeginStreamOutput` / `OpEndStreamOutput` | `glBindBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER)` + `glBeginTransformFeedback(GL_TRIANGLES)`, with an optional primitives-written query; the capture list reaches `glTransformFeedbackVaryings` before the program is linked |
| `OpCreateTexture2D::tiled` | `glTexStorage2D` + `ARB_sparse_texture`/`EXT_sparse_texture` |
| `OpCreateTexture2D::feedbackMap` | no GL equivalent: `UnsupportedBaseline` |
| blend `alphaToCoverage` / `logicalOpEnabled` | `GL_SAMPLE_ALPHA_TO_COVERAGE`, `GL_COLOR_LOGIC_OP` (desktop only) |
| fragment sample variables (`SampleId`, `SamplePosition`, `SampleMask`) | `gl_SampleID`/`gl_SampleMask[]` from SPIRV-Cross; `spirvUsesSampleVariables` reflects them out of the module and `bindPipeline` turns `GL_SAMPLE_SHADING` + `glMinSampleShading(1.0)` on while such a program is bound (desktop only: ES 3.2 derives per-sample execution from the builtins) |
| rasterizer `conservativeRaster` | `GL_CONSERVATIVE_RASTERIZATION_NV` (overestimate only) |
| rasterizer `forcedSampleCount` / `shadingRate` / `rasterizerOrderedViews` | no GL equivalent: `UnsupportedBaseline` |

Why the last three are refused rather than pending: the concepts do not exist in OpenGL at
all. A framebuffer owns the sample count, so there is no "forced" one for target-less
rasterisation; variable-rate shading would need `NV_shading_rate_image`'s rate *image* rather
than the per-draw rate the HAL models; and rasteriser-ordered views are declared inside the
fragment shader by `ARB_fragment_shader_interlock`, which the committed loader exposes as no
callable entry point, so the backend cannot even verify it. `logicalOpEnabled` on OpenGL ES is
in the same class: `NV_blend_equation_advanced` in this loader carries `GL_XOR_NV` only, so five
of the six bitwise operations have no ES enum.

## TODOs and known gaps

- **No direct SPIR-V loading, because OpenGL cannot take it.** `GL_ARB_gl_spirv`
  consumes **OpenGL** SPIR-V, not the Vulkan SPIR-V Lotte embeds: it is a different
  environment profile of the format, and producing it needs a GLSL front end with the
  OpenGL target (`glslang`, a build-time host tool). The desktop chain would therefore be
  Vulkan SPIR-V -> SPIRV-Cross (this file) -> GLSL -> glslang -> OpenGL SPIR-V, so
  SPIRV-Cross is never skipped. Handing the Vulkan module to `glShaderBinary` was tried:
  every stage specialized, the program linked, and the window rendered near-black - the
  driver does not validate the environment. The extension is not in the committed loader
  and the code was reverted. See [`docs/graphics/SHADERS.md`](../../docs/graphics/SHADERS.md)
  §5.1 and [`docs/graphics/SHADER_CACHE.md`](../../docs/graphics/SHADER_CACHE.md) §4.
- **The precache that *is* implemented is the driver's program binary.**
  `GlProgramCache` stores `glGetProgramBinary` output under `<root>/gl|gles/<key>.bin`
  and installs it with `glProgramBinary`, which skips SPIRV-Cross, the GLSL compile and
  the link. A program binary is only valid on the driver that produced it, so the key
  mixes `GL_VENDOR`/`GL_RENDERER`/`GL_VERSION` in - it is a per-driver namespace, not a
  per-shader one, and copying the directory to another machine must miss. The measured
  behaviour and the failure rules are in
  [`docs/graphics/SHADER_CACHE.md`](../../docs/graphics/SHADER_CACHE.md) §1-§3.
- **A merged image/sampler keeps the binding its shader declared.** SPIRV-Cross numbers the
  combined variables of `build_combined_image_samplers()` in the order it discovers them and
  drops the author's `Binding` decoration, which is invisible for a one-texture shader and wrong
  for a two-texture one: a pass that binds its textures at units 0 and 1 could find them swapped,
  and the symptom is a surface drawn with the wrong map (a depth texture sampled as colour reads
  `(1, 0, 0, 1)`, so the picture comes out red). `GlSpirvShader` copies the image's binding onto
  the merged variable for that reason - OpenGL has no descriptor sets, so a binding *is* a
  texture unit. `spirvSamplerUnits` records the set-1 sampler binding -> merged texture unit
  pairs, and `bindSampler` uses that map so `OpBindSampler(slot)` attaches the sampler object to
  every unit that samples through that binding (Vulkan and D3D bind the set-1 slot directly).
`BindStorageImage` on a 3D texture binds the whole volume with `layered = GL_TRUE`; passing
`GL_FALSE` leaves only slice 0 writable on GL drivers, so the pass uses the layer flag for
`GL_TEXTURE_3D` regardless of the array-slice flag.
- **OpenGL ES has no SPIR-V loader at all**, so `GlSpirvShader` is permanent for that
  dialect rather than temporary.
- **Rendering is not covered by the automated suite.** `UnitTests` checks the recorded
  command stream, not pixels; the three-backend visual check is the recipe in
  [`../Sandbox/README.md`](../../Sandbox/README.md).

## Dialect differences that are handled here

| Topic | Desktop OpenGL 4.3 | OpenGL ES 3.2 |
|---|---|---|
| Source include | `<glad/gl.h>` | `<glad/gles2.h>` |
| Namespace | `GL` | `GLES` |
| Context creation | EGL or GLX | EGL only |
| Renderable-type attribute | `EGL_OPENGL_BIT` | `EGL_OPENGL_ES3_BIT` |
| `GL_BGR` / `GL_BGRA` client formats | supported | not in the core header set -> reports "unsupported" |
| 16-bit `UNORM`/`SNORM` color formats | supported | not core in ES 3.x -> reports "unsupported" |
| 64-bit (`double`) vertex attributes | `glVertexAttribLPointer` | not representable -> `applyVertexDescriptor()` returns `false` |
| GLSL output | `#version 430`, highp defaults | `#version 320 es`, mediump fragment defaults |

Anything that reports "unsupported" is expected to be handled by CPU-side
conversion (for example a BGRA->RGBA swizzle in Euphemy) before it reaches the
backend.
