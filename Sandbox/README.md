\page mod_sandbox Sandbox

# Sandbox

`Sandbox` is the project's **manual playground** (`TARGET = Sandbox`) for exploring the engine
libraries interactively and running scripted `--headless` captures. Automated regression tests live
in [`../UnitTests`](../UnitTests/README.md).

Hardcoded host paths, debug printing, and scratch experiments are allowed here; nothing in this
module gates a change.

**Status: intentional scratch space.**

## Build and run

`Sandbox` stays a standalone QMake project (`Sandbox/Sandbox.pro`) consuming the CMake build
output through `build/cmake-release/mhlib-consumer.pri`:

```sh
# 1. Build MhLib with CMake first (Release -O3 default)
cmake --preset release
cmake --build build/cmake-release -j16

# 2. Configure and build standalone QMake Sandbox
mkdir -p build/Sandbox && cd build/Sandbox
/usr/bin/qmake6 ../../Sandbox/Sandbox.pro MHLIB_BUILD_DIR=/home/legacy/programok/System/GuiTest/build/cmake-release
env MAKE=/usr/bin/make /usr/bin/make -j16
./Sandbox
```

`QMAKE_RPATHDIR` (provided by `mhlib-consumer.pri`) resolves every core library, plugin,
`WasmBase`, and Kaldi backend directly from `build/cmake-release/` — no `LD_LIBRARY_PATH` is needed.

Shaders are **not** compiled at run time. `ShaderGen` compiles `Lib/Lotte/Shaders/` offline with
`dxc`/`naga` and embeds the SPIR-V modules into `libLotte`; `Sandbox.pro` also compiles
`shaders/offline_smoke.hlsl` to `/shaders/offline_smoke.spv` next to the executable as a visible
pipeline check. On the GL backends, the **driver's** linked programs are cached under
`overwrite/shadercache/{gl,gles}/<key>.bin` unless `[Graphics] bShaderCache = false` (see
[`docs/graphics/SHADERS.md`](../docs/graphics/SHADERS.md) and
[`docs/graphics/SHADER_CACHE.md`](../docs/graphics/SHADER_CACHE.md)).

### Comparing the three backends

Without a compositor or GPU, `Xvfb` + Mesa software drivers (`lavapipe` for Vulkan, `llvmpipe` for
GL/GLES) allow reliable pixel comparisons across `libKaldiVK.so`, `libKaldiGL.so`, and
`libKaldiGLES.so`:

```sh
Xvfb :99 -screen 0 1024x768x24 &
DISPLAY=:99 VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.x86_64.json ./Sandbox/Sandbox &
DISPLAY=:99 xwd -root -silent | magick xwd:- -crop 640x480+0+0 +repage vk.png
DISPLAY=:99 LIBGL_ALWAYS_SOFTWARE=1 ./Sandbox/Sandbox &
DISPLAY=:99 LIBGL_ALWAYS_SOFTWARE=1 \
    __EGL_VENDOR_LIBRARY_FILENAMES=/usr/share/glvnd/egl_vendor.d/50_mesa.json ./Sandbox/Sandbox &
magick compare -metric AE vk.png gl.png null:
```

## Scripting (QuickJS & WasmJIT)

The Sandbox embeds QuickJS through [`Plugins/Scripting`](../Plugins/Scripting/README.md)
(`\ref mod_scripting`). Every Sandbox script module now runs directly on the QuickJS C API via
`JsBindingRuntime.hpp` and `NativeHolder`:

- **Generated via `Tools/ScriptingGen`** (`QMAKE_EXTRA_COMPILERS` into `$$OUT_PWD/generated/`):
  ALL Sandbox script modules — `Localization`, `IO`, `Audio`, `System`, and `GUI` from
  `Sandbox/JS/Descriptors/{Localization,IO,Audio,System,GUI}.json`, plus `Random` from
  `Plugins/Scripting/Descriptors/Random.json`. Zero hand-written wrapper `.cpp` files remain under
  `Sandbox/JS/Wrappers/`; only thin host facades (`AudioHost.hpp`, `GuiHost.hpp`,
  `GuiWidgetBridge.hpp`, `IoHost.hpp`, `LocalizationHost.hpp`, `SystemHost.hpp`) live there.
- **PhysFS-only I/O:** All script-accessible file operations delegate to
  `Plugins/Scripting/Host/PhysFsIoHost.hpp` (via `Sandbox/JS/Wrappers/Io/IoHost.hpp`) with
  path-traversal rejection (`Binary::validateSandboxPath()`).
- **WasmJIT integration:** All embedder seams and delegation bridges (`WasmDelegate`,
  `WasmItemModel`, `WasmPhysFsIo`, `QuickJsHostBridge`, `ContinuationPromiseBridge`, etc.) are
  implemented in `Plugins/Scripting/Wasm/`.

TypeScript sources under `scripts/` (`main.ts`, `lib/`, `audio/`, `ui/`, `types/*.d.ts`) compile
offline via `tsc` into the shadow build's `scripts/` directory as native ES modules (override with
`qmake Sandbox.pro TSC=/path/to/tsc`; `npm run typecheck` checks types without emitting).
`Core::run(JS::ModuleFormat::CommonJS)` remains an opt-in compatibility mode.

Two rules keep the script layer honest:

- **No user-visible string lives in C++ or inline in scripts.** Every caption is a localization key
  read from `Localization`; unknown keys render as the key itself.
- **No layout constant pretends to be a theme.** Widgets request styling through theme elements,
  roles, or `System.textStyle()`.

See [`docs/SCRIPTING.md`](../docs/SCRIPTING.md) and
[`docs/gui/DELEGATION.md`](../docs/gui/DELEGATION.md) for the module and delegation contracts.

### Layout: a virtual canvas, not window pixels

A script lays its GUI out on a **virtual canvas** and never reads the window size to do it.
`new GUI.Layout({width: 800, height: 600})` declares that canvas; every `x`/`y`/`width`/`height`
afterwards is in *canvas units*, and the engine maps it onto the window:

| Window | Canvas | Scale | Result |
|---|---|---|---|
| 800x600 | 800x600 | 1.00 | identical to the design |
| 640x480 | 800x600 | 0.80 | whole menu, 20% smaller, nothing clipped |
| 1920x1080 | 800x600 | 1.80 | 1440x1080 centred, letterboxed left and right |

- `UI.scale` — real pixels per canvas unit (font sizes rasterize directly at scaled pixel size).
- `UI.aspect` — canvas width/height. `UI.visibleWidth` / `UI.visibleHeight` report how much canvas
  the window shows (`mode: 'fit'` default fits the whole canvas; `mode: 'fill'` crops overflow).
- `uiScale` multiplies `scale` for player accessibility; `minScale`/`maxScale` are optional clamps.
- Author coordinates in canvas units (`y: 160`) or normalized fractions (`UI.x(0.5)`, `UI.w(0.45)`).
  Never store pixel rectangles or branch on window size (`UI.resolution` is for screenshots and
  debug overlays only). Widgets created before a `GUI.Layout` default to window-pixel units.

### Script modules

| Module | Key surface | Backing engine type |
|---|---|---|
| `System` | `setRichText`, `loadTexture`, `textStyle`, `setConfig`, `setBackground`, `setFullscreen`, `scenes()`, `quit()`, `viewport` | `Lotte::Text`, `WriteableTexture2D`, `Theme`, `Euph::Conf::Configuration` (generated) |
| `Localization` | read-only key properties, `get(key)`, `count` | `Euph::Loc::Localization` (generated) |
| `GUI` | `Layout`, `Button`, `CheckBox`, `ComboBox`, `Dial`, `Label`, `ListBox`, `ListModel`, `MenuBar`, `Slider`, `Splitter`, `TextInput`, `Widget` | `Sandbox::GuiScene` + `Lotte::Gui` controls (generated via `GuiHost.hpp`) |
| `Audio` | `Module`, `Sound` (mutex-guarded via `AudioLock`) | `Hrk::ModuleStreamer`, `Hrk::SoundPlayer` (generated) |
| `IO` | `File`, `exists`, `isFile`, `isDirectory` | `Mh::Scripting::Host::PhysFsIo` via `IoHost.hpp` (generated) |
| `random`, `CONFIG`, `console`, `print` | RNG, INI access, logging | `Mh::Scripting::Host::Random` (generated), `Euph::Conf::Configuration` |

### Text painting, keyboard, and accessibility

`GuiScene` implements `Lotte::Gui::TextPainter`: `drawTextBlock` collects blocks and draws
selection plates immediately, while `beginTextFrame()` turns blocks into transient `ScriptLabel`s
before `prepareText` so glyph atlases are never created inside a render pass (one-frame caret trade-off).
`setTextMeasurer()` drives both click-to-caret and selection plates. Overlay occlusion drops captions
by laid-out glyph bounds rather than widget boxes.

Keyboard events route from `Sepha` (`Sph::KeyEvent`, `Sph::TextEvent`, `Sph::TextEditingEvent`) to
the focused `TextInput` (found recursively inside composites via `focusedTextInput()`). Popups and
menu bars share `GuiScene::popups()`, supporting nested submenus, Escape peeling, and `&` mnemonics
(`Alt` / `F10`).

`AtSpiBridge.hpp` maps Lotte's accessible tree onto Sepha's transport-neutral AT-SPI model and
routes `DoAction` back through `AccessibilitySession`; the host is the only layer allowed to
include both vocabularies.

### Threading and teardown

Scripts execute on the frame thread during `GameSystem::initialize()`. Audio mutations lock
`Sandbox::AudioLock` (`AudioLock.hpp`), and wrappers always use foreground finalization (never
`JSCLASS_BACKGROUND_FINALIZE`). Shutdown order in `GameSystem::stopScript()` is:

```text
widgets  ->  script context (releaseNativeObjects)  ->  host  ->  renderer  ->  renderer context
```

Interactive exit (`System.quit()`, window close, or `Esc` from the menu) posts `Sph::EventKind::Quit`
and returns cleanly from `AppSystem::run()` so destructors execute. The `--headless` path calls
`writeConfiguration()` and exits via `std::_Exit(0)` once its step list finishes or hits `quit`.

## Running it safely and input controls

- **Memory cap:** `main()` applies `RLIMIT_AS` (default 6 GiB; override with `--memory-limit=<MiB>`).
- **Default backend:** `[Graphics] sBackendLibrary` defaults to `libKaldiGL.so` (Vulkan is opt-in
  via `libKaldiVK.so`; `LIBGL_ALWAYS_SOFTWARE=1` forces Mesa software GL).

| Context | Input | Effect |
|---|---|---|
| Menu | Mouse / `Tab` / `Space` / `Enter` | Navigate and activate widgets |
| Menu | `Esc` | Quit from menu (or resume if a 3D scene is paused) |
| Menu | `Tab` / `1`-`9` (no text focus) | Cycle cursors (`/gfx/wodmouse.png`, `/gfx/hourglass2.png`) / anchor |
| Scene | `W` `A` `S` `D`, `Q` / `E`, `Shift`, mouse | Free-fly camera (scancode-based; no collision/gravity) |
| Scene | Left click | Pick primitive (draws `OutlinePass` silhouette where supported) |
| Scene | `Esc` | Pause the 3D scene and return to the menu (Continue / `Esc` resumes) |
| Scene / Menu | `F3` | Toggle the nested `RenderSurfaceView` panel |

## The five `SceneSurface` scenes and shared pipeline

`GltfSceneView::discoverScenes` populates the scene picker, and `GameSystem::startScene` dispatches
to one of five `SceneSurface` implementations — all sharing `Lotte::Scene::SceneGraph`,
`SceneCullVisitor`, and a live `Lotte::Gfx::HiZOcclusionConsumer`:

| Scene class | Plugin / source | Highlights |
|---|---|---|
| `GltfSceneView` | `Plugins/Gltf` (`Sponza Demo`, `Water Viewer`, `Doll Head Demo`, `MetaHuman Lip-Sync Demo`, mounted `glTF-Sample-Assets`) | 72 PBR textures, IBL prefilter, LTC area light, 3-cascade CSM, spot/point shadows, SSAO, film grain, dithering, `EXT_mesh_gpu_instancing`, morph targets, **working CPU-baked skinning** (`SceneSkinNode`: `RiggedFigure`, `Fox`, `RecursiveSkeletons`), runtime viseme expansion (`initializeVisemeClips`), picking (`OutlinePass`), `HiZOcclusionConsumer` |
| `BspScene` | `Plugins/Bsp` (`/rtcw/maps/*.bsp`) | Static vertex buffer + `BspCuller::extraVertices()` (**tessellated Bezier patches and origin-shifted brush submodels are uploaded and drawn**), dynamic index buffer from `BspDrawList`, `BspShaderTable` sky/nodraw filtering, PVS probe/near radii, 3-cascade shadows, IBL, `SceneGraph` + `SceneCullVisitor` + live `HiZOcclusionConsumer` |
| `JklScene` | `Plugins/Jkl` (`.gob` / `.jkl` / `.mat` / `.cmp`) | Y-up conversion, recursive 3D sector-portal culling into dynamic index buffer, `SceneGraph` (one leaf per material slot) + live `HiZOcclusionConsumer` |
| `BuildScene` | `Plugins/Build` (`.MAP` v7 / `.ART` v1 / `PALETTE.DAT`) | Triangulated 2.5D sloped/holed sectors, recursive portal culling into dynamic index buffer, `SceneGraph` (one leaf per `picnum` batch) + live `HiZOcclusionConsumer` |
| `DaggerfallScene` | `Plugins/Daggerfall` (`WOODS.WLD` / `PAL.PAL` / `TEXTURE.XXX`) | Streaming 2D terrain cell grid (`DaggerfallGrid::update` / `cull`), `SceneGraph` + live `HiZOcclusionConsumer` |

**`F3` nested surface (`RenderSurfaceView`):** Pressing `F3` wraps a secondary `SceneView` inside
a `RenderSurfaceView` `GroupBox` panel. `GameSystem::renderNestedSurface()` runs
`RenderSurfaceView::prepare()` before `GuiScene::render()` and restores the default framebuffer
state afterward (`headless/nested.json`).

**Head demos:** **Doll Head Demo** plays `/doll_ramen_arkit_facial_rig_test.glb` (419 morph targets).
**MetaHuman Lip-Sync Demo** expands `/converted/voices/dorn_line_rhubarb.lvis` at load time against
`head_rhubarb.lvmap` and `teeth_rhubarb.lvmap` inside `GltfSceneView::initializeVisemeClips()` — no
cooked `.lanim` is required (`AssetConverter expand-visemes` provides the cook-time alternative).
Captures: `headless/head_doll.json`, `headless/head_lipsync.json`, `headless/morph_stress.json`,
`headless/rigged_figure.json`.

**Frame loop:** Startup embeds Lotte's offline SPIR-V modules, creates pipelines/samplers, and loads
the two cursor images from `/gfx/wodmouse.png` and `/gfx/hourglass2.png` via PhysFS. Each frame runs:

```text
prepare text (FontRepository / TextRenderer) -> beginFrame (clear) ->
KaldiGuiRenderer / GuiScene -> TextRenderer -> Cursor -> flush -> endFrame + Present
```

## Configuration (`overwrite/config.ini`)

Settings are read on startup and saved on exit (`writeConfiguration()`). All asset paths (`sFont`,
`sCursor`, `sSongPath`) resolve through PhysFS mounted via `[Game] sModPaths`.

| Section | Key | Default | Meaning |
|---|---|---|---|
| `Game` | `sTitle` | `"GameDemo"` | Window title |
| `Game` | `sModPaths` | `""` | Semicolon-separated host directories mounted into PhysFS |
| `Game` | `sLanguage` | `"english"` | Localization subdirectory under `localization/` |
| `Game` | `sScene` | `"Sponza Demo"` | Active scene picker entry |
| `Game` | `sSongPath`, `fModVolume` | *(script)* | Background module path and volume |
| `Video` | `uWidth`, `uHeight`, `bFullscreen` | `640`, `480`, `false` | Window size and live fullscreen toggle |
| `Audio` | `uSamplerate`, `uChannels`, `uBufferSize` | `48000`, `2`, `4096` | PortAudio stream format |
| `Audio` | `sDevice`, `iDevice` | `""`, `-1` | Case-insensitive device substring or session index |
| `Gui` | `sColorMode`, `bHighContrast` | `"classic"`, `false` | Theme appearance (`classic`, `system`, `dark`) and WCAG contrast |
| `Gui` | `bSystemPrefersDark`, `bSystemHighContrast` | `false`, `false` | Fallback preferences when `sColorMode=system` |
| `Graphics` | `sBackendLibrary` | `"libKaldiGL.so"` | `dlopen`ed backend (`libKaldiVK.so`, `libKaldiGL.so`, `libKaldiGLES.so`) |
| `Graphics` | `sClearColor` | `"0xFF102030"` | Packed `0xAARRGGBB` string (base-10 numeric keys break hex) |
| `Graphics` | `sCursor` | `"/gfx/wodmouse.png"` | Primary cursor image (secondary is always `/gfx/hourglass2.png`) |
| `Graphics` | `sFont` | `"vinque.wodf"` | PhysFS path to `WODF` font face |
| `Graphics` | `bShaderCache` | `true` | Disk cache for GL/GLES driver-linked program binaries |
| `Graphics` | `sRenderer` | `"forward"` | `forward` or `deferred` (`Lotte::Gfx::DeferredPass` exists in `Lib/Lotte` but is not wired in `Sandbox` yet; falls back to forward) |
| `Graphics` | `uTextureSize` | `1024` | Decoded texture cap (`512`, `1024`, `2048`) |
| `Graphics` | `sAntiAliasing` | `"off"` | `off`, `fxaa`, `smaa`, or `taa` |
| `Graphics` | `bHashedAlpha` | `false` | Alpha-to-coverage / hashed-alpha mode |
| `Graphics` | `uSsaoVariant` | `0` | `0` spiral, `1` HBAO, `2` SAO, `3` GTAO |
| `Graphics` | `uShadowQuality` | `1` | `0` Low (512/2x2), `1` Medium (1024/3x3), `2` High (2048/5x5) |
| `Graphics` | `uShadowFilter` | `0` | `0` PCF, `1` PCSS, `2` VSM |
| `Graphics` | `bProceduralMaterial`, `sProceduralRecipe`, `uProceduralSize` | `false`, `"wood"`, `128` | Compute procedural material pass (`wood`, `brick`, `marble`, `granite`, `sand`, `snow`, `water`, `terrain`) |
| `Graphics` | `bIconCompute`, `sIconStyle`, `uIconSize` | `false`, `"cube"`, `128` | Compute icon compositor in `F3` panel (`cube`, `flat`) |
| `Graphics` | `bWboit`, `uWboitLayers`, `bDof` | `false`, `1`, `false` | Weighted-blended OIT (1..3 stochastic layers) and bounded DoF |
| `Graphics` | `bAutoExposure` | `false` | Histogram auto exposure + HUD EV100 readout |
| `Graphics` | `bFog`, `bMotionBlur`, `bLensFlare` | `false` | Froxel fog, velocity-based motion blur, and image-space lens flare |
| `Graphics` | `bTenBitOutput` | `false` | Opt-in `RGB10A2U` presentation when backend supports it |
| `Graphics` | `bProbes`, `uProbeBounces` | `false`, `2` | 8x4x8 irradiance probe grid and diffuse bounce count |
| `Graphics` | `bInstanced` | `true` | `EXT_mesh_gpu_instancing` (forward + shadow instanced draws) |
| `Graphics` | `bGrass` | `false` | 64x64 chunked procedural grass field with shadow pass |
| `Graphics` | `bWater` | `false` | FFT ocean + Hi-Z SSR water surface (forced on in `Water Viewer`) |
| `Graphics` | `bScreenSpaceDisplacement`, `fScreenSpaceDisplacementScale` | `false`, `0.015` | Screen Space Displacement (SSD) pass displacing colour, depth, normal, and ambient on heightmapped or normal/bumpmapped materials (`--ssd`, `--ssd-scale`, live `F5` toggle) |

## Terminal and headless modes

All commands below assume `cd build/Desktop-Debug/Sandbox` (adjust relative paths if invoked from
`build/Desktop-Debug`):

```sh
LD_LIBRARY_PATH=../Lib/Elvavena:../Lib/Euphemy:../Lib/Lotte:../Plugins/Gltf:../Plugins/Assimp:../Plugins/Procedural:../Plugins/Bsp:../Plugins/Jkl:../Plugins/Build:../Plugins/Daggerfall:../Plugins/Scripting:../WasmJIT/WasmBase:../Lib/Haruka:../Lib/Sepha:../Lib/KaldiGL:../Lib/KaldiVK:../Lib/KaldiGLES:../Lib/Kaldi \
    ./Sandbox --headless --steps ../../../Sandbox/headless/settings.json --out /tmp/headless-out
```

- **`--headless --steps <file> --out <dir>`:** Starts `Xvfb` when `DISPLAY` is unset, turns focus
  rings on, replays one step per frame (`move`, `click`, `drag`, `key`, `press`, `camera`,
  `waitScene`, `wait`, `state`, `frame`, `quit`), writes `config.ini`, and exits via `std::_Exit(0)`.
  Add `--fixed-dt 0.0166667` for deterministic animations.
- **`--shadow-report <png-dir> --report <out.json>`:** Terminal-only `Gfx::measureShadowStability`
  analysis of `headless/shadow_*.json` captures.
- **`--audio-devices`:** Lists PortAudio devices without opening a window, GPU, or audio graph.
  (`Hrk::PortAudioDevice` probes callbacks to prefer PipeWire/Pulse/JACK over silent hardware PCMs.)
- **`--theme [theme.json] [out-dir] [classic|system|dark] [high]`:** Terminal-only procedural atlas
  generation, manifest validation (`lotte.gui-atlas` v1), and `DefinitionTheme` contrast check.
- **`--icons [out-dir] [theme.json]`:** Renders the claude/grok icon catalogues (reference,
  `<dir>/themed/`, and `<dir>/textured/` when a theme is supplied).

### Localization (YAML) and theme JSON boundaries

- **Localization files are YAML, and only `Sandbox` links `libyaml`.** `LocalizationYaml.cpp`
  loads `localization/<language>/` into `Euph::Loc::Localization`, supporting the reference
  `key:0 "Text"` syntax by quoting before parsing. **No user-visible string lives in C++**; missing
  keys render verbatim as the key name.
- **JSON is only linked here and in `UnitTests`/`Tools`.** `ThemeJson.cpp` is the sole `nlohmann_json`
  theme loader; it populates `Lotte::Gui::ThemeDefinition` using Lotte's name tables and CSS
  declarations (`border-width`, `background-color`) per [`docs/PROCEDURAL.md`](../docs/PROCEDURAL.md).
  No library ever links a JSON or YAML parser.

## Scratch harness (`main.cpp`)

The legacy exploratory `test*()` functions (`testAssetRuntime`, `testGpuAssetStreamer`,
`testAsyncIo`, `testTGA`, `testPNG`, `testMemoryArenas`, `testFontRoundTrip`, `testAudioEffects`,
`testTextPipeline`, `testSignals`, `testGeometryBatches`, `testNetLoopback`, `testFontParser`,
plus older unwired helpers) remain in `Sandbox` as commented-out starting points in `main.cpp`
rather than active startup checks. Use `requireCondition()` for quick manual checks here and put
reusable regression tests in `UnitTests`.

## GPU capture smoke scripts

All 13 headless templates under `Sandbox/scripts/gpu-*.json` follow the `--headless --steps`
format (`waitScene`, `wait`, `frame`, `quit`):

- `gpu-decal-depth.json`
- `gpu-fog.json`
- `gpu-grass.json`
- `gpu-hiz-trace.json`
- `gpu-instancing.json`
- `gpu-lensflare.json`
- `gpu-motionblur.json`
- `gpu-portal.json`
- `gpu-probes.json`
- `gpu-ssr-detail.json`
- `gpu-tessellation.json`
- `gpu-water.json`
- `gpu-water-viewer.json`

Run against a virtual display without touching the desktop:

```sh
cd build/Desktop-Debug
DISPLAY=:99 VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.x86_64.json \
    LD_LIBRARY_PATH=Lib/Elvavena:Lib/Euphemy:Lib/Lotte:Plugins/Gltf:Plugins/Assimp:Plugins/Procedural:Plugins/Bsp:Plugins/Jkl:Plugins/Build:Plugins/Daggerfall:Plugins/Scripting:WasmJIT/WasmBase:Lib/Haruka:Lib/Sepha:Lib/KaldiVK:Lib/KaldiGL:Lib/KaldiGLES:Lib/Kaldi \
    timeout 120 ./Sandbox/Sandbox --headless --steps ../../Sandbox/scripts/gpu-ssr-detail.json \
    --out /tmp/gpu-capture
```
